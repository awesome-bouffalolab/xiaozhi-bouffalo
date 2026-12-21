#include "esp_tls.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "bl_net_time.h"
#include "esp_log.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "net_io.h"
#include "net_random.h"

#if !defined(MBEDTLS_HAVE_TIME_DATE) || !defined(MBEDTLS_SSL_SERVER_NAME_INDICATION) || \
    !defined(MBEDTLS_X509_CRT_PARSE_C) || !defined(MBEDTLS_SSL_PROTO_TLS1_2)
#error "TLS requires mbedTLS TLS 1.2 with X.509, SNI and certificate date checks"
#endif
#if !defined(MBEDTLS_GCM_C) || (!defined(MBEDTLS_KEY_EXCHANGE_ECDHE_RSA_ENABLED) && \
                                !defined(MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED))
#error "TLS requires an ECDHE-RSA or ECDHE-ECDSA AES-GCM cipher suite"
#endif

#define TLS_HOST_MAX 253
#define TLS_DEFAULT_TIMEOUT_MS 10000
#define TLS_READ_POLL_MS 50

typedef struct {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    mbedtls_x509_crt ca;
    mbedtls_ctr_drbg_context rng;
} ssl_state_t;

struct esp_tls {
    int fd;
    uint32_t timeout_ms;
    SemaphoreHandle_t io_lock;
    ssl_state_t* state;  // NULL only for plain TCP or before setup.
    int64_t io_deadline;
    bool eof;
    bool failed;
};

esp_tls_t* esp_tls_init(void) {
    esp_tls_t* tls = calloc(1, sizeof(*tls));
    if (!tls) {
        return NULL;
    }
    tls->fd = -1;
    tls->io_lock = xSemaphoreCreateMutex();
    if (!tls->io_lock) {
        free(tls);
        return NULL;
    }
    return tls;
}

static int release_connection(esp_tls_t* tls) {
    ssl_state_t* state = tls->state;
    if (state) {
        mbedtls_ssl_free(&state->ssl);
        mbedtls_ssl_config_free(&state->config);
        mbedtls_x509_crt_free(&state->ca);
        mbedtls_ctr_drbg_free(&state->rng);
        free(state);
        tls->state = NULL;
    }
    int result = tls->fd < 0 ? 0 : bl_net_close(tls->fd);
    tls->fd = -1;
    return result;
}

static int entropy(void* ctx, unsigned char* data, size_t len) {
    (void)ctx;
    return bl_net_random(data, len) == 0 ? 0 : MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
}

// Both BIO callbacks are nonblocking, including when only part of a TLS record
// has arrived. Bound repeated calls within a single mbedTLS operation as well.
static int bio_recv(void* ctx, unsigned char* data, size_t len) {
    esp_tls_t* tls = ctx;
    if (esp_timer_get_time() >= tls->io_deadline) {
        return MBEDTLS_ERR_SSL_WANT_READ;
    }
    int n = bl_net_recv(tls->fd, data, len);
    if (n == BL_NET_AGAIN) {
        return MBEDTLS_ERR_SSL_WANT_READ;
    }
    return n >= 0 ? n : MBEDTLS_ERR_NET_RECV_FAILED;
}

static int bio_send(void* ctx, const unsigned char* data, size_t len) {
    esp_tls_t* tls = ctx;
    if (esp_timer_get_time() >= tls->io_deadline) {
        return MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    int n = bl_net_send(tls->fd, data, len);
    if (n == BL_NET_AGAIN) {
        return MBEDTLS_ERR_SSL_WANT_WRITE;
    }
    return n > 0 ? n : MBEDTLS_ERR_NET_SEND_FAILED;
}

static esp_err_t setup_ssl(esp_tls_t* tls, const char* host, const esp_tls_cfg_t* cfg) {
    if (!cfg->cacert_buf || !cfg->cacert_bytes || bl_net_time_sync(0) != ESP_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    ssl_state_t* state = calloc(1, sizeof(*state));
    if (!state) {
        return ESP_ERR_NO_MEM;
    }
    tls->state = state;
    mbedtls_ssl_init(&state->ssl);
    mbedtls_ssl_config_init(&state->config);
    mbedtls_x509_crt_init(&state->ca);
    mbedtls_ctr_drbg_init(&state->rng);
    // Reject partial CA bundle parses as well as complete failures.
    if (mbedtls_x509_crt_parse(&state->ca, cfg->cacert_buf, cfg->cacert_bytes) != 0 ||
        mbedtls_ctr_drbg_seed(&state->rng, entropy, NULL, NULL, 0) != 0 ||
        mbedtls_ssl_config_defaults(&state->config, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        return ESP_FAIL;
    }
    // Use only authenticated ephemeral exchanges, even if the SDK also builds PSK suites.
    static const int suites[] = {MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
                                 MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
                                 MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
                                 MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384, 0};
    mbedtls_ssl_conf_ciphersuites(&state->config, suites);
    mbedtls_ssl_conf_authmode(&state->config, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&state->config, &state->ca, NULL);
    mbedtls_ssl_conf_rng(&state->config, mbedtls_ctr_drbg_random, &state->rng);
    if (mbedtls_ssl_setup(&state->ssl, &state->config) != 0 ||
        mbedtls_ssl_set_hostname(&state->ssl, host) != 0) {
        return ESP_FAIL;
    }
    mbedtls_ssl_set_bio(&state->ssl, tls, bio_send, bio_recv, NULL);
    return ESP_OK;
}

static bool retryable(int result) {
    return result == MBEDTLS_ERR_SSL_WANT_READ || result == MBEDTLS_ERR_SSL_WANT_WRITE;
}

static esp_err_t handshake(esp_tls_t* tls) {
    mbedtls_ssl_context* ssl = &tls->state->ssl;
    for (;;) {
        int rc = mbedtls_ssl_handshake(ssl);
        if (rc == 0) {
            return mbedtls_ssl_get_verify_result(ssl) == 0 && bl_net_time_sync(0) == ESP_OK
                       ? ESP_OK
                       : ESP_FAIL;
        }
        if (!retryable(rc)) {
            ESP_LOGW("net", "TLS handshake rc=%d verify=0x%lx", rc,
                     (unsigned long)mbedtls_ssl_get_verify_result(ssl));
            return ESP_FAIL;
        }
        esp_err_t err = bl_net_wait(tls->fd, rc == MBEDTLS_ERR_SSL_WANT_WRITE, tls->io_deadline);
        if (err != ESP_OK) {
            ESP_LOGW("net", "TLS handshake wait: %s", esp_err_to_name(err));
            return err;
        }
    }
}

// Accept an ASCII DNS name or IPv4 literal, not a URL, wildcard, or NUL-truncated slice.
static bool valid_host(const char* host, int len) {
    if (!host || len < 1 || len > TLS_HOST_MAX) {
        return false;
    }
    int label = 0;
    for (int i = 0; i < len; ++i) {
        char ch = host[i];
        if (ch == '.') {
            if (!label || host[i - 1] == '-') {
                return false;
            }
            label = 0;
        } else if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                   (ch >= '0' && ch <= '9') || (ch == '-' && label)) {
            if (++label > 63) {
                return false;
            }
        } else {
            return false;
        }
    }
    return label && host[len - 1] != '-';
}

int esp_tls_conn_new_sync(const char* hostname, int hostlen, int port, const esp_tls_cfg_t* cfg,
                          esp_tls_t* tls) {
    if (!tls || !cfg || tls->fd >= 0 || port < 1 || port > UINT16_MAX ||
        !valid_host(hostname, hostlen)) {
        errno = EINVAL;
        return -1;
    }
    // The API accepts a slice; DNS, SNI and certificate checks must see exactly the same name.
    char host[TLS_HOST_MAX + 1];
    memcpy(host, hostname, hostlen);
    host[hostlen] = '\0';
    tls->timeout_ms = cfg->timeout_ms > 0 ? cfg->timeout_ms : TLS_DEFAULT_TIMEOUT_MS;
    tls->io_deadline = bl_net_deadline(tls->timeout_ms);
    esp_err_t err = cfg->is_plain_tcp ? ESP_OK : setup_ssl(tls, host, cfg);
    if (err != ESP_OK)
        ESP_LOGW("net", "TLS setup: %s", esp_err_to_name(err));
    if (err == ESP_OK) {
        err = bl_net_connect(host, (uint16_t)port, false, tls->io_deadline, &tls->fd);
    }
    if (err == ESP_OK && tls->state) {
        err = handshake(tls);
    }
    if (err == ESP_OK && esp_timer_get_time() < tls->io_deadline) {
        return 1;
    }
    release_connection(tls);
    errno = (err == ESP_ERR_TIMEOUT || err == ESP_OK) ? ETIMEDOUT : EIO;
    return -1;
}

static int read_locked(esp_tls_t* tls, void* data, size_t len) {
    if (tls->failed || tls->eof) {
        return tls->failed ? -1 : 0;
    }
    int n = tls->state ? mbedtls_ssl_read(&tls->state->ssl, data, len) : bio_recv(tls, data, len);
    if (n > 0 || retryable(n)) {
        return n;
    }
    if (n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || (!tls->state && n == 0)) {
        tls->eof = true;
        return 0;
    }
    // TCP EOF without TLS close_notify may be a truncated message.
    tls->failed = true;
    return -1;
}

ssize_t esp_tls_conn_read(esp_tls_t* tls, void* data, size_t len) {
    if (!tls || tls->fd < 0 || !data || !len || len > INT_MAX) {
        return -1;
    }
    uint32_t ms = tls->timeout_ms < TLS_READ_POLL_MS ? tls->timeout_ms : TLS_READ_POLL_MS;
    int64_t deadline = bl_net_deadline(ms);
    for (;;) {
        if (xSemaphoreTake(tls->io_lock, bl_net_ticks_left(deadline)) != pdTRUE) {
            return ESP_TLS_ERR_SSL_WANT_READ;
        }
        // Consume any decrypted bytes before waiting. A sleeping reader must not
        // hold the SSL lock and delay a writer until the next incoming packet.
        tls->io_deadline = deadline;
        int n = read_locked(tls, data, len);
        xSemaphoreGive(tls->io_lock);
        if (!retryable(n)) {
            return n;
        }
        esp_err_t err = bl_net_wait(tls->fd, n == MBEDTLS_ERR_SSL_WANT_WRITE, deadline);
        if (err != ESP_OK) {
            return err == ESP_ERR_TIMEOUT ? ESP_TLS_ERR_SSL_WANT_READ : -1;
        }
    }
}

ssize_t esp_tls_conn_write(esp_tls_t* tls, const void* data, size_t len) {
    if (!tls || tls->fd < 0 || !data || !len || len > INT_MAX) {
        errno = EINVAL;
        return -1;
    }
    int64_t deadline = bl_net_deadline(tls->timeout_ms);
    if (xSemaphoreTake(tls->io_lock, bl_net_ticks_left(deadline)) != pdTRUE) {
        errno = ETIMEDOUT;
        return -1;
    }
    // A suspended ssl_write MUST be resumed with the very same buffer and
    // length. Keep the lock across retries and retire the context on timeout.
    tls->io_deadline = deadline;
    esp_err_t err = ESP_OK;
    int n = -1;
    if (!tls->failed && !tls->eof) {
        do {
            n = tls->state ? mbedtls_ssl_write(&tls->state->ssl, data, len)
                           : bio_send(tls, data, len);
            if (!retryable(n)) {
                break;
            }
            err = bl_net_wait(tls->fd, n == MBEDTLS_ERR_SSL_WANT_WRITE, deadline);
        } while (err == ESP_OK);
        tls->failed = n <= 0;
    }
    xSemaphoreGive(tls->io_lock);
    if (n <= 0) {
        errno = err == ESP_ERR_TIMEOUT ? ETIMEDOUT : EIO;
        return -1;
    }
    return n;
}

esp_err_t esp_tls_get_conn_sockfd(esp_tls_t* tls, int* sockfd) {
    if (!tls || !sockfd) {
        return ESP_ERR_INVALID_ARG;
    }
    *sockfd = tls->fd;
    return tls->fd < 0 ? ESP_ERR_INVALID_STATE : ESP_OK;
}

int esp_tls_conn_destroy(esp_tls_t* tls) {
    if (!tls) {
        return -1;
    }
    if (tls->state && !tls->failed) {
        tls->io_deadline = bl_net_deadline(TLS_READ_POLL_MS);
        (void)mbedtls_ssl_close_notify(&tls->state->ssl);  // Nonblocking, best effort.
    }
    int result = release_connection(tls);
    vSemaphoreDelete(tls->io_lock);
    free(tls);
    return result;
}
