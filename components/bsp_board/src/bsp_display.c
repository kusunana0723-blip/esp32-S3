#include "bsp_display.h"

#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_co5300.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "BSP_DISPLAY";

#define BSP_LCD_HOST                 SPI2_HOST
#define BSP_LCD_H_RES                360
#define BSP_LCD_V_RES                360
#define BSP_LCD_BPP                  16
#define BSP_LCD_SPI_PCLK_HZ          (40 * 1000 * 1000)
#define BSP_LCD_DMA_LINES            20

#define BSP_LCD_PCLK                 GPIO_NUM_38
#define BSP_LCD_CS                   GPIO_NUM_12
#define BSP_LCD_DATA0                GPIO_NUM_4
#define BSP_LCD_DATA1                GPIO_NUM_5
#define BSP_LCD_DATA2                GPIO_NUM_6
#define BSP_LCD_DATA3                GPIO_NUM_7
#define BSP_LCD_RST                  GPIO_NUM_1
#define BSP_LCD_TE                   GPIO_NUM_3

#define BSP_PMU_I2C_PORT             I2C_NUM_0
#define BSP_PMU_I2C_SCL              GPIO_NUM_15
#define BSP_PMU_I2C_SDA              GPIO_NUM_14
#define BSP_PMU_I2C_FREQ_HZ          400000
#define BSP_PMU_ADDR                 0x34
#define BSP_PMU_PROBE_REG            0x03

static esp_lcd_panel_io_handle_t s_io_handle;
static esp_lcd_panel_handle_t s_panel_handle;
static bool s_display_ready;

static esp_err_t bsp_axp2101_init(void)
{
    const i2c_config_t i2c_cfg = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = BSP_PMU_I2C_SDA,
        .scl_io_num = BSP_PMU_I2C_SCL,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = BSP_PMU_I2C_FREQ_HZ,
        .clk_flags = 0,
    };

    esp_err_t err = i2c_param_config(BSP_PMU_I2C_PORT, &i2c_cfg);
    if (err != ESP_OK) {
        return err;
    }

    err = i2c_driver_install(BSP_PMU_I2C_PORT, i2c_cfg.mode, 0, 0, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    uint8_t chip_id = 0;
    err = i2c_master_write_read_device(
        BSP_PMU_I2C_PORT,
        BSP_PMU_ADDR,
        (uint8_t[]){BSP_PMU_PROBE_REG},
        1,
        &chip_id,
        sizeof(chip_id),
        pdMS_TO_TICKS(100)
    );
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "AXP2101 probe ok, reg0x%02X=0x%02X", BSP_PMU_PROBE_REG, chip_id);
        return ESP_OK;
    }

    ESP_LOGW(TAG, "AXP2101 probe failed, continue with default board power state");
    return ESP_OK;
}

static esp_err_t bsp_lcd_hw_reset(void)
{
    const gpio_config_t rst_cfg = {
        .pin_bit_mask = 1ULL << BSP_LCD_RST,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_RETURN_ON_ERROR(gpio_config(&rst_cfg), TAG, "lcd reset gpio config failed");
    gpio_set_level(BSP_LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(BSP_LCD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(BSP_LCD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
    return ESP_OK;
}

static esp_err_t bsp_lcd_bus_init(void)
{
    const spi_bus_config_t bus_cfg = CO5300_PANEL_BUS_QSPI_CONFIG(
        BSP_LCD_PCLK,
        BSP_LCD_DATA0,
        BSP_LCD_DATA1,
        BSP_LCD_DATA2,
        BSP_LCD_DATA3,
        BSP_LCD_H_RES * BSP_LCD_DMA_LINES * sizeof(uint16_t)
    );

    esp_err_t err = spi_bus_initialize(BSP_LCD_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    const esp_lcd_panel_io_spi_config_t io_cfg = CO5300_PANEL_IO_QSPI_CONFIG(BSP_LCD_CS, NULL, NULL);
    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)BSP_LCD_HOST, &io_cfg, &s_io_handle),
        TAG,
        "new panel io failed"
    );

    const co5300_vendor_config_t vendor_cfg = {
        .flags = {
            .use_qspi_interface = 1,
        },
    };

    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = BSP_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = BSP_LCD_BPP,
        .vendor_config = (void *)&vendor_cfg,
    };

    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_co5300(s_io_handle, &panel_cfg, &s_panel_handle), TAG, "new panel failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel_handle), TAG, "panel reset failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel_handle), TAG, "panel init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel_handle, true), TAG, "panel display on failed");
    return ESP_OK;
}

static esp_err_t bsp_draw_region(const uint16_t *pixels, size_t width, size_t height, size_t start_x, size_t start_y)
{
    ESP_RETURN_ON_FALSE(s_display_ready, ESP_ERR_INVALID_STATE, TAG, "display not ready");
    ESP_RETURN_ON_FALSE(pixels != NULL, ESP_ERR_INVALID_ARG, TAG, "pixels is null");

    const size_t row_bytes = width * sizeof(uint16_t);
    const size_t chunk_pixels = width * BSP_LCD_DMA_LINES;
    uint16_t *dma_buf = heap_caps_malloc(chunk_pixels * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(dma_buf != NULL, ESP_ERR_NO_MEM, TAG, "dma buffer alloc failed");

    esp_err_t err = ESP_OK;
    for (size_t y = 0; y < height; y += BSP_LCD_DMA_LINES) {
        size_t lines = height - y;
        if (lines > BSP_LCD_DMA_LINES) {
            lines = BSP_LCD_DMA_LINES;
        }

        memcpy(dma_buf, pixels + (y * width), row_bytes * lines);
        err = esp_lcd_panel_draw_bitmap(
            s_panel_handle,
            start_x,
            start_y + y,
            start_x + width,
            start_y + y + lines,
            dma_buf
        );
        if (err != ESP_OK) {
            break;
        }
    }

    free(dma_buf);
    return err;
}

esp_err_t bsp_display_init(void)
{
    if (s_display_ready) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(bsp_axp2101_init(), TAG, "pmu init failed");
    ESP_RETURN_ON_ERROR(bsp_lcd_hw_reset(), TAG, "lcd hw reset failed");
    ESP_RETURN_ON_ERROR(bsp_lcd_bus_init(), TAG, "lcd bus init failed");

    s_display_ready = true;
    ESP_LOGI(TAG, "CO5300 QSPI AMOLED ready");
    return ESP_OK;
}

esp_err_t bsp_display_clear(uint16_t rgb565)
{
    const size_t total_pixels = BSP_LCD_H_RES * BSP_LCD_DMA_LINES;
    uint16_t *line_buf = heap_caps_malloc(total_pixels * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    ESP_RETURN_ON_FALSE(line_buf != NULL, ESP_ERR_NO_MEM, TAG, "clear buffer alloc failed");

    for (size_t i = 0; i < total_pixels; ++i) {
        line_buf[i] = rgb565;
    }

    esp_err_t err = ESP_OK;
    for (size_t y = 0; y < BSP_LCD_V_RES; y += BSP_LCD_DMA_LINES) {
        size_t lines = BSP_LCD_V_RES - y;
        if (lines > BSP_LCD_DMA_LINES) {
            lines = BSP_LCD_DMA_LINES;
        }

        err = esp_lcd_panel_draw_bitmap(s_panel_handle, 0, y, BSP_LCD_H_RES, y + lines, line_buf);
        if (err != ESP_OK) {
            break;
        }
    }

    free(line_buf);
    return err;
}

esp_err_t bsp_display_draw_rgb565_image(const uint16_t *pixels, size_t width, size_t height, bool center_image)
{
    ESP_RETURN_ON_FALSE(width > 0 && height > 0, ESP_ERR_INVALID_ARG, TAG, "invalid image size");
    ESP_RETURN_ON_ERROR(bsp_display_clear(0x0000), TAG, "clear before draw failed");

    size_t draw_width = width > BSP_LCD_H_RES ? BSP_LCD_H_RES : width;
    size_t draw_height = height > BSP_LCD_V_RES ? BSP_LCD_V_RES : height;
    size_t start_x = 0;
    size_t start_y = 0;

    if (center_image) {
        start_x = (BSP_LCD_H_RES - draw_width) / 2;
        start_y = (BSP_LCD_V_RES - draw_height) / 2;
    }

    return bsp_draw_region(pixels, draw_width, draw_height, start_x, start_y);
}

esp_err_t bsp_display_show_badge_image(const char *path)
{
    ESP_RETURN_ON_FALSE(path != NULL, ESP_ERR_INVALID_ARG, TAG, "badge image path is null");
    ESP_LOGW(TAG, "Badge file rendering is not wired in this AMOLED demo: %s", path);
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t bsp_display_show_badge_empty(void)
{
    ESP_RETURN_ON_ERROR(bsp_display_clear(0x0000), TAG, "clear failed");
    ESP_LOGW(TAG, "Badge repository empty");
    return ESP_OK;
}

esp_err_t bsp_display_show_badge_error(const char *message)
{
    ESP_RETURN_ON_ERROR(bsp_display_clear(0x0000), TAG, "clear failed");
    ESP_LOGE(TAG, "Badge render request failed: %s", message ? message : "unknown error");
    return ESP_OK;
}
