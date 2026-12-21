#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_event.h"

// Only one join can be in flight. Each attempt ends at DISCONNECTED;
// duplicate notifications coalesce, and address changes sample the live lease.
enum {
    BL_SCAN_FAILED = 1u << 6,
    BL_SCAN_DONE = 1u << 5,
    BL_STA_START = 1u << 0,
    BL_STA_CONNECTED = 1u << 1,
    BL_STA_DISCONNECTED = 1u << 2,
    BL_STA_GOT_IP = 1u << 3,
    BL_STA_LOST_IP = 1u << 4,
};

bool bl_esp_event_ready(void);
bool bl_esp_event_notify(uint32_t signals);
void bl_esp_event_dispatch(esp_event_base_t base, int32_t id, void* data);
void bl_esp_wifi_process(uint32_t signals);
