#pragma once

#include <stdint.h>

typedef enum {
    APP_EVENT_NONE = 0,
    APP_EVENT_BUTTON_RECORD,
    APP_EVENT_BUTTON_PLAY,
    APP_EVENT_WIFI_CONNECTED,
    APP_EVENT_WIFI_DISCONNECTED,
} app_event_id_t;

typedef struct {
    app_event_id_t id;
    uint32_t data;
} app_event_t;
