#include "net_io.h"

#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "esp_log.h"
#include "lwip/dns.h"
#include "lwip/sockets.h"
#include "lwip/tcpip.h"

// lwIP getaddrinfo() cannot be given a deadline. Dispatch its asynchronous DNS
// primitive on the TCP/IP thread. Keep both the name and completion object alive
// for a late callback even if the caller has timed out and freed its TLS handle.
typedef struct {
    SemaphoreHandle_t done;
    unsigned refs;
    uint32_t address;
    char host[];
} dns_query_t;

static void dns_release(dns_query_t* query) {
    taskENTER_CRITICAL();
    bool last = --query->refs == 0;
    taskEXIT_CRITICAL();
    if (last) {
        vSemaphoreDelete(query->done);
        free(query);
    }
}

static void dns_complete(const char* name, const ip_addr_t* ip, void* arg) {
    (void)name;
    dns_query_t* query = arg;
    if (ip && IP_IS_V4(ip)) {
        query->address = ip4_addr_get_u32(ip_2_ip4(ip));
    }
    xSemaphoreGive(query->done);
    dns_release(query);
}

static void dns_start(void* arg) {
    dns_query_t* query = arg;
    ip_addr_t ip;
    err_t err =
        dns_gethostbyname_addrtype(query->host, &ip, dns_complete, query, LWIP_DNS_ADDRTYPE_IPV4);
    if (err != ERR_INPROGRESS) {
        dns_complete(NULL, err == ERR_OK ? &ip : NULL, query);
    }
}

static esp_err_t resolve_ipv4(const char* host, int64_t deadline, uint32_t* address) {
    size_t size = strlen(host) + 1;
    if (size > DNS_MAX_NAME_LENGTH) {
        return ESP_ERR_INVALID_ARG;
    }
    dns_query_t* query = calloc(1, sizeof(*query) + size);
    if (!query) {
        return ESP_ERR_NO_MEM;
    }
    query->done = xSemaphoreCreateBinary();
    if (!query->done) {
        free(query);
        return ESP_ERR_NO_MEM;
    }
    memcpy(query->host, host, size);
    query->refs = 2;
    esp_err_t result;
    if (tcpip_try_callback(dns_start, query) != ERR_OK) {
        query->refs = 1;  // No callback was scheduled.
        result = ESP_FAIL;
    } else if (xSemaphoreTake(query->done, bl_net_ticks_left(deadline)) != pdTRUE) {
        result = ESP_ERR_TIMEOUT;
    } else {
        *address = query->address;
        result = *address ? ESP_OK : ESP_ERR_NOT_FOUND;
    }
    dns_release(query);
    return result;
}

esp_err_t bl_net_wait(int fd, bool writable, int64_t deadline) {
    int64_t us = deadline - esp_timer_get_time();
    if (us <= 0) {
        return ESP_ERR_TIMEOUT;
    }
    struct timeval wait = {.tv_sec = us / 1000000, .tv_usec = us % 1000000};
    fd_set ready, error;
    FD_ZERO(&ready);
    FD_ZERO(&error);
    FD_SET(fd, &ready);
    FD_SET(fd, &error);
    int rc = lwip_select(fd + 1, writable ? NULL : &ready, writable ? &ready : NULL, &error, &wait);
    if (rc == 0) {
        return ESP_ERR_TIMEOUT;
    }
    return rc > 0 && !FD_ISSET(fd, &error) && FD_ISSET(fd, &ready) ? ESP_OK : ESP_FAIL;
}

esp_err_t bl_net_connect(const char* host, uint16_t port, bool udp, int64_t deadline, int* out_fd) {
    if (esp_timer_get_time() >= deadline) {
        return ESP_ERR_TIMEOUT;
    }
    struct sockaddr_in addr = {
        .sin_len = sizeof(addr), .sin_family = AF_INET, .sin_port = lwip_htons(port)};
    esp_err_t result = resolve_ipv4(host, deadline, &addr.sin_addr.s_addr);
    if (result != ESP_OK || esp_timer_get_time() >= deadline) {
        if (result == ESP_OK)
            result = ESP_ERR_TIMEOUT;
        ESP_LOGW("net", "DNS lookup: %s", esp_err_to_name(result));
        return result;
    }
    int fd = lwip_socket(AF_INET, udp ? SOCK_DGRAM : SOCK_STREAM, udp ? IPPROTO_UDP : IPPROTO_TCP);
    if (fd < 0) {
        ESP_LOGW("net", "Socket allocation failed");
        return ESP_FAIL;
    }
    int nonblocking = 1;
    if (fd >= LWIP_SELECT_MAXNFDS || lwip_ioctl(fd, FIONBIO, &nonblocking) != 0) {
        result = ESP_FAIL;
    } else if (lwip_connect(fd, (const struct sockaddr*)&addr, sizeof(addr)) != 0) {
        // The SDK's lwIP and libc may use different EINPROGRESS values.
        if (udp || errno != err_to_errno(ERR_INPROGRESS)) {
            result = ESP_FAIL;
        } else {
            result = bl_net_wait(fd, true, deadline);
            int error = 0;
            socklen_t len = sizeof(error);
            if (result == ESP_OK &&
                (lwip_getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) != 0 || error != 0)) {
                result = ESP_FAIL;
            }
        }
    }
    if (result == ESP_OK) {
        *out_fd = fd;
    } else {
        ESP_LOGW("net", "%s connect: %s", udp ? "UDP" : "TCP", esp_err_to_name(result));
        lwip_close(fd);
    }
    return result;
}

static int io_result(ssize_t n) {
    if (n >= 0) {
        return (int)n;
    }
    return errno == err_to_errno(ERR_WOULDBLOCK) || errno == EINTR ? BL_NET_AGAIN : -1;
}

int bl_net_send(int fd, const void* data, size_t len) {
    return io_result(lwip_send(fd, data, len, MSG_DONTWAIT));
}

int bl_net_recv(int fd, void* data, size_t len) {
    return io_result(lwip_recv(fd, data, len, MSG_DONTWAIT));
}

int bl_net_close(int fd) { return lwip_close(fd); }
