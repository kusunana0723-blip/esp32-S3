#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t audio_ringbuf_init(size_t size_bytes);
esp_err_t audio_ringbuf_push(const uint8_t *data, size_t len);
