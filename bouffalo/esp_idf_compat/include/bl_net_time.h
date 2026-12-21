#pragma once

#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Provision UTC from a trusted source, before starting TLS tasks. The SDK clock
// must pass a readback through mbedTLS. This does not change any trust anchors.
esp_err_t bl_net_time_set_utc(uint32_t unix_seconds);

// Call from an application task after obtaining IP and before the first TLS connection.
// Keep an existing UTC clock in [2024-01-01, INT32_MAX Unix seconds], otherwise
// bootstrap it with unauthenticated SNTP, bounded by timeout_ms (0 = check only).
// For trusted time, provision the system clock independently. This function
// never relaxes certificate verification.
esp_err_t bl_net_time_sync(uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
