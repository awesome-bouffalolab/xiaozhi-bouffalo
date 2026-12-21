#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_system.h"
#ifdef CONFIG_WIFI
#include "esp_wifi.h"
#else
#include "bflb_efuse.h"
#endif

#include "bflb_common.h"
#include "bflb_flash.h"
#include "bflb_sec_trng.h"
#include "bl616cl_glb.h"
#include "mm.h"

void esp_system_abort(const char* details) {
    printf("ESP abort: %s\r\n", details ? details : "unknown");
    abort();
}

void esp_fill_random(void* dest, size_t len) {
    // No insecure fallback: WebSocket keys, mask bytes and UUIDs require entropy.
    while (len) {
        size_t count = len < 32 ? len : 32;
        uintptr_t flags = bflb_irq_save();
        int rc = dest ? bflb_trng_readlen(dest, count) : -1;
        bflb_irq_restore(flags);
        if (rc != 0)
            abort();
        dest = (uint8_t*)dest + count;
        len -= count;
    }
}

uint32_t esp_random(void) {
    uint32_t r;
    esp_fill_random(&r, sizeof(r));
    return r;
}

esp_err_t esp_flash_get_size(esp_flash_t* chip, uint32_t* size) {
    if (!size)
        return ESP_ERR_INVALID_ARG;
    if (chip)
        return ESP_ERR_NOT_SUPPORTED;
    *size = bflb_flash_get_size();
    return *size ? ESP_OK : ESP_FAIL;
}

esp_err_t esp_read_mac(uint8_t* mac, esp_mac_type_t type) {
    if (!mac)
        return ESP_ERR_INVALID_ARG;
    memset(mac, 0, 6);
#ifdef BL_ESP_PROVISION
    if(type == ESP_MAC_WIFI_SOFTAP) return esp_wifi_get_mac(WIFI_IF_AP, mac);
#endif
    if (type != ESP_MAC_WIFI_STA)
        return ESP_ERR_NOT_SUPPORTED;
#ifdef CONFIG_WIFI
    return esp_wifi_get_mac(WIFI_IF_STA, mac);
#else
    return bflb_efuse_read_mac_address(mac, 0) == 0 ? ESP_OK : ESP_FAIL;
#endif
}

void esp_chip_info(esp_chip_info_t* info) {
    if (!info)
        return;
    uint8_t chip = 0, version = 0;
    bflb_get_chip_type(&chip, &version);
    *info = (esp_chip_info_t){
        .model = chip, .revision = version, .cores = 1, .features = CHIP_FEATURE_WIFI_BGN};
}

esp_reset_reason_t esp_reset_reason(void) {
    GLB_RESET_RECORD_Type r = {0};
    if (GLB_Get_Reset_Reason(&r) != SUCCESS)
        return ESP_RST_UNKNOWN;
    if (r.reset_recorder_wdt_rst_n)
        return ESP_RST_WDT;
    if (r.reset_recorder_ext_rst_n)
        return ESP_RST_EXT;
    if (r.reset_recorder_pds_reset)
        return ESP_RST_DEEPSLEEP;
    if (r.reset_recorder_sys_reset_n || r.reset_recorder_cpu_sys_rstreq_n)
        return ESP_RST_SW;
    return r.reset_recorder_ana_powb || r.reset_recorder_cpu_porst_n ? ESP_RST_POWERON
                                                                     : ESP_RST_UNKNOWN;
}

uint32_t esp_get_free_heap_size(void) { return kfree_size(0); }
uint32_t esp_get_minimum_free_heap_size(void) { return kmin_free_size(); }

static int heap_for(uint32_t caps) {
    if (caps & ~(MALLOC_CAP_INTERNAL | MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT | MALLOC_CAP_DEFAULT))
        return -1;
    if (caps & MALLOC_CAP_SPIRAM)
        return (caps & MALLOC_CAP_INTERNAL) ? -1 : MM_HEAP_PSRAM_0;
    return (caps & MALLOC_CAP_INTERNAL) ? MM_HEAP_OCRAM_0 : 0;
}

void* heap_caps_malloc(size_t bytes, uint32_t caps) {
    int id = heap_for(caps);
    return id < 0 || !bytes ? NULL : kmalloc(bytes, (uint32_t)id << MM_FLAG_HEAP_SHIFT);
}
void heap_caps_free(void* ptr) { kfree(ptr); }
size_t heap_caps_get_free_size(uint32_t caps) {
    int id = heap_for(caps);
    return id < 0 ? 0 : kfree_size((uint32_t)id);
}
size_t heap_caps_get_minimum_free_size(uint32_t caps) {
    // The SDK tracks only the aggregate watermark, not per-bank minima.
    return heap_for(caps) == 0 ? kmin_free_size() : 0;
}
