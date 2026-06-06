#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t stt_client_open(void);
esp_err_t stt_client_send(const uint8_t *data, size_t len);
esp_err_t stt_client_close(void);
