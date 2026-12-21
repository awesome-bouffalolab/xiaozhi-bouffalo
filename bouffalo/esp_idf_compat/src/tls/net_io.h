#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_timer.h"
#include "freertos/semphr.h"

// Monotonic deadlines in us, independent of changes to the wall clock.
static inline int64_t bl_net_deadline(uint32_t ms) {
    return esp_timer_get_time() + (int64_t)ms * 1000;
}

static inline TickType_t bl_net_ticks_left(int64_t deadline) {
    int64_t us = deadline - esp_timer_get_time();
    if (us <= 0) {
        return 0;
    }
    uint64_t ticks = ((uint64_t)us * configTICK_RATE_HZ + 999999) / 1000000;
    return ticks < portMAX_DELAY ? (TickType_t)ticks : portMAX_DELAY - 1;
}

esp_err_t bl_net_connect(const char* host, uint16_t port, bool udp, int64_t deadline, int* out_fd);
esp_err_t bl_net_wait(int fd, bool writable, int64_t deadline);
int bl_net_close(int fd);

// Never expose lwIP's socket/errno macros to the TLS or libc consumers.
#define BL_NET_AGAIN (-2)
int bl_net_send(int fd, const void* data, size_t len);
int bl_net_recv(int fd, void* data, size_t len);
