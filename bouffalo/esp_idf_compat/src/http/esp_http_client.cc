#include "esp_http_client.h"

#include <strings.h>
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <new>
#include <string_view>
#include "esp_timer.h"
#include "esp_tls.h"
#include "http_parser.h"

namespace {
using View = std::string_view;
constexpr int kMaxBody = 16 * 1024 * 1024;

bool same(View a, View b) {
    return a.size() == b.size() && !strncasecmp(a.data(), b.data(), a.size());
}

bool token(View name) {
    return !name.empty() &&
           name.find_first_not_of(
               "!#$%&'*+-.^_`|~0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") ==
               View::npos;
}

bool number(View text, int& value, int base = 10) {
    if (text.empty() || text.front() == '-')
        return false;
    auto end = text.data() + text.size();
    auto [ptr, ec] = std::from_chars(text.data(), end, value, base);
    return ec == std::errc{} && ptr == end;
}

bool field(View line, View& key, View& value) {
    auto colon = line.find(':');
    if (colon == View::npos || !token(key = line.substr(0, colon)))
        return false;
    value = line.substr(colon + 1);
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
        value.remove_prefix(1);
    return true;
}
}  // namespace

struct esp_http_client {
    // Reuse the request buffer for response headers. Never buffer a response body here.
    char headers[4096], rx[1024], host[254];
    int used = 0, pos = 0, end = 0, port = 0, error = 0;
    int status = -1, length = -1, left = 0, total = 0;
    bool post = false, chunked = false, complete = false, closed = false;
    int64_t deadline = 0;
    esp_tls_cfg_t cfg{};
    esp_tls_t* tls = nullptr;

    int fail(int err = EPROTO) {
        if (!error)
            error = err;
        return -1;
    }

    int send(const char* data, int len) {
        for (int sent = 0; sent < len;) {
            if (esp_timer_get_time() >= deadline)
                return fail(ETIMEDOUT);
            errno = 0;
            int n = esp_tls_conn_write(tls, data + sent, len - sent);
            if (n <= 0)
                return fail(errno == ETIMEDOUT ? ETIMEDOUT : EIO);
            sent += n;
        }
        return esp_timer_get_time() >= deadline ? fail(ETIMEDOUT) : len;
    }

    int refill() {
        pos = 0;
        do {
            if (esp_timer_get_time() >= deadline)
                return fail(ETIMEDOUT);
            end = esp_tls_conn_read(tls, rx, sizeof(rx));
        } while (end == ESP_TLS_ERR_SSL_WANT_READ);
        if (esp_timer_get_time() >= deadline)
            return fail(ETIMEDOUT);
        return end < 0 ? fail(EIO) : end;
    }

    // Strict CRLF, including across record boundaries. Reject folded headers and controls.
    bool line(char* buf, size_t size, View& out) {
        size_t n = 0;
        while (n < size) {
            if (pos == end && refill() <= 0)
                return false;
            unsigned char c = rx[pos++];
            if (c == '\r') {
                if ((pos == end && refill() <= 0) || rx[pos++] != '\n')
                    return false;
                while (n && (buf[n - 1] == ' ' || buf[n - 1] == '\t'))
                    --n;
                buf[n] = 0;
                out = {buf, n};
                return true;
            }
            if ((c < 32 && c != '\t') || c == 127 || (!n && (c == ' ' || c == '\t')))
                return false;
            buf[n++] = c;
        }
        return false;
    }

    bool next_chunk() {
        char buf[512];
        View s, key, value;
        if (total && (!line(buf, sizeof(buf), s) || !s.empty()))
            return false;  // Missing CRLF after the preceding chunk.
        if (!line(buf, sizeof(buf), s) || !number(s.substr(0, s.find(';')), left, 16) ||
            left > kMaxBody - total)
            return false;
        if (left)
            return true;
        // A zero chunk is not EOF until the trailer block terminates.
        size_t budget = sizeof(headers);
        while (line(buf, std::min(sizeof(buf), budget), s)) {
            if (s.empty()) {
                complete = true;
                return true;
            }
            if (!field(s, key, value) || same(key, "Content-Length") ||
                same(key, "Transfer-Encoding"))
                return false;
            budget -= s.size() + 1;
        }
        return false;
    }
};

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t* config) {
    if (!config || !config->url || config->timeout_ms < 0 ||
        (config->method != HTTP_METHOD_GET && config->method != HTTP_METHOD_POST))
        return nullptr;
    View url(config->url);
    bool plain = same(url.substr(0, 7), "http://");
    if (url.size() > 2048 || (!plain && (!same(url.substr(0, 8), "https://") || !config->cert_pem ||
                                         !*config->cert_pem)))
        return nullptr;
    for (size_t i = 0; i < url.size(); ++i) {
        unsigned char c = url[i];
        int escaped;
        if (c <= 32 || c >= 127 || c == '\\' || c == '#' ||
            (c == '%' && (i + 2 >= url.size() || !number(url.substr(i + 1, 2), escaped, 16))))
            return nullptr;
    }
    http_parser_url parsed{};
    if (http_parser_parse_url(url.data(), url.size(), 0, &parsed) ||
        !parsed.field_data[UF_HOST].len || parsed.field_data[UF_HOST].len > 253 ||
        ((parsed.field_set & (1 << UF_PORT)) && !parsed.port))
        return nullptr;
    auto authority = url.substr(plain ? 7 : 8);
    authority = authority.substr(0, authority.find_first_of("/?"));
    if (authority.find('@') != View::npos)
        return nullptr;
    const char* target = authority.data() + authority.size();
    auto* h = new (std::nothrow) esp_http_client;
    if (!h)
        return nullptr;
    auto host = parsed.field_data[UF_HOST];
    std::memcpy(h->host, url.data() + host.off, host.len);
    h->host[host.len] = 0;
    h->port = parsed.port ? parsed.port : (plain ? 80 : 443);
    h->cfg.timeout_ms = config->timeout_ms ? config->timeout_ms : 15000;
    h->cfg.is_plain_tcp = plain;
    if (!plain) {
        h->cfg.cacert_buf = reinterpret_cast<const unsigned char*>(config->cert_pem);
        h->cfg.cacert_bytes =
            config->cert_len ? config->cert_len : std::strlen(config->cert_pem) + 1;
    }
    h->post = config->method == HTTP_METHOD_POST;
    // URL is bounded to half the header buffer. Preserve explicit ports and query-only targets.
    h->used = std::snprintf(
        h->headers, sizeof(h->headers),
        "%s %s%s HTTP/1.1\r\nHost: %.*s\r\nConnection: close\r\nAccept-Encoding: identity\r\n",
        h->post ? "POST" : "GET", *target == '/' ? "" : "/", target,
        static_cast<int>(authority.size()), authority.data());
    if (h->used <= 0 || h->used >= static_cast<int>(sizeof(h->headers))) {
        delete h;
        return nullptr;
    }
    return h;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t h, const char* key,
                                     const char* value) {
    if (!h || !key || !value || !token(key))
        return ESP_ERR_INVALID_ARG;
    if (h->closed || h->tls)
        return ESP_ERR_INVALID_STATE;
    for (View reserved : {"Host", "Content-Length", "Transfer-Encoding", "Connection", "Upgrade",
                          "Accept-Encoding", "TE", "Trailer", "Expect", "Proxy-Connection"})
        if (same(key, reserved))
            return ESP_ERR_INVALID_ARG;
    for (unsigned char c : View(value))
        if ((c < 32 && c != '\t') || c == 127)
            return ESP_ERR_INVALID_ARG;
    // A repeated set replaces the field case-insensitively, not a second wire header.
    View block(h->headers, h->used);
    size_t prior = 0;
    while (!block.empty()) {
        auto line = block.substr(0, block.find("\r\n"));
        if (same(line.substr(0, line.find(':')), key)) {
            prior = line.size() + 2;
            break;
        }
        block.remove_prefix(line.size() + 2);
    }
    auto room = sizeof(h->headers) - h->used + prior;
    if (std::strlen(key) + std::strlen(value) + 4 >= room)
        return ESP_ERR_INVALID_SIZE;
    if (prior) {
        std::memmove(h->headers + h->used - block.size(), block.data() + prior,
                     block.size() - prior);
        h->used -= prior;
    }
    int n = std::snprintf(h->headers + h->used, room, "%s: %s\r\n", key, value);
    if (n <= 0 || static_cast<size_t>(n) >= room)
        return ESP_ERR_INVALID_SIZE;
    h->used += n;
    return ESP_OK;
}

esp_err_t esp_http_client_open(esp_http_client_handle_t h, int write_len) {
    if (!h || write_len < 0 || (!h->post && write_len))
        return ESP_ERR_INVALID_ARG;
    if (h->closed || h->tls)
        return ESP_ERR_INVALID_STATE;
    auto room = sizeof(h->headers) - h->used;
    int n = h->post
                ? std::snprintf(h->headers + h->used, room, "Content-Length: %d\r\n\r\n", write_len)
                : std::snprintf(h->headers + h->used, room, "\r\n");
    if (n <= 0 || static_cast<size_t>(n) >= room)
        return ESP_ERR_INVALID_SIZE;
    h->tls = esp_tls_init();
    if (!h->tls)
        return ESP_ERR_NO_MEM;
    h->deadline = esp_timer_get_time() + int64_t(h->cfg.timeout_ms) * 1000;
    h->left = write_len;
    errno = 0;
    if (esp_tls_conn_new_sync(h->host, std::strlen(h->host), h->port, &h->cfg, h->tls) != 1)
        h->fail(errno == ETIMEDOUT ? ETIMEDOUT : EIO);
    else
        h->send(h->headers, h->used + n);
    if (h->error)
        return h->error == ETIMEDOUT ? ESP_ERR_TIMEOUT : ESP_FAIL;
    return ESP_OK;
}

int esp_http_client_write(esp_http_client_handle_t h, const char* buffer, int len) {
    if (!h || !h->tls || h->error || h->status >= 0 || !buffer || len < 0 || len > h->left)
        return -1;
    h->left -= len;
    return h->send(buffer, len);
}

int64_t esp_http_client_fetch_headers(esp_http_client_handle_t h) {
    if (!h || !h->tls || h->error || h->status >= 0 || h->left)
        return -1;
    View s, key, value;
    int status;
    if (!h->line(h->headers, sizeof(h->headers), s) || s.size() < 12 ||
        (s.substr(0, 9) != "HTTP/1.1 " && s.substr(0, 9) != "HTTP/1.0 ") ||
        !number(s.substr(9, 3), status) || status < 200 || status > 599 ||
        (s.size() > 12 && s[12] != ' '))
        return h->fail();
    h->used = 0;
    for (;;) {
        if (!h->line(h->headers + h->used, sizeof(h->headers) - h->used, s))
            return h->fail();
        if (s.empty())
            break;
        if (!field(s, key, value))
            return h->fail();
        if (same(key, "Content-Length")) {
            if (h->length >= 0 || h->chunked || !number(value, h->length) || h->length > kMaxBody)
                return h->fail();
        } else if (same(key, "Transfer-Encoding")) {
            if (h->length >= 0 || h->chunked || !same(value, "chunked"))
                return h->fail();
            h->chunked = true;
        }
        h->used += s.size() + 1;
    }
    h->status = status;
    if (status == 204 || status == 304)
        h->length = 0;
    h->complete = h->length == 0;
    h->left = std::max(0, h->length);
    return h->left;
}

int esp_http_client_read(esp_http_client_handle_t h, char* buffer, int len) {
    if (!h || !h->tls || h->error || h->status < 0 || !buffer || len <= 0)
        return -1;
    if (h->complete)
        return 0;
    if (esp_timer_get_time() >= h->deadline)
        return h->fail(ETIMEDOUT);
    if (h->chunked && !h->left) {
        if (!h->next_chunk())
            return h->fail();
        if (h->complete)
            return 0;
    }
    bool framed = h->chunked || h->length >= 0;
    if (h->pos == h->end && h->refill() <= 0) {
        if (framed || h->error)
            return h->fail();
        h->complete = true;
        return 0;
    }
    int n = std::min(len, h->end - h->pos);
    if (framed)
        n = std::min(n, h->left);
    if (n > kMaxBody - h->total)
        return h->fail();
    std::memcpy(buffer, h->rx + h->pos, n);
    h->pos += n;
    h->total += n;
    if (framed)
        h->left -= n;
    h->complete = h->length >= 0 && !h->left;
    return n;
}

int esp_http_client_get_status_code(esp_http_client_handle_t h) { return h ? h->status : -1; }
int64_t esp_http_client_get_content_length(esp_http_client_handle_t h) {
    return h ? h->length : -1;
}
bool esp_http_client_is_chunked_response(esp_http_client_handle_t h) { return h && h->chunked; }
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t h) {
    return h && h->complete;
}
int esp_http_client_get_errno(esp_http_client_handle_t h) { return h ? h->error : EINVAL; }

esp_err_t esp_http_client_get_response_header(esp_http_client_handle_t h, const char* key,
                                              char** value) {
    if (!h || !key || !value)
        return ESP_ERR_INVALID_ARG;
    *value = nullptr;
    if (h->status < 0)
        return ESP_ERR_INVALID_STATE;
    for (char* p = h->headers; p < h->headers + h->used; p += std::strlen(p) + 1) {
        View name, text;
        if (field(p, name, text) && same(name, key)) {
            *value = const_cast<char*>(text.data());
            return ESP_OK;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

esp_err_t esp_http_client_close(esp_http_client_handle_t h) {
    if (!h)
        return ESP_ERR_INVALID_ARG;
    if (h->tls)
        esp_tls_conn_destroy(h->tls);
    h->tls = nullptr;
    h->closed = true;
    return ESP_OK;
}

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t h) {
    auto result = esp_http_client_close(h);
    delete h;
    return result;
}
