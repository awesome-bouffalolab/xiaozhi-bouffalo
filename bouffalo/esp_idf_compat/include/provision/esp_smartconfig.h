#pragma once
#include "esp_event.h"
// SmartConfig is optional and unavailable on this hardware.
#define SC_EVENT ((esp_event_base_t)"SC")
enum { SC_EVENT_SCAN_DONE,SC_EVENT_FOUND_CHANNEL,SC_EVENT_GOT_SSID_PSWD,SC_EVENT_SEND_ACK_DONE };
typedef struct {uint8_t ssid[32],password[64];} smartconfig_event_got_ssid_pswd_t;
typedef struct { int reserved; } smartconfig_start_config_t;
#define SMARTCONFIG_START_CONFIG_DEFAULT() {0}
static inline esp_err_t esp_smartconfig_start(const smartconfig_start_config_t*) { return ESP_ERR_NOT_SUPPORTED; }
static inline esp_err_t esp_smartconfig_stop(void) { return ESP_ERR_NOT_SUPPORTED; }
