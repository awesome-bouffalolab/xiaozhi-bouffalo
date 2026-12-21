#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_event.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct esp_netif_obj esp_netif_t;
typedef struct {
    uint32_t addr;  // Network byte order, as returned by lwIP.
} esp_ip4_addr_t;
typedef struct {
    esp_ip4_addr_t ip;
    esp_ip4_addr_t netmask;
    esp_ip4_addr_t gw;
} esp_netif_ip_info_t;

#ifndef IPSTR
#define IPSTR "%d.%d.%d.%d"
#endif
#ifndef IP2STR
#define IP2STR(ip)                                                      \
    ((const uint8_t*)&(ip)->addr)[0], ((const uint8_t*)&(ip)->addr)[1], \
        ((const uint8_t*)&(ip)->addr)[2], ((const uint8_t*)&(ip)->addr)[3]
#endif

ESP_EVENT_DECLARE_BASE(IP_EVENT);
typedef enum { IP_EVENT_STA_GOT_IP = 0 } ip_event_t;
typedef struct {
    esp_netif_t* esp_netif;
    esp_netif_ip_info_t ip_info;
    bool ip_changed;
} ip_event_got_ip_t;

esp_err_t esp_netif_init(void);
esp_netif_t* esp_netif_create_default_wifi_sta(void);
esp_err_t esp_netif_get_ip_info(esp_netif_t* netif, esp_netif_ip_info_t* info);

#ifdef __cplusplus
}
#endif
