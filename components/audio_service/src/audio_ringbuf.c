#include "audio_ringbuf.h"

esp_err_t audio_ringbuf_init(size_t size_bytes)
{
    (void)size_bytes;
    return ESP_OK;
}

esp_err_t audio_ringbuf_push(const uint8_t *data, size_t len)
{
    (void)data;
    (void)len;
    return ESP_OK;
}
