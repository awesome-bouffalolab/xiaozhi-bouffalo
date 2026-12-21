#include "esp_wifi.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "async_event.h"
#include "event_internal.h"
#include "macsw.h"
#include "semphr.h"
#include "task.h"
#include "wifi_mgmr.h"
#include "wl80211.h"
#ifdef BL_ESP_PROVISION
#include "lwip/netif.h"
#include "lwip/ip4_addr.h"
extern struct netif vif2netif[];
#endif

#if !defined(CONFIG_SYSINIT) || !defined(CONFIG_WL80211) || !defined(CONFIG_LWIP) || \
    defined(CONFIG_WL80211_P2P)
#error "The STA adapter requires SYSINIT, lwIP and the non-P2P WL80211 manager"
#endif

ESP_EVENT_DEFINE_BASE(WIFI_EVENT);
ESP_EVENT_DEFINE_BASE(IP_EVENT);

struct esp_netif_obj {
    bool attached;
    esp_netif_ip_info_t lease;
};

typedef enum { OFF, INITIALIZED, STARTED, JOINING, ASSOCIATED, LEAVING } sta_state_t;
static StaticSemaphore_t sta_mutex;
static SemaphoreHandle_t sta_lock;
static esp_netif_t station;
static sta_state_t state;
static wifi_mode_t mode;
static wifi_mgmr_sta_connect_params_t params;
static uint8_t last_bssid[6];
#ifdef BL_ESP_PROVISION
static esp_netif_t hotspot;
static char ap_name[33];
static bool dhcpd, scanning;
static uint8_t ap_channel;
static uint16_t found;
static wifi_mgmr_scan_item_t results[48] __attribute__((section(".psram_noinit.scan"),aligned(16)));
static wifi_mgmr_scan_params_t scan_params;
static void scan_complete(void);
#endif

// The SDK's SI_SUB_WIRELESS hook has already started lwIP, added the STA
// netif and registered the WL80211 manager. Do not initialize any of them twice.
esp_err_t esp_netif_init(void) {
    vTaskSuspendAll();
    if (!sta_lock)
        sta_lock = xSemaphoreCreateMutexStatic(&sta_mutex);
    xTaskResumeAll();
    return sta_lock ? ESP_OK : ESP_ERR_NO_MEM;
}

static esp_err_t unlock(esp_err_t result) {
    xSemaphoreGive(sta_lock);
    return result;
}

static esp_err_t read_ip(esp_netif_ip_info_t* info) {
    // This SDK getter only reads the default STA netif and DNS table. Take a
    // coherent snapshot on the single-core target, never a blocking netifapi
    // call in a critical section. All four output pointers are mandatory.
    uint32_t dns;
    taskENTER_CRITICAL();
    int rc = wifi_mgmr_sta_ip_get(&info->ip.addr, &info->netmask.addr, &info->gw.addr, &dns);
    taskEXIT_CRITICAL();
    return rc == 0 ? ESP_OK : ESP_FAIL;
}

esp_netif_t* esp_netif_create_default_wifi_sta(void) {
    if (!sta_lock || !bl_esp_event_ready() || xSemaphoreTake(sta_lock, portMAX_DELAY) != pdTRUE)
        return NULL;
    if (!station.attached) {
        esp_netif_ip_info_t initial;
        station.attached = read_ip(&initial) == ESP_OK;
    }
    esp_netif_t* result = station.attached ? &station : NULL;
    xSemaphoreGive(sta_lock);
    return result;
}

esp_err_t esp_netif_get_ip_info(esp_netif_t* netif, esp_netif_ip_info_t* info) {
#ifdef BL_ESP_PROVISION
    if(netif==&hotspot && info && hotspot.attached){*info=hotspot.lease;return ESP_OK;}
#endif
    if (netif != &station || !info)
        return ESP_ERR_INVALID_ARG;
    if (!sta_lock || xSemaphoreTake(sta_lock, portMAX_DELAY) != pdTRUE)
        return ESP_ERR_INVALID_STATE;
    if (!station.attached)
        return unlock(ESP_ERR_INVALID_STATE);
    // lwIP may still hold the previous address during link-down or rejoin.
    *info = (esp_netif_ip_info_t){0};
    if (state != ASSOCIATED || !station.lease.ip.addr || !wifi_mgmr_sta_state_get())
        return unlock(ESP_OK);
    return unlock(read_ip(info));
}

static void sdk_event(async_input_event_t event, void* arg) {
    (void)arg;
    // WL80211 invokes this filter from the timer daemon with the scheduler
    // suspended. Never take a mutex, run a user handler or join an AP here.
    if (!event)
        return;
    switch (event->code) {
#ifdef BL_ESP_PROVISION
        case CODE_WIFI_ON_SCAN_DONE:
            bl_esp_event_notify(BL_SCAN_DONE);
            break;
#endif
        case CODE_WIFI_ON_CONNECTED:
            bl_esp_event_notify(BL_STA_CONNECTED);
            break;
        case CODE_WIFI_ON_DISCONNECT:
            bl_esp_event_notify(BL_STA_DISCONNECTED);
            break;
        case CODE_WIFI_ON_GOT_IP:
            bl_esp_event_notify(event->value ? BL_STA_GOT_IP : BL_STA_LOST_IP);
            break;
    }
}

esp_err_t esp_wifi_init(const wifi_init_config_t* config) {
    if (!config || config->magic != WIFI_INIT_CONFIG_MAGIC)
        return ESP_ERR_INVALID_ARG;
    if (config->nvs_enable)
        return ESP_ERR_NOT_SUPPORTED;
    if (!sta_lock || !bl_esp_event_ready() || xSemaphoreTake(sta_lock, portMAX_DELAY) != pdTRUE)
        return ESP_ERR_INVALID_STATE;
#ifdef BL_ESP_PROVISION
    // IDF v6 creates the default STA netif after initializing the radio.
    station.attached = true;
#endif
    if (!station.attached)
        return unlock(ESP_ERR_INVALID_STATE);
    if (state != OFF)
        return unlock(ESP_ERR_WIFI_INIT_STATE);
    // Only the ESP caller owns retries. Otherwise the manager and the
    // DISCONNECTED handler can race to submit the next join.
    if (wifi_mgmr_sta_autoconnect_disable() != 0)
        return unlock(ESP_FAIL);
    if (async_register_event_filter(EV_WIFI, sdk_event, NULL) != 0)
        return unlock(ESP_ERR_NO_MEM);
    state = INITIALIZED;
    return unlock(ESP_OK);
}

static bool lock_wifi(void) {
    if (!sta_lock || xSemaphoreTake(sta_lock, portMAX_DELAY) != pdTRUE)
        return false;
    if (state != OFF)
        return true;
    xSemaphoreGive(sta_lock);
    return false;
}

esp_err_t esp_wifi_set_mode(wifi_mode_t requested) {
    if (!lock_wifi())
        return ESP_ERR_WIFI_NOT_INIT;
#ifdef BL_ESP_PROVISION
    if(requested != WIFI_MODE_STA && requested != WIFI_MODE_APSTA && requested != WIFI_MODE_AP)
#else
    if (requested != WIFI_MODE_STA)
#endif
        return unlock(ESP_ERR_NOT_SUPPORTED);
    mode = requested;
    return unlock(ESP_OK);
}

esp_err_t esp_wifi_set_storage(wifi_storage_t storage) {
    if (!lock_wifi())
        return ESP_ERR_WIFI_NOT_INIT;
    // params is the only configuration store; no implicit Flash or PSM writes.
    return unlock(storage == WIFI_STORAGE_RAM ? ESP_OK : ESP_ERR_NOT_SUPPORTED);
}

static bool valid_mac(const uint8_t* mac) {
    static const uint8_t zero[6] = {0};
    return !(mac[0] & 1) && memcmp(mac, zero, sizeof(zero)) != 0;
}

static esp_err_t read_mac(uint8_t* mac) {
    if (wifi_mgmr_sta_mac_get(mac) != 0)
        return ESP_FAIL;
    return valid_mac(mac) ? ESP_OK : ESP_ERR_INVALID_MAC;
}

esp_err_t esp_wifi_get_mac(wifi_interface_t iface, uint8_t mac[6]) {
    if (!mac)
        return ESP_ERR_INVALID_ARG;
#ifdef BL_ESP_PROVISION
    if(iface==WIFI_IF_AP){
        // The SDK AP getter is a stub. Read the interface initialized by SYSINIT.
        memcpy(mac,vif2netif[WL80211_VIF_AP].hwaddr,6);
        if(valid_mac(mac))return ESP_OK;
        esp_err_t rc=read_mac(mac);
        if(rc==ESP_OK) mac[0]^=2;
        return rc;
    }
    if(iface==WIFI_IF_STA && state==OFF)return read_mac(mac);
#endif
    if (iface != WIFI_IF_STA)
        return ESP_ERR_WIFI_IF;
    if (!lock_wifi())
        return ESP_ERR_WIFI_NOT_INIT;
    return unlock(read_mac(mac));
}

esp_err_t esp_wifi_set_config(wifi_interface_t iface, wifi_config_t* config) {
    if (!config)
        return ESP_ERR_INVALID_ARG;
#ifdef BL_ESP_PROVISION
    if(iface==WIFI_IF_AP){
        if(!lock_wifi())return ESP_ERR_WIFI_NOT_INIT;
        size_t len=config->ap.ssid_len;
        if(!len)len=strnlen((const char*)config->ap.ssid,32);
        if(!len || len>32 || config->ap.channel>13)return unlock(ESP_ERR_INVALID_ARG);
        if(config->ap.authmode!=WIFI_AUTH_OPEN)return unlock(ESP_ERR_NOT_SUPPORTED);
        memcpy(ap_name,config->ap.ssid,len);
        ap_name[len]=0;ap_channel=config->ap.channel;
        return unlock(ESP_OK);
    }
#endif
    if (iface != WIFI_IF_STA)
        return ESP_ERR_WIFI_IF;
    if (!lock_wifi())
        return ESP_ERR_WIFI_NOT_INIT;
#ifdef BL_ESP_PROVISION
    if(mode!=WIFI_MODE_STA && mode!=WIFI_MODE_APSTA)
#else
    if (mode != WIFI_MODE_STA)
#endif
        return unlock(ESP_ERR_WIFI_MODE);
    if (state != INITIALIZED && state != STARTED)
        return unlock(ESP_ERR_WIFI_STATE);

    const wifi_sta_config_t* sta = &config->sta;
    size_t ssid_len = strnlen((const char*)sta->ssid, sizeof(sta->ssid));
    size_t key_len = strnlen((const char*)sta->password, sizeof(sta->password));
    if (!ssid_len)
        return unlock(ESP_ERR_WIFI_SSID);
#ifndef BL_ESP_PROVISION
    if (key_len && key_len < 8)
        return unlock(ESP_ERR_WIFI_PASSWORD);
    if (key_len == 64) {
        // A full-width key must be a hexadecimal PSK, not a truncated passphrase.
        for (size_t i = 0; i < key_len; ++i) {
            if (!strchr("0123456789abcdefABCDEF", sta->password[i]))
                return unlock(ESP_ERR_WIFI_PASSWORD);
        }
    }
#endif
    if (sta->bssid_set && !valid_mac(sta->bssid))
        return unlock(ESP_ERR_INVALID_MAC);
    int frequency = sta->channel ? wl80211_channel_to_freq(sta->channel) : 0;
    if (frequency < 0)
        return unlock(ESP_ERR_INVALID_ARG);

    // The SDK arrays have one extra byte for the terminator, even for a
    // full-width ESP SSID or PSK. Never keep a pointer to the caller's config.
    memset(&params, 0, sizeof(params));
    memcpy(params.ssid, sta->ssid, ssid_len);
    memcpy(params.key, sta->password, key_len);
    if (sta->bssid_set) {
        const uint8_t* b = sta->bssid;
        snprintf(params.bssid_str, sizeof(params.bssid_str), "%02x:%02x:%02x:%02x:%02x:%02x", b[0],
                 b[1], b[2], b[3], b[4], b[5]);
    }
    params.freq1 = (uint16_t)frequency;
    params.pmf_cfg = sta->pmf_cfg.required  ? WL80211_MFP_REQUIRED
                     : sta->pmf_cfg.capable ? WL80211_MFP_OPTIONAL
                                            : WL80211_MFP_NO;
    params.use_dhcp = 1;
    return unlock(ESP_OK);
}

esp_err_t esp_wifi_start(void) {
    if (!lock_wifi())
        return ESP_ERR_WIFI_NOT_INIT;
#ifdef BL_ESP_PROVISION
    if (mode == WIFI_MODE_NULL)
#else
    if (mode != WIFI_MODE_STA)
#endif
        return unlock(ESP_ERR_WIFI_MODE);
    if (state != INITIALIZED)
        return unlock(ESP_ERR_WIFI_STATE);
    // Validate the running driver rather than waiting on the one-shot SDK
    // INIT_DONE event, which may have fired before the filter was attached.
    uint8_t mac[6];
    esp_err_t result = read_mac(mac);
    if (result != ESP_OK)
        return unlock(result);
#ifdef BL_ESP_PROVISION
    if(mode==WIFI_MODE_APSTA || mode==WIFI_MODE_AP){
        if(!hotspot.attached || !ap_name[0] || !dhcpd || !hotspot.lease.ip.addr)
            return unlock(ESP_ERR_INVALID_STATE);
        wifi_mgmr_ap_params_t cfg={.ssid=ap_name,.channel=ap_channel?ap_channel:1,.use_ipcfg=true,.use_dhcpd=true,
            .start=2,.limit=8,.ap_ipaddr=hotspot.lease.ip.addr,.ap_mask=hotspot.lease.netmask.addr};
        if(wifi_mgmr_ap_start(&cfg)!=0)return unlock(ESP_FAIL);
    }
#endif
    state = STARTED;
    if (!bl_esp_event_notify(BL_STA_START)) {
        state = INITIALIZED;
        return unlock(ESP_FAIL);
    }
    return unlock(ESP_OK);
}

esp_err_t esp_wifi_connect(void) {
    if (!lock_wifi())
        return ESP_ERR_WIFI_NOT_INIT;
    if (state == INITIALIZED)
        return unlock(ESP_ERR_WIFI_NOT_STARTED);
    if (state != STARTED)
        return unlock(ESP_ERR_WIFI_STATE);
    if (!params.ssid[0])
        return unlock(ESP_ERR_WIFI_SSID);
#ifdef BL_ESP_PROVISION
    size_t n=strlen(params.key);
    if((n && n<8) || (n==64 && strspn(params.key,"0123456789abcdefABCDEF")!=64) ||
       wifi_mgmr_sta_connect(&params)!=0){
        state=JOINING;
        bl_esp_event_notify(BL_STA_DISCONNECTED);
        return unlock(ESP_OK);
    }
#else
    int rc = wifi_mgmr_sta_connect(&params);
    if (rc == -2)
        return unlock(ESP_ERR_WIFI_STATE);
    if (rc == -3)
        return unlock(ESP_ERR_WIFI_SSID);
    if (rc == -4 || rc == -5)
        return unlock(ESP_ERR_INVALID_ARG);
    if (rc != 0)
        return unlock(ESP_ERR_WIFI_CONN);
#endif
    memset(last_bssid, 0, sizeof(last_bssid));
    state = JOINING;
    return unlock(ESP_OK);
}

esp_err_t esp_wifi_disconnect(void) {
    if (!lock_wifi())
        return ESP_ERR_WIFI_NOT_INIT;
    if (state == INITIALIZED)
        return unlock(ESP_ERR_WIFI_NOT_STARTED);
    if (state != JOINING && state != ASSOCIATED)
        return unlock(ESP_ERR_WIFI_NOT_CONNECT);
    if (wifi_mgmr_sta_disconnect() != 0)
        return unlock(ESP_ERR_WIFI_CONN);
    state = LEAVING;
    return unlock(ESP_OK);
}

static uint8_t disconnect_reason(void) {
    // EV_WIFI's disconnect value is always zero on this port. The manager
    // exposes firmware status and IEEE 802.11 reason as separate values.
    if (state == LEAVING)
        return WIFI_REASON_ASSOC_LEAVE;
    uint16_t reason = wifi_mgmr_sta_info_reason_code_get();
    switch (wifi_mgmr_sta_info_status_code_get()) {
        case WLAN_FW_SCAN_NO_BSSID_AND_CHANNEL:
            return WIFI_REASON_NO_AP_FOUND;
        case WLAN_FW_BEACON_LOSS:
            return WIFI_REASON_BEACON_TIMEOUT;
        case WLAN_FW_AUTHENTICATION_FAIILURE:
        case WLAN_FW_AUTH_ALGO_FAIILURE:
            return WIFI_REASON_AUTH_FAIL;
        case WLAN_FW_ASSOCIATE_FAIILURE:
            return WIFI_REASON_ASSOC_FAIL;
        case WLAN_FW_4WAY_HANDSHAKE_ERROR_PSK_TIMEOUT_FAILURE:
        case WLAN_FW_4WAY_HANDSHAKE_EAPOL3_TIMEOUT:
            return WIFI_REASON_HANDSHAKE_TIMEOUT;
        default:
            return reason && reason <= UINT8_MAX ? (uint8_t)reason : WIFI_REASON_CONNECTION_FAIL;
    }
}

static void disconnected(void) {
    if (!lock_wifi())
        return;
    if (state == JOINING || state == ASSOCIATED || state == LEAVING) {
        wifi_event_sta_disconnected_t data = {.ssid_len = strlen(params.ssid),
                                              .reason = disconnect_reason()};
        memcpy(data.ssid, params.ssid, data.ssid_len);
        memcpy(data.bssid, last_bssid, sizeof(data.bssid));
        station.lease = (esp_netif_ip_info_t){0};
        state = STARTED;
        xSemaphoreGive(sta_lock);
        bl_esp_event_dispatch(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &data);
        return;
    }
    xSemaphoreGive(sta_lock);
}

static void connected(void) {
    if (!lock_wifi())
        return;
    wifi_event_sta_connected_t data = {0};
    // The manager's getters reference last_connect_params, which the driver
    // may replace on link-down. Only copy the fields, never retain its pointer.
    taskENTER_CRITICAL();
    bool up = state == JOINING && wifi_mgmr_sta_state_get();
    if (up) {
        wifi_mgmr_sta_get_bssid(data.bssid);
        wifi_mgmr_sta_channel_get(&data.channel);
        int aid = wifi_mgmr_sta_aid_get();
        if (aid > 0)
            data.aid = (uint16_t)aid;
    }
    taskEXIT_CRITICAL();
    if (up) {
        data.ssid_len = strlen(params.ssid);
        memcpy(data.ssid, params.ssid, data.ssid_len);
        memcpy(last_bssid, data.bssid, sizeof(last_bssid));
        state = ASSOCIATED;
    }
    xSemaphoreGive(sta_lock);
    if (up)
        bl_esp_event_dispatch(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, &data);
}

static void address_changed(uint32_t signals) {
    if (!lock_wifi())
        return;
    ip_event_got_ip_t data = {.esp_netif = &station};
    if (signals & BL_STA_LOST_IP)
        station.lease = (esp_netif_ip_info_t){0};
    bool valid = (signals & BL_STA_GOT_IP) && state == ASSOCIATED && wifi_mgmr_sta_state_get() &&
                 read_ip(&data.ip_info) == ESP_OK && data.ip_info.ip.addr != 0;
    if (valid) {
        data.ip_changed = memcmp(&station.lease, &data.ip_info, sizeof(station.lease)) != 0;
        station.lease = data.ip_info;
    }
    xSemaphoreGive(sta_lock);
    if (valid)
        bl_esp_event_dispatch(IP_EVENT, IP_EVENT_STA_GOT_IP, &data);
}

void bl_esp_wifi_process(uint32_t signals) {
#ifdef BL_ESP_PROVISION
    if(signals & BL_SCAN_DONE)scan_complete();
    if((signals & BL_SCAN_FAILED) && !scanning && state==STARTED)bl_esp_event_dispatch(WIFI_EVENT,WIFI_EVENT_SCAN_DONE,NULL);
#endif
    if (signals & BL_STA_START)
        bl_esp_event_dispatch(WIFI_EVENT, WIFI_EVENT_STA_START, NULL);
    // A down edge supersedes stale association/IP updates from the same join.
    // Make the station retryable before invoking the application callback.
    if (signals & BL_STA_DISCONNECTED) {
        disconnected();
        return;
    }
    if (signals & BL_STA_CONNECTED)
        connected();
    if (signals & (BL_STA_GOT_IP | BL_STA_LOST_IP))
        address_changed(signals);
}

#ifdef BL_ESP_PROVISION
esp_netif_t* esp_netif_create_default_wifi_ap(void){
    hotspot.attached=true; return &hotspot;
}
void esp_netif_destroy_default_wifi(esp_netif_t* iface){
    if(iface==&hotspot){hotspot=(esp_netif_t){0};dhcpd=false;}
    // SYSINIT owns the station netif, including during AP+STA validation.
}
esp_err_t esp_netif_set_hostname(esp_netif_t* iface,const char* name){
#if LWIP_NETIF_HOSTNAME
    static char hostname[64];
    if(iface!=&station || !name || strlen(name)>=sizeof(hostname))return ESP_ERR_INVALID_ARG;
    strcpy(hostname,name);
    netif_set_hostname(&vif2netif[WL80211_VIF_STA],hostname);
    return ESP_OK;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}
esp_err_t esp_netif_set_ip_info(esp_netif_t* iface,const esp_netif_ip_info_t* ip){
    if(iface!=&hotspot || !ip || ip->ip.addr!=ip->gw.addr)return ESP_ERR_INVALID_ARG;
    hotspot.lease=*ip;return ESP_OK;
}
esp_err_t esp_netif_dhcps_start(esp_netif_t* iface){
    if(iface!=&hotspot)return ESP_ERR_INVALID_ARG;
    dhcpd=true;return ESP_OK;
}
esp_err_t esp_netif_dhcps_stop(esp_netif_t* iface){
    if(iface!=&hotspot)return ESP_ERR_INVALID_ARG;
    dhcpd=false;return ESP_OK;
}
char* esp_ip4addr_ntoa(const esp_ip4_addr_t* ip,char* buf,int len){
    if(!ip || !buf || len<16)return NULL;
    snprintf(buf,len,IPSTR,IP2STR(ip));return buf;
}
esp_err_t esp_wifi_stop(void){
    if(!lock_wifi()) return ESP_ERR_WIFI_NOT_INIT;
    if(state==ASSOCIATED || state==JOINING)wifi_mgmr_sta_disconnect();
    if((mode==WIFI_MODE_APSTA || mode==WIFI_MODE_AP) && state!=INITIALIZED)wifi_mgmr_ap_stop();
    state=INITIALIZED;
    scanning=false;found=0;
    memset(&params,0,sizeof(params));
    station.lease=(esp_netif_ip_info_t){0};
    return unlock(ESP_OK);
}
esp_err_t esp_wifi_deinit(void){return ESP_ERR_NOT_SUPPORTED;}
esp_err_t esp_wifi_scan_start(const wifi_scan_config_t* cfg,bool block){
    if(block)return ESP_ERR_NOT_SUPPORTED;
    if(!lock_wifi())return ESP_ERR_WIFI_NOT_INIT;
    if(state!=STARTED || scanning)return unlock(ESP_ERR_WIFI_STATE);
    memset(&scan_params,0,sizeof(scan_params));
    if(cfg){
        for(int c=1;c<=13 && scan_params.channels_cnt<(int)sizeof(scan_params.channels);c++)
            if(cfg->channel==c || (cfg->channel_bitmap.ghz_2_channels & (1U<<c)))scan_params.channels[scan_params.channels_cnt++]=c;
    }
    scanning=true;found=0;
    // A failed submission must not strand clients waiting for SCAN_DONE.
    if(wifi_mgmr_sta_scan(&scan_params)!=0) {
        scanning=false;
        xSemaphoreGive(sta_lock);
        bl_esp_event_notify(BL_SCAN_FAILED);
        return ESP_FAIL;
    }
    return unlock(ESP_OK);
}
esp_err_t esp_wifi_scan_stop(void){
    if(!lock_wifi())return ESP_ERR_WIFI_NOT_INIT;
    scanning=false;
    return unlock(ESP_OK);
}
static void scan_complete(void){
    if(!lock_wifi())return;
    bool deliver=scanning && state==STARTED;
    scanning=false;
    if(deliver)found=wifi_mgmr_sta_scanlist_dump(results,48);
    xSemaphoreGive(sta_lock);
    if(deliver)bl_esp_event_dispatch(WIFI_EVENT,WIFI_EVENT_SCAN_DONE,NULL);
}
esp_err_t esp_wifi_scan_get_ap_num(uint16_t* n){
    if(!n || !lock_wifi())return ESP_ERR_INVALID_ARG;
    *n=found;return unlock(ESP_OK);
}
esp_err_t esp_wifi_scan_get_ap_records(uint16_t* n,wifi_ap_record_t* out){
    if(!n || (!out && *n) || !lock_wifi())return ESP_ERR_INVALID_ARG;
    if(*n>found)*n=found;
    for(int i=0;i<*n;i++){
        const wifi_mgmr_scan_item_t* r=&results[i];
        out[i]=(wifi_ap_record_t){.primary=r->channel,.rssi=r->rssi,.authmode=(wifi_auth_mode_t)r->auth};
        memcpy(out[i].ssid,r->ssid,32);
        memcpy(out[i].bssid,r->bssid,6);
    }
    found=0;
    return unlock(ESP_OK);
}
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t* info){
    if(!info || !lock_wifi())return ESP_ERR_INVALID_ARG;
    if(state!=ASSOCIATED)return unlock(ESP_ERR_WIFI_NOT_CONNECT);
    int rssi=-100;
    *info=(wifi_ap_record_t){0};
    wifi_mgmr_sta_rssi_get(&rssi);
    wifi_mgmr_sta_channel_get(&info->primary);
    info->rssi=rssi;
    memcpy(info->ssid,params.ssid,32);memcpy(info->bssid,last_bssid,6);
    return unlock(ESP_OK);
}
esp_err_t esp_wifi_set_band_mode(int mode){return mode==WIFI_BAND_MODE_2G_ONLY?ESP_OK:ESP_ERR_NOT_SUPPORTED;}
esp_err_t esp_wifi_set_ps(wifi_ps_type_t ps){return ps==WIFI_PS_NONE?ESP_OK:ESP_ERR_NOT_SUPPORTED;}
esp_err_t esp_wifi_get_max_tx_power(int8_t* p){return ESP_ERR_NOT_SUPPORTED;}
esp_err_t esp_wifi_set_max_tx_power(int8_t p){return ESP_ERR_NOT_SUPPORTED;}
#endif
