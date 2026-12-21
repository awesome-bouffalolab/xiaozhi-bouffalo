#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ESP_TLS_ERR_SSL_WANT_READ (-0x6900)

typedef struct esp_tls esp_tls_t;
typedef struct {
    const unsigned char* cacert_buf;  // Trusted PEM chain (including final NUL), or one DER CA.
    unsigned int cacert_bytes;
    int timeout_ms;     // Connect and per-write budget; nonpositive selects 10 s.
    bool is_plain_tcp;  // Explicit opt-in only. A TLS failure never falls back to TCP.
} esp_tls_cfg_t;

esp_tls_t* esp_tls_init(void);

// IPv4 client. hostlen excludes any NUL. Set the UTC clock before using TLS.
// Returns 1 on success, -1 on failure. Destroy the handle in either case.
int esp_tls_conn_new_sync(const char* hostname, int hostlen, int port, const esp_tls_cfg_t* cfg,
                          esp_tls_t* tls);

// One reader may coexist with one serialized writer. An idle read waits at most
// min(timeout_ms, 50 ms) and returns ESP_TLS_ERR_SSL_WANT_READ; retry up to the
// caller's deadline. 0 = clean EOF; a truncated TLS stream is an error (-1).
ssize_t esp_tls_conn_read(esp_tls_t* tls, void* data, size_t len);
// Partial writes are possible. A write error, including timeout, is terminal.
ssize_t esp_tls_conn_write(esp_tls_t* tls, const void* data, size_t len);

// Borrowed nonblocking socket. Never close it or change its blocking mode.
esp_err_t esp_tls_get_conn_sockfd(esp_tls_t* tls, int* sockfd);
// The owner must stop and join all readers/writers before freeing the handle.
int esp_tls_conn_destroy(esp_tls_t* tls);

#ifdef __cplusplus
}
#endif
