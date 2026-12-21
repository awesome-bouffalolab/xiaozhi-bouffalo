#include "bl_net_time.h"

#include <string.h>
#include <sys/time.h>

#include "esp_log.h"
#include "mbedtls/platform_time.h"
#include "net_io.h"
#include "net_random.h"

#define NTP_PACKET_SIZE 48
#define NTP_EPOCH_OFFSET UINT32_C(2208988800)
#define MIN_UNIX_TIME INT32_C(1704067200)  // 2024-01-01 UTC

static bool valid_time(int64_t seconds) { return seconds >= MIN_UNIX_TIME && seconds <= INT32_MAX; }

// Only provision before opening network sessions. A failed readback must not
// be mistaken for a trusted clock just because the year looks plausible.
static bool clock_rejected;

esp_err_t bl_net_time_set_utc(uint32_t seconds) {
    if (!valid_time(seconds))
        return ESP_ERR_INVALID_ARG;
    clock_rejected = true;
    struct timeval utc = {.tv_sec = (time_t)seconds};
    if (settimeofday(&utc, NULL) != 0)
        return ESP_FAIL;
    int64_t now = mbedtls_time(NULL);
    // BL616CL port_time.c returns timestamp_base + RTC ticks / 32768. On
    // retained counters setting the compare register does not reset the ticks.
    // Correct the observed positive bias once, not the requested UTC or TLS policy.
    const int64_t bias = now - (int64_t)seconds;
    if (bias > 1 && bias < seconds) {
        utc.tv_sec = (time_t)(seconds - bias);
        if (settimeofday(&utc, NULL) != 0)
            return ESP_FAIL;
        now = mbedtls_time(NULL);
        ESP_LOGI("net", "RTC base corrected by %lu s", (unsigned long)bias);
    }
    if (!valid_time(now) || now < seconds || now - seconds > 1)
        return ESP_ERR_INVALID_STATE;
    clock_rejected = false;
    return ESP_OK;
}

// The connected UDP socket filters the source address and port. Check that this
// synchronized v3/v4 server echoed our full random transmit timestamp. This
// rejects stray datagrams, not on-path forgery: plain SNTP is not authenticated.
static esp_err_t accept_reply(const uint8_t* reply, int size, const uint8_t* request) {
    if (size != NTP_PACKET_SIZE) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    unsigned version = (reply[0] >> 3) & 7;
    if ((reply[0] & 7) != 4 || (reply[0] >> 6) == 3 || (version != 3 && version != 4) ||
        reply[1] == 0 || reply[1] > 15 || memcmp(reply + 24, request + 40, 8) != 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    uint32_t ntp = ((uint32_t)reply[40] << 24) | ((uint32_t)reply[41] << 16) |
                   ((uint32_t)reply[42] << 8) | reply[43];
    // Unsigned subtraction covers the NTP era rollover in February 2036.
    uint32_t seconds = ntp - NTP_EPOCH_OFFSET;
    if (!ntp || !valid_time(seconds)) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    return bl_net_time_set_utc(seconds);
}

static esp_err_t sync_from(const char* server, int64_t deadline) {
    uint8_t request[NTP_PACKET_SIZE] = {0x23};  // Version 4, client mode
    if (bl_net_random(request + 40, 8) != 0) {
        ESP_LOGW("net", "SNTP entropy unavailable");
        return ESP_FAIL;
    }
    int fd;
    esp_err_t err = bl_net_connect(server, 123, true, deadline, &fd);
    if (err != ESP_OK) {
        ESP_LOGW("net", "SNTP %s DNS/UDP setup: %s", server, esp_err_to_name(err));
        return err;
    }
    if (bl_net_send(fd, request, sizeof(request)) != NTP_PACKET_SIZE) {
        ESP_LOGW("net", "SNTP %s send failed", server);
        err = ESP_FAIL;
    } else {
        err = bl_net_wait(fd, false, deadline);
        if (err == ESP_OK) {
            uint8_t reply[NTP_PACKET_SIZE + 1];  // Detect oversized or truncated datagrams.
            int size = bl_net_recv(fd, reply, sizeof(reply));
            err = accept_reply(reply, size, request);
            if (err != ESP_OK)
                ESP_LOGW("net", "SNTP %s reply/clock: %s (%d bytes)", server, esp_err_to_name(err),
                         size);
        } else {
            ESP_LOGW("net", "SNTP %s UDP 123 receive: %s", server, esp_err_to_name(err));
        }
    }
    bl_net_close(fd);
    return err;
}

esp_err_t bl_net_time_sync(uint32_t timeout_ms) {
    if (!clock_rejected && valid_time(mbedtls_time(NULL))) {
        return ESP_OK;
    }
    if (timeout_ms == 0) {
        return ESP_ERR_TIMEOUT;
    }
    if (timeout_ms > INT32_MAX) {
        return ESP_ERR_INVALID_ARG;  // lwIP select uses signed 32-bit milliseconds.
    }
    static const char* const servers[] = {"ntp.aliyun.com", "time.cloudflare.com"};
    const size_t count = sizeof(servers) / sizeof(servers[0]);
    int64_t deadline = bl_net_deadline(timeout_ms);
    esp_err_t err = ESP_ERR_TIMEOUT;
    for (size_t i = 0; i < count; ++i) {
        int64_t now = esp_timer_get_time();
        if (now >= deadline) {
            return ESP_ERR_TIMEOUT;
        }
        // Reserve time for the second server even if the first DNS lookup stalls.
        err = sync_from(servers[i], now + (deadline - now) / (count - i));
        if (err == ESP_OK) {
            break;
        }
    }
    return err;
}
