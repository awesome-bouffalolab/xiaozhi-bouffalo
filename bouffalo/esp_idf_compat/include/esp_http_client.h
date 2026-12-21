#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Synchronous, one request per handle. No redirects, connection reuse or implicit trust store.
// URL <= 2048 bytes, 4096-byte header buffer, decoded response <= 16 MiB (streamed).
typedef struct esp_http_client* esp_http_client_handle_t;
typedef enum { HTTP_METHOD_GET, HTTP_METHOD_POST } esp_http_client_method_t;
typedef struct {
    const char* url;
    const char* cert_pem;  // Required for HTTPS; borrowed until cleanup.
    size_t cert_len;       // PEM includes the NUL, or zero to use strlen + 1.
    esp_http_client_method_t method;
    int timeout_ms;  // Overall deadline from open; zero selects 15 s.
} esp_http_client_config_t;

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t* config);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char* key,
                                     const char* value);
esp_err_t esp_http_client_open(esp_http_client_handle_t client, int write_len);
int esp_http_client_write(esp_http_client_handle_t client, const char* buffer, int len);
// Returns 0 for unknown/chunked lengths; a negative result indicates failure.
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client);
int esp_http_client_get_status_code(esp_http_client_handle_t client);
int64_t esp_http_client_get_content_length(esp_http_client_handle_t client);
bool esp_http_client_is_chunked_response(esp_http_client_handle_t client);
// The returned value belongs to the handle. Do not modify or free it.
esp_err_t esp_http_client_get_response_header(esp_http_client_handle_t client, const char* key,
                                              char** value);
// Positive: bytes read; zero: complete response; negative: timeout, truncation or other error.
int esp_http_client_read(esp_http_client_handle_t client, char* buffer, int len);
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t client);
int esp_http_client_get_errno(esp_http_client_handle_t client);
esp_err_t esp_http_client_close(esp_http_client_handle_t client);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client);

#ifdef __cplusplus
}
#endif
