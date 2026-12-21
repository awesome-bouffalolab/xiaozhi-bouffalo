#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_event.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { WIFI_MODE_NULL, WIFI_MODE_STA, WIFI_MODE_AP, WIFI_MODE_APSTA } wifi_mode_t;
typedef enum { WIFI_IF_STA, WIFI_IF_AP } wifi_interface_t;
typedef enum { WIFI_STORAGE_FLASH, WIFI_STORAGE_RAM } wifi_storage_t;

#ifdef BL_ESP_PROVISION
typedef enum { WIFI_PS_NONE, WIFI_PS_MIN_MODEM, WIFI_PS_MAX_MODEM } wifi_ps_type_t;
typedef enum { WIFI_AUTH_OPEN, WIFI_AUTH_WEP, WIFI_AUTH_WPA_PSK, WIFI_AUTH_WPA2_PSK, WIFI_AUTH_WPA_WPA2_PSK, WIFI_AUTH_WPA2_ENTERPRISE, WIFI_AUTH_WPA3_PSK, WIFI_AUTH_WPA2_WPA3_PSK } wifi_auth_mode_t;
enum { WIFI_FAST_SCAN, WIFI_ALL_CHANNEL_SCAN, WIFI_CONNECT_AP_BY_SIGNAL, WIFI_BAND_MODE_2G_ONLY };
typedef struct { uint8_t ssid[33],bssid[6], primary; int8_t rssi; wifi_auth_mode_t authmode; } wifi_ap_record_t;
typedef struct { uint8_t mac[6]; int aid; } wifi_event_ap_staconnected_t;
typedef wifi_event_ap_staconnected_t wifi_event_ap_stadisconnected_t;
typedef struct { uint8_t channel; struct { uint32_t ghz_2_channels, ghz_5_channels; } channel_bitmap; } wifi_scan_config_t;
#define CHANNEL_TO_BIT_NUMBER(c) ((c)<=14 ? (c) : 0)
#define CHANNEL_TO_BIT(c) (1U<<CHANNEL_TO_BIT_NUMBER(c))
#endif

// Only the station fields that the WL80211 manager can enforce. Keep SDK
// supplicant types (including wifi_pmf_config_t) out of the public ABI.
typedef struct {
    uint8_t ssid[32];
    uint8_t password[64];
    bool bssid_set;
    uint8_t bssid[6];
    uint8_t channel;
    struct {
        bool capable;
        bool required;
    } pmf_cfg;
#ifdef BL_ESP_PROVISION
    int scan_method, sort_method;
    uint8_t failure_retry_cnt;
    uint16_t listen_interval;
#endif
} wifi_sta_config_t;
typedef union {
    wifi_sta_config_t sta;
#ifdef BL_ESP_PROVISION
    struct { uint8_t ssid[32],password[64],ssid_len,channel,max_connection; wifi_auth_mode_t authmode; } ap;
#endif
} wifi_config_t;

ESP_EVENT_DECLARE_BASE(WIFI_EVENT);
typedef enum {
    WIFI_EVENT_SCAN_DONE = 1,
    WIFI_EVENT_AP_STACONNECTED = 14,
    WIFI_EVENT_AP_STADISCONNECTED = 15,
    WIFI_EVENT_STA_START = 2,
    WIFI_EVENT_STA_CONNECTED = 4,
    WIFI_EVENT_STA_DISCONNECTED = 5,
} wifi_event_t;

typedef enum {
    WIFI_REASON_UNSPECIFIED = 1,
    WIFI_REASON_AUTH_LEAVE = 3,
    WIFI_REASON_ASSOC_LEAVE = 8,
    WIFI_REASON_BEACON_TIMEOUT = 200,
    WIFI_REASON_NO_AP_FOUND = 201,
    WIFI_REASON_AUTH_FAIL = 202,
    WIFI_REASON_ASSOC_FAIL = 203,
    WIFI_REASON_HANDSHAKE_TIMEOUT = 204,
    WIFI_REASON_CONNECTION_FAIL = 205,
} wifi_err_reason_t;

typedef struct {
    uint8_t ssid[32];
    uint8_t ssid_len;
    uint8_t bssid[6];
    uint8_t channel;
    uint16_t aid;
} wifi_event_sta_connected_t;

typedef struct {
    uint8_t ssid[32];
    uint8_t ssid_len;
    uint8_t bssid[6];
    uint8_t reason;
} wifi_event_sta_disconnected_t;

#ifdef __cplusplus
}
#endif
