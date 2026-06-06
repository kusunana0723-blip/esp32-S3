#include <stdio.h>
#include <string.h>
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/ringbuf.h"
#include "freertos/queue.h"

#include "driver/gpio.h"
#include "driver/i2s_std.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_event.h"
#include "nvs_flash.h"

/* =========================
 * Project Config
 * ========================= */
#define TAG                         "APP_MAIN"

#define SAMPLE_RATE                 16000
#define SAMPLE_BITS                 16
#define SAMPLE_CHANNELS             1

#define AUDIO_FRAME_MS              20
#define AUDIO_BYTES_PER_SAMPLE      (SAMPLE_BITS / 8)
#define AUDIO_CHUNK_BYTES           (SAMPLE_RATE * SAMPLE_CHANNELS * AUDIO_BYTES_PER_SAMPLE * AUDIO_FRAME_MS / 1000)

#define MIC_DMA_DESC_NUM            6
#define MIC_DMA_FRAME_NUM           320
#define SPK_DMA_DESC_NUM            8
#define SPK_DMA_FRAME_NUM           512

#define PCM_RINGBUF_SIZE            (64 * 1024)
#define NET_EVENT_QUEUE_LEN         16

/* TODO: Replace these GPIO mappings with the actual board schematic values. */
#define GPIO_KEY_REC                GPIO_NUM_0
#define GPIO_KEY_PLAY               GPIO_NUM_1

#define I2S_MIC_BCLK                GPIO_NUM_4
#define I2S_MIC_WS                  GPIO_NUM_5
#define I2S_MIC_DIN                 GPIO_NUM_6

#define I2S_SPK_BCLK                GPIO_NUM_7
#define I2S_SPK_WS                  GPIO_NUM_15
#define I2S_SPK_DOUT                GPIO_NUM_16

/* =========================
 * App Events / States
 * ========================= */
typedef enum {
    APP_MODE_IDLE = 0,
    APP_MODE_RECORDING,
    APP_MODE_PLAYING_PODCAST,
    APP_MODE_BADGE,
    APP_MODE_HOROSCOPE,
} app_mode_t;

typedef enum {
    EVT_KEY_REC_PRESSED = 1,
    EVT_KEY_PLAY_PRESSED,
    EVT_STT_SESSION_OPEN,
    EVT_STT_SESSION_CLOSE,
    EVT_WIFI_CONNECTED,
    EVT_WIFI_DISCONNECTED,
} app_evt_id_t;

typedef struct {
    app_evt_id_t id;
    uint32_t data;
} app_evt_t;

enum {
    BIT_WIFI_READY      = BIT0,
    BIT_REC_ACTIVE      = BIT1,
    BIT_PLAY_ACTIVE     = BIT2,
    BIT_STT_CONNECTED   = BIT3,
};

/* =========================
 * Globals
 * ========================= */
static EventGroupHandle_t s_app_evt_group;
static QueueHandle_t s_ctrl_evt_queue;
static RingbufHandle_t s_pcm_ringbuf;

static TaskHandle_t s_task_main_ctrl = NULL;
static TaskHandle_t s_task_audio_in = NULL;
static TaskHandle_t s_task_audio_out = NULL;
static TaskHandle_t s_task_network = NULL;
static TaskHandle_t s_task_ui = NULL;

static i2s_chan_handle_t s_i2s_mic_rx = NULL;
static i2s_chan_handle_t s_i2s_spk_tx = NULL;

static volatile app_mode_t s_app_mode = APP_MODE_IDLE;

/* =========================
 * Forward Declarations
 * ========================= */
static esp_err_t app_peripherals_init(void);
static esp_err_t app_i2s_mic_init(void);
static esp_err_t app_i2s_spk_init(void);
static esp_err_t app_buttons_init(void);
static esp_err_t app_wifi_init_stub(void);

static void task_ui(void *arg);
static void task_audio_in(void *arg);
static void task_audio_out(void *arg);
static void task_network(void *arg);
static void task_main_ctrl(void *arg);

static void IRAM_ATTR button_isr_handler(void *arg);

/* =========================
 * Network STT/LLM Stubs
 * ========================= */
static esp_err_t stt_session_open(void)
{
    ESP_LOGI(TAG, "Open streaming STT session");
    /* TODO:
     * 1. Build HTTPS chunked or WebSocket connection
     * 2. Attach auth headers
     * 3. Set BIT_STT_CONNECTED after remote ready
     */
    xEventGroupSetBits(s_app_evt_group, BIT_STT_CONNECTED);
    return ESP_OK;
}

static esp_err_t stt_stream_send(const uint8_t *data, size_t len)
{
    /* TODO: Stream PCM chunks to remote STT service. */
    (void)data;
    (void)len;
    return ESP_OK;
}

static esp_err_t stt_session_close(void)
{
    ESP_LOGI(TAG, "Close streaming STT session");
    xEventGroupClearBits(s_app_evt_group, BIT_STT_CONNECTED);
    return ESP_OK;
}

/* =========================
 * ISR / Button
 * ========================= */
static void IRAM_ATTR button_isr_handler(void *arg)
{
    const uint32_t gpio_num = (uint32_t)arg;
    BaseType_t high_task_wakeup = pdFALSE;
    app_evt_t evt = {0};

    if (gpio_num == GPIO_KEY_REC) {
        evt.id = EVT_KEY_REC_PRESSED;
    } else if (gpio_num == GPIO_KEY_PLAY) {
        evt.id = EVT_KEY_PLAY_PRESSED;
    } else {
        return;
    }

    xQueueSendFromISR(s_ctrl_evt_queue, &evt, &high_task_wakeup);
    if (high_task_wakeup == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static esp_err_t app_buttons_init(void)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << GPIO_KEY_REC) | (1ULL << GPIO_KEY_PLAY),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io_conf), TAG, "gpio_config failed");
    ESP_RETURN_ON_ERROR(gpio_install_isr_service(ESP_INTR_FLAG_IRAM), TAG, "gpio_install_isr_service failed");
    ESP_RETURN_ON_ERROR(gpio_isr_handler_add(GPIO_KEY_REC, button_isr_handler, (void *)GPIO_KEY_REC), TAG, "rec isr add failed");
    ESP_RETURN_ON_ERROR(gpio_isr_handler_add(GPIO_KEY_PLAY, button_isr_handler, (void *)GPIO_KEY_PLAY), TAG, "play isr add failed");
    return ESP_OK;
}

/* =========================
 * I2S Init
 * ========================= */
static esp_err_t app_i2s_mic_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = MIC_DMA_DESC_NUM;
    chan_cfg.dma_frame_num = MIC_DMA_FRAME_NUM;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, NULL, &s_i2s_mic_rx), TAG, "i2s mic new channel failed");

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
        .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = I2S_MIC_BCLK,
            .ws = I2S_MIC_WS,
            .dout = I2S_GPIO_UNUSED,
            .din = I2S_MIC_DIN,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_i2s_mic_rx, &std_cfg), TAG, "i2s mic init std failed");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_i2s_mic_rx), TAG, "i2s mic enable failed");
    return ESP_OK;
}

static esp_err_t app_i2s_spk_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = SPK_DMA_DESC_NUM;
    chan_cfg.dma_frame_num = SPK_DMA_FRAME_NUM;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan_cfg, &s_i2s_spk_tx, NULL), TAG, "i2s spk new channel failed");

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = I2S_SPK_BCLK,
            .ws = I2S_SPK_WS,
            .dout = I2S_SPK_DOUT,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_i2s_spk_tx, &std_cfg), TAG, "i2s spk init std failed");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_i2s_spk_tx), TAG, "i2s spk enable failed");
    return ESP_OK;
}

/* =========================
 * Tasks
 * ========================= */
static void task_main_ctrl(void *arg)
{
    app_evt_t evt;

    while (1) {
        if (xQueueReceive(s_ctrl_evt_queue, &evt, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        switch (evt.id) {
        case EVT_KEY_REC_PRESSED:
            if (s_app_mode == APP_MODE_RECORDING) {
                ESP_LOGI(TAG, "Stop recording");
                xEventGroupClearBits(s_app_evt_group, BIT_REC_ACTIVE);
                stt_session_close();
                s_app_mode = APP_MODE_IDLE;
            } else if (s_app_mode != APP_MODE_PLAYING_PODCAST) {
                ESP_LOGI(TAG, "Start recording");
                stt_session_open();
                xEventGroupSetBits(s_app_evt_group, BIT_REC_ACTIVE);
                s_app_mode = APP_MODE_RECORDING;
            }
            break;

        case EVT_KEY_PLAY_PRESSED:
            if (s_app_mode == APP_MODE_PLAYING_PODCAST) {
                ESP_LOGI(TAG, "Pause podcast");
                xEventGroupClearBits(s_app_evt_group, BIT_PLAY_ACTIVE);
                s_app_mode = APP_MODE_IDLE;
            } else if (s_app_mode != APP_MODE_RECORDING) {
                ESP_LOGI(TAG, "Play podcast");
                xEventGroupSetBits(s_app_evt_group, BIT_PLAY_ACTIVE);
                s_app_mode = APP_MODE_PLAYING_PODCAST;
            }
            break;

        case EVT_WIFI_CONNECTED:
            xEventGroupSetBits(s_app_evt_group, BIT_WIFI_READY);
            break;

        case EVT_WIFI_DISCONNECTED:
            xEventGroupClearBits(s_app_evt_group, BIT_WIFI_READY | BIT_STT_CONNECTED);
            break;

        default:
            break;
        }
    }
}

static void task_audio_in(void *arg)
{
    uint8_t *pcm_buf = heap_caps_malloc(AUDIO_CHUNK_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t bytes_read = 0;

    configASSERT(pcm_buf);

    while (1) {
        EventBits_t bits = xEventGroupWaitBits(
            s_app_evt_group,
            BIT_REC_ACTIVE,
            pdFALSE,
            pdFALSE,
            portMAX_DELAY
        );

        if ((bits & BIT_REC_ACTIVE) == 0) {
            continue;
        }

        esp_err_t err = i2s_channel_read(s_i2s_mic_rx, pcm_buf, AUDIO_CHUNK_BYTES, &bytes_read, pdMS_TO_TICKS(100));
        if (err == ESP_OK && bytes_read > 0) {
            BaseType_t ok = xRingbufferSend(s_pcm_ringbuf, pcm_buf, bytes_read, pdMS_TO_TICKS(20));
            if (ok != pdTRUE) {
                ESP_LOGW(TAG, "PCM ringbuffer full, drop %u bytes", (unsigned)bytes_read);
            }
        }
    }
}

static void task_network(void *arg)
{
    while (1) {
        EventBits_t bits = xEventGroupWaitBits(
            s_app_evt_group,
            BIT_WIFI_READY | BIT_REC_ACTIVE,
            pdFALSE,
            pdTRUE,
            portMAX_DELAY
        );

        if ((bits & (BIT_WIFI_READY | BIT_REC_ACTIVE)) != (BIT_WIFI_READY | BIT_REC_ACTIVE)) {
            continue;
        }

        size_t item_size = 0;
        uint8_t *pcm = (uint8_t *)xRingbufferReceive(s_pcm_ringbuf, &item_size, pdMS_TO_TICKS(200));
        if (pcm != NULL) {
            if ((xEventGroupGetBits(s_app_evt_group) & BIT_STT_CONNECTED) != 0) {
                stt_stream_send(pcm, item_size);
            }
            vRingbufferReturnItem(s_pcm_ringbuf, pcm);
        }

        /* TODO:
         * 1. Read partial STT results
         * 2. Trigger LLM summarization
         * 3. Sync summary to Notion/Webhook
         * 4. Push status updates to LVGL UI
         */
    }
}

static void task_audio_out(void *arg)
{
    uint8_t *out_buf = heap_caps_malloc(2048, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t out_len = 0;

    configASSERT(out_buf);

    while (1) {
        EventBits_t bits = xEventGroupWaitBits(
            s_app_evt_group,
            BIT_PLAY_ACTIVE,
            pdFALSE,
            pdFALSE,
            portMAX_DELAY
        );

        if ((bits & BIT_PLAY_ACTIVE) == 0) {
            continue;
        }

        /* TODO:
         * 1. Download podcast stream
         * 2. Decode MP3/AAC to PCM
         * 3. Push PCM to speaker I2S DMA
         */
        memset(out_buf, 0, 2048);
        i2s_channel_write(s_i2s_spk_tx, out_buf, 2048, &out_len, pdMS_TO_TICKS(100));
    }
}

static void task_ui(void *arg)
{
    while (1) {
        /* TODO:
         * 1. Run lv_timer_handler()
         * 2. Switch pages and refresh widgets
         * 3. Visualize record/upload/summary/playback states
         */
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* =========================
 * App Init
 * ========================= */
static esp_err_t app_wifi_init_stub(void)
{
    /* TODO:
     * 1. esp_netif_init()
     * 2. esp_event_loop_create_default()
     * 3. Wi-Fi STA provisioning/reconnect state machine
     * 4. Notify EVT_WIFI_CONNECTED after successful link
     */
    app_evt_t evt = {
        .id = EVT_WIFI_CONNECTED,
        .data = 0,
    };
    xQueueSend(s_ctrl_evt_queue, &evt, 0);
    return ESP_OK;
}

static esp_err_t app_peripherals_init(void)
{
    ESP_RETURN_ON_ERROR(app_buttons_init(), TAG, "buttons init failed");
    ESP_RETURN_ON_ERROR(app_i2s_mic_init(), TAG, "mic init failed");
    ESP_RETURN_ON_ERROR(app_i2s_spk_init(), TAG, "spk init failed");
    ESP_RETURN_ON_ERROR(app_wifi_init_stub(), TAG, "wifi init failed");
    return ESP_OK;
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());

    s_app_evt_group = xEventGroupCreate();
    s_ctrl_evt_queue = xQueueCreate(NET_EVENT_QUEUE_LEN, sizeof(app_evt_t));
    s_pcm_ringbuf = xRingbufferCreate(PCM_RINGBUF_SIZE, RINGBUF_TYPE_BYTEBUF);

    configASSERT(s_app_evt_group);
    configASSERT(s_ctrl_evt_queue);
    configASSERT(s_pcm_ringbuf);

    ESP_ERROR_CHECK(app_peripherals_init());

    xTaskCreatePinnedToCore(task_main_ctrl, "Task_Main_Ctrl", 4096, NULL, 9, &s_task_main_ctrl, 1);
    xTaskCreatePinnedToCore(task_audio_in, "Task_Audio_In", 6144, NULL, 8, &s_task_audio_in, 0);
    xTaskCreatePinnedToCore(task_audio_out, "Task_Audio_Out", 6144, NULL, 8, &s_task_audio_out, 0);
    xTaskCreatePinnedToCore(task_network, "Task_Network", 8192, NULL, 6, &s_task_network, 1);
    xTaskCreatePinnedToCore(task_ui, "Task_UI", 6144, NULL, 5, &s_task_ui, 1);

    ESP_LOGI(TAG, "System started");
}
