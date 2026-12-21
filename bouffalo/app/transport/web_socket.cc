#include "web_socket.h"

#include <esp_random.h>
#include <esp_tls.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <mbedtls/base64.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha1.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string_view>
#include <utility>

#include "bl_trust.h"

namespace {
using View = std::string_view;
constexpr size_t kMaxUri = 1024;
constexpr size_t kMaxHeaders = 2048;
constexpr size_t kMaxUpgrade = 4096;
constexpr size_t kMaxIncoming = 32 * 1024;
constexpr size_t kMaxOutgoing = 65535;
constexpr size_t kMaxFragments = 256;
constexpr int kConnectMs = 10000;
constexpr int kSendMs = 5000;
constexpr int kMessageMs = 15000;
constexpr int kIdleMs = 120000;
constexpr uint8_t kContinuation = 0, kText = 1, kBinary = 2, kClose = 8, kPing = 9, kPong = 10;

struct Deadline {
    explicit Deadline(uint32_t ms) : start(xTaskGetTickCount()), duration(pdMS_TO_TICKS(ms)) {}
    bool Expired() const { return xTaskGetTickCount() - start >= duration; }
    TickType_t start;
    TickType_t duration;
};

char Lower(char c) { return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c; }

bool Equals(View a, View b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
                                              [](char x, char y) { return Lower(x) == Lower(y); });
}

bool AlphaNum(char c) { return (c >= '0' && c <= '9') || (Lower(c) >= 'a' && Lower(c) <= 'z'); }

bool FieldName(View name) {
    return !name.empty() && std::all_of(name.begin(), name.end(), [](char c) {
        return AlphaNum(c) || View("!#$%&'*+-.^_`|~").find(c) != View::npos;
    });
}

bool FieldValue(View value) {
    return std::all_of(value.begin(), value.end(),
                       [](unsigned char c) { return c == '\t' || (c >= 0x20 && c != 0x7f); });
}

View Trim(View value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
        value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
        value.remove_suffix(1);
    return value;
}

bool ContainsToken(View list, View token) {
    while (!list.empty()) {
        auto end = list.find(',');
        if (Equals(Trim(list.substr(0, end)), token))
            return true;
        if (end == View::npos)
            break;
        list.remove_prefix(end + 1);
    }
    return false;
}

// Only DNS/IPv4 authorities are supported by the target. The authority used for
// Host and the name passed to certificate verification must describe the same peer.
struct Endpoint {
    char host[254]{};
    int port = 443;
    View authority;
    View target;

    bool Parse(View uri) {
        if (uri.size() > kMaxUri || !Equals(uri.substr(0, 6), "wss://"))
            return false;
        uri.remove_prefix(6);
        for (unsigned char c : uri) {
            if (c <= ' ' || c >= 0x7f || c == '#' || c == '\\')
                return false;
        }
        authority = uri.substr(0, uri.find_first_of("/?"));
        target = uri.substr(authority.size());
        auto colon = authority.find(':');
        auto name = authority.substr(0, colon);
        if (name.empty() || name.size() >= sizeof(host))
            return false;
        std::memcpy(host, name.data(), name.size());
        for (;;) {
            auto dot = name.find('.');
            auto label = name.substr(0, dot);
            if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-')
                return false;
            for (char c : label) {
                if (!AlphaNum(c) && c != '-')
                    return false;
            }
            if (dot == View::npos)
                break;
            name.remove_prefix(dot + 1);
        }
        if (colon != View::npos) {
            auto digits = authority.substr(colon + 1);
            if (digits.empty() || digits.size() > 5)
                return false;
            port = 0;
            for (char c : digits) {
                if (c < '0' || c > '9')
                    return false;
                port = port * 10 + c - '0';
            }
        }
        return port > 0 && port <= 65535;
    }
};

struct Headers {
    char bytes[kMaxHeaders];
    size_t used = 0;
    ~Headers() { mbedtls_platform_zeroize(bytes, sizeof(bytes)); }

    bool Set(View name, View value) {
        if (name.size() > kMaxHeaders || value.size() > kMaxHeaders || !FieldName(name) ||
            !FieldValue(value) || Equals(name, "Host") || Equals(name, "Upgrade") ||
            Equals(name, "Connection") || Equals(name, "Transfer-Encoding") ||
            Equals(name, "Content-Length") || Equals(name.substr(0, 14), "Sec-WebSocket-"))
            return false;

        // Replace case-insensitively. No duplicate authorization or framing headers.
        View previous(bytes, used);
        while (!previous.empty()) {
            auto lineSize = previous.find("\r\n") + 2;
            if (Equals(previous.substr(0, previous.find(':')), name)) {
                std::memmove(bytes + used - previous.size(), previous.data() + lineSize,
                             previous.size() - lineSize);
                used -= lineSize;
                break;
            }
            previous.remove_prefix(lineSize);
        }
        if (name.size() + value.size() + 4 > sizeof(bytes) - used)
            return false;
        for (View part : {name, View(": "), value, View("\r\n")}) {
            std::memcpy(bytes + used, part.data(), part.size());
            used += part.size();
        }
        return true;
    }
};

// RFC 6455 section 4.2.2 specifies SHA-1 over the *encoded* challenge plus GUID.
bool Challenge(unsigned char (&key)[25], unsigned char (&accept)[29]) {
    unsigned char nonce[16];
    esp_fill_random(nonce, sizeof(nonce));
    size_t n = 0;
    if (mbedtls_base64_encode(key, sizeof(key), &n, nonce, sizeof(nonce)) || n != 24)
        return false;
    constexpr View guid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    unsigned char input[24 + guid.size()], digest[20];
    std::memcpy(input, key, n);
    std::memcpy(input + n, guid.data(), guid.size());
    return mbedtls_sha1(input, sizeof(input), digest) == 0 &&
           mbedtls_base64_encode(accept, sizeof(accept), &n, digest, sizeof(digest)) == 0 &&
           n == 28;
}

NetworkError ValidateUpgrade(View response, View expected) {
    auto end = response.find("\r\n");
    auto status = response.substr(0, end);
    if (end == View::npos || !status.starts_with("HTTP/1.1 ") || status.size() < 12 ||
        (status.size() > 12 && status[12] != ' ') || !FieldValue(status))
        return NetworkError::ProtocolError();
    auto code = status.substr(9, 3);
    if (code == "401" || code == "403")
        return NetworkError::AuthRejected(code == "401" ? 401 : 403);
    if (code != "101")
        return NetworkError::ProtocolError();  // No redirects, including scheme changes.

    bool upgrade = false, connection = false, accept = false;
    response.remove_prefix(end + 2);
    while ((end = response.find("\r\n")) != View::npos) {
        auto line = response.substr(0, end);
        response.remove_prefix(end + 2);
        if (line.empty()) {
            if (upgrade && connection && accept && response.empty())
                return {};
            break;
        }
        auto colon = line.find(':');
        auto name = line.substr(0, colon);
        if (colon == View::npos || !FieldName(name))
            break;
        auto value = Trim(line.substr(colon + 1));
        if (!FieldValue(value))
            break;
        if (Equals(name, "Upgrade")) {
            if (upgrade || !Equals(value, "websocket"))
                break;
            upgrade = true;
        } else if (Equals(name, "Connection")) {
            connection |= ContainsToken(value, "upgrade");
        } else if (Equals(name, "Sec-WebSocket-Accept")) {
            if (accept || value != expected)
                break;
            accept = true;
        } else if (Equals(name, "Sec-WebSocket-Extensions") ||
                   Equals(name, "Sec-WebSocket-Protocol")) {
            break;  // Neither compression nor a subprotocol was offered.
        }
    }
    return NetworkError::ProtocolError();
}

// Keep just the range for the next byte, including at fragment boundaries.
struct Utf8 {
    uint8_t remaining = 0, low = 0x80, high = 0xbf;
    bool Valid(const uint8_t* bytes, size_t n, bool fin = true) {
        for (size_t i = 0; i < n; ++i) {
            auto c = bytes[i];
            if (remaining) {
                if (c < low || c > high)
                    return false;
                --remaining;
                low = 0x80;
                high = 0xbf;
            } else if (c >= 0x80) {
                if (c < 0xc2 || c > 0xf4)
                    return false;
                remaining = c < 0xe0 ? 1 : (c < 0xf0 ? 2 : 3);
                if (c == 0xe0)
                    low = 0xa0;
                if (c == 0xed)
                    high = 0x9f;
                if (c == 0xf0)
                    low = 0x90;
                if (c == 0xf4)
                    high = 0x8f;
            }
        }
        return !fin || remaining == 0;
    }
};

uint16_t Read16(const uint8_t* in) { return (uint16_t(in[0]) << 8) | in[1]; }

bool ValidCloseCode(uint16_t code) {
    return (code >= 1000 && code <= 1014 && code != 1004 && code != 1005 && code != 1006) ||
           (code >= 3000 && code <= 4999);
}
}  // namespace

// An active operation owns a second reference, transferred from Connect to the
// reader. Neither the reader nor callback epilogues ever dereference WebSocket.
// In particular, a callback is allowed to release the last public owner.
struct WebSocket::State {
    enum class Phase { Idle, Connecting, Open, Draining, Closing };
    std::atomic<unsigned> refs{1};
    std::atomic<Phase> phase{Phase::Idle};
    std::atomic<TaskHandle_t> callbackTask{nullptr};
    SemaphoreHandle_t writer = xSemaphoreCreateMutex();
    SemaphoreHandle_t drained = xSemaphoreCreateBinary();
    esp_tls_t* tls = nullptr;

    Headers headers;
    bool invalidHeader = false;
    size_t limit = 16 * 1024;
    std::function<void()> connected, disconnected;
    std::function<void(const char*, size_t, bool)> data;
    std::function<void(const char*, size_t)> ping, pong;
    std::function<void(const NetworkError&)> error;

    // All outbound fields (including the continuation opcode) use writer.
    bool writeFailed = false;
    uint8_t outgoingType = 0;
    size_t outgoingSize = 0;
    Utf8 outgoingUtf8;

    // The HTTP upgrade and the reader share this cursor. A first frame in the
    // same TLS record as the final HTTP header must not be dropped.
    uint8_t input[1024];
    size_t cursor = 0, available = 0;
    uint8_t control[125];
    size_t closeLength = 0;
    bool peerClosed = false;

    ~State() {
        if (writer)
            vSemaphoreDelete(writer);
        if (drained)
            vSemaphoreDelete(drained);
    }

    void Release() {
        if (refs.fetch_sub(1) == 1)
            delete this;
    }

    void Stop() {
        auto p = phase.load();
        while (p != Phase::Idle && p != Phase::Closing &&
               !phase.compare_exchange_weak(p, Phase::Closing)) {
        }
        if (p == Phase::Idle || callbackTask.load() == xTaskGetCurrentTaskHandle())
            return;
        // Do not abandon a user callback on timeout. TLS reads are interruptible
        // in 50 ms slices and writes have a finite deadline. The phase predicate
        // also handles concurrent waiters and a stale wakeup after reconnect.
        while (phase.load() != Phase::Idle)
            xSemaphoreTake(drained, pdMS_TO_TICKS(100));
    }

    void Finish() {
        callbackTask.store(nullptr);
        phase.store(Phase::Idle);
        xSemaphoreGive(drained);
        Release();
    }

    NetworkError Read(void* destination, size_t size, const Deadline& deadline, Phase required) {
        auto out = static_cast<uint8_t*>(destination);
        while (size) {
            if (phase.load() != required)
                return NetworkError::ServerDisconnected();
            if (deadline.Expired())
                return NetworkError::Timeout();
            if (cursor == available) {
                auto n = esp_tls_conn_read(tls, input, sizeof(input));
                if (n == ESP_TLS_ERR_SSL_WANT_READ)
                    continue;
                if (n == 0)
                    return NetworkError::ServerDisconnected();
                if (n < 0 || size_t(n) > sizeof(input))
                    return NetworkError::ReceiveFailed();
                cursor = 0;
                available = size_t(n);
                continue;
            }
            size_t take = std::min(available - cursor, size);
            std::memcpy(out, input + cursor, take);
            cursor += take;
            size -= take;
            out += take;
        }
        return {};
    }

    NetworkError Write(const void* bytes, size_t size, const Deadline& deadline) {
        auto in = static_cast<const uint8_t*>(bytes);
        while (size) {
            if (deadline.Expired())
                return NetworkError::Timeout();
            auto n = esp_tls_conn_write(tls, in, size);
            if (n <= 0 || size_t(n) > size)
                return NetworkError::TransmitFailed();
            in += n;
            size -= size_t(n);
        }
        return {};
    }

    NetworkError Upgrade(const char* uri) {
        Endpoint endpoint;
        if (!uri || invalidHeader || !endpoint.Parse(uri))
            return NetworkError::InvalidArgument();
        const char* ca = bl_ca_pem();
        if (!ca || !*ca)
            return NetworkError::NotInitialized();
        esp_tls_cfg_t cfg{};
        cfg.cacert_buf = reinterpret_cast<const unsigned char*>(ca);
        cfg.cacert_bytes = std::strlen(ca) + 1;
        cfg.timeout_ms = kConnectMs;
        cfg.is_plain_tcp = false;
        tls = esp_tls_init();
        if (!tls)
            return NetworkError::NotInitialized(ESP_ERR_NO_MEM);
        if (esp_tls_conn_new_sync(endpoint.host, std::strlen(endpoint.host), endpoint.port, &cfg,
                                  tls) != 1)
            return NetworkError::TlsFailed();
        if (phase.load() != Phase::Connecting)
            return NetworkError::ServerDisconnected();

        unsigned char key[25], accept[29];
        if (!Challenge(key, accept))
            return NetworkError::ProtocolError();
        auto http = std::unique_ptr<char[]>(new (std::nothrow) char[kMaxUpgrade]);
        if (!http)
            return NetworkError::NotInitialized(ESP_ERR_NO_MEM);
        size_t used = 0;
        const View parts[] = {"GET ",
                              endpoint.target.starts_with('/') ? "" : "/",
                              endpoint.target,
                              " HTTP/1.1\r\nHost: ",
                              endpoint.authority,
                              "\r\nUpgrade: websocket\r\nConnection: "
                              "Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: ",
                              View(reinterpret_cast<char*>(key), 24),
                              "\r\n",
                              View(headers.bytes, headers.used),
                              "\r\n"};
        for (auto part : parts) {
            if (part.size() > kMaxUpgrade - used)
                return NetworkError::InvalidArgument();
            std::memcpy(http.get() + used, part.data(), part.size());
            used += part.size();
        }
        Deadline deadline(kConnectMs);
        auto result = Write(http.get(), used, deadline);
        mbedtls_platform_zeroize(http.get(), used);
        if (!result.empty())
            return result;

        for (used = 0; used < kMaxUpgrade; ++used) {
            result = Read(http.get() + used, 1, deadline, Phase::Connecting);
            if (!result.empty())
                return result;
            if (used >= 3 && std::memcmp(http.get() + used - 3, "\r\n\r\n", 4) == 0)
                return ValidateUpgrade(View(http.get(), used + 1),
                                       View(reinterpret_cast<char*>(accept), 28));
        }
        return NetworkError::ProtocolError();
    }

    // Emit one masked frame using a fixed staging buffer. Keep the same mask
    // and absolute deadline across partial writes, without copying a whole frame.
    bool WriteFrame(uint8_t opcode, const uint8_t* bytes, size_t size, bool fin = true) {
        Deadline deadline(kSendMs);
        uint8_t block[512], mask[4];
        esp_fill_random(mask, sizeof(mask));
        block[0] = (fin ? 0x80 : 0) | opcode;
        size_t used = 2;
        if (size < 126) {
            block[1] = 0x80 | size;
        } else {
            block[1] = 0x80 | 126;
            block[used++] = size >> 8;
            block[used++] = size & 0xff;
        }
        std::memcpy(block + used, mask, sizeof(mask));
        used += sizeof(mask);
        size_t offset = 0;
        do {
            while (used < sizeof(block) && offset < size) {
                block[used++] = bytes[offset] ^ mask[offset % 4];
                ++offset;
            }
            if (!Write(block, used, deadline).empty())
                return false;
            used = 0;
        } while (offset < size);
        return true;
    }

    bool SendLocked(uint8_t opcode, const uint8_t* bytes, size_t size, bool fin) {
        if (phase.load() != Phase::Open)
            return false;
        if (opcode == kBinary || opcode == kText) {
            if (size > kMaxOutgoing - outgoingSize)
                return false;
            auto type = outgoingType ? outgoingType : opcode;
            auto utf8 = outgoingUtf8;
            if (type == kText && !utf8.Valid(bytes, size, fin))
                return false;
            opcode = outgoingType ? kContinuation : type;
            outgoingType = fin ? 0 : type;
            outgoingSize = fin ? 0 : outgoingSize + size;
            outgoingUtf8 = fin ? Utf8{} : utf8;
        } else if (size > sizeof(control)) {
            return false;
        }
        if (WriteFrame(opcode, bytes, size, fin))
            return true;
        // An incomplete frame is terminal. Do not append even a Close frame.
        writeFailed = true;
        Phase open = Phase::Open;
        phase.compare_exchange_strong(open, Phase::Draining);
        return false;
    }

    bool Send(uint8_t opcode, const void* bytes, size_t size, bool fin = true) {
        if ((!bytes && size) || phase.load() != Phase::Open ||
            xSemaphoreTake(writer, pdMS_TO_TICKS(kSendMs)) != pdTRUE)
            return false;
        bool sent = SendLocked(opcode, static_cast<const uint8_t*>(bytes), size, fin);
        xSemaphoreGive(writer);
        return sent;
    }

    NetworkError Receive();
    void Shutdown(NetworkError result, bool wasOpen);
    NetworkResult<> Connect(const char* uri);
};

NetworkError WebSocket::State::Receive() {
    std::unique_ptr<uint8_t, decltype(&std::free)> message(nullptr, std::free);
    size_t capacity = 0, used = 0, fragments = 0;
    bool binary = false;
    Deadline deadline(kIdleMs);
    while (phase.load() == Phase::Open) {
        uint8_t header[2];
        // Do not let a slow trickle of bytes, continuations, or interleaved
        // control frames restart the time budget for an unfinished message.
        if (!fragments)
            deadline = Deadline(kIdleMs);
        auto result = Read(header, 1, deadline, Phase::Open);
        if (!result.empty())
            return result;
        if (!fragments)
            deadline = Deadline(kMessageMs);
        result = Read(header + 1, 1, deadline, Phase::Open);
        if (!result.empty())
            return result;

        bool fin = header[0] & 0x80;
        uint8_t opcode = header[0] & 0x0f;
        size_t length = header[1] & 0x7f;
        if ((header[0] & 0x70) || (header[1] & 0x80))
            return NetworkError::ProtocolError(1002);  // No RSV extensions or masked server frames.
        if (opcode & 8) {
            if (!fin || length > sizeof(control) || opcode > kPong)
                return NetworkError::ProtocolError(1002);
            result = Read(control, length, deadline, Phase::Open);
            if (!result.empty() || phase.load() != Phase::Open)
                return result;
            auto payload = reinterpret_cast<const char*>(control);
            if (opcode == kClose) {
                if (length == 1 || (length >= 2 && !ValidCloseCode(Read16(control))))
                    return NetworkError::ProtocolError(1002);
                if (length > 2 && !Utf8{}.Valid(control + 2, length - 2))
                    return NetworkError::ProtocolError(1007);
                peerClosed = true;
                closeLength = length;
                return {};
            }
            if (opcode == kPing) {
                if (ping)
                    ping(payload, length);
                else if (!Send(kPong, payload, length))
                    return NetworkError::TransmitFailed();
            } else if (pong) {
                pong(payload, length);
            }
            continue;
        }

        if (opcode > kBinary || (opcode == kContinuation) != (fragments != 0))
            return NetworkError::ProtocolError(1002);
        if (opcode != kContinuation)
            binary = opcode == kBinary;
        if (length == 127) {
            // Any canonical 64-bit length is at least 65536, above the hard cap.
            // Never narrow a peer-controlled 64-bit size to size_t on RV32.
            return NetworkError::ProtocolError(1009);
        }
        if (length == 126) {
            result = Read(header, 2, deadline, Phase::Open);
            if (!result.empty())
                return result;
            length = Read16(header);
            if (length < 126)
                return NetworkError::ProtocolError(1002);
        }
        if (++fragments > kMaxFragments || length > limit - used)
            return NetworkError::ProtocolError(1009);
        if (!message || used + length > capacity) {
            capacity = std::min(limit, std::max({size_t(512), capacity * 2, used + length}));
            auto bytes = static_cast<uint8_t*>(std::realloc(message.get(), capacity));
            if (!bytes)
                return NetworkError::ReceiveFailed(ESP_ERR_NO_MEM);
            message.release();
            message.reset(bytes);
        }
        result = Read(message.get() + used, length, deadline, Phase::Open);
        if (!result.empty())
            return result;
        used += length;
        if (fin) {
            if (!binary && !Utf8{}.Valid(message.get(), used))
                return NetworkError::ProtocolError(1007);
            if (phase.load() == Phase::Open && data)
                data(reinterpret_cast<const char*>(message.get()), used, binary);
            used = fragments = 0;
        }
    }
    return {};
}

void WebSocket::State::Shutdown(NetworkError result, bool wasOpen) {
    Phase open = Phase::Open;
    phase.compare_exchange_strong(open, Phase::Draining);
    // This is the sole reader. Reject new writes, drain the writer, then release
    // TLS here only. No task closes the socket underneath another TLS operation.
    xSemaphoreTake(writer, portMAX_DELAY);
    if (writeFailed) {
        result = NetworkError::TransmitFailed();
    } else if (wasOpen) {
        if (peerClosed) {
            WriteFrame(kClose, control, closeLength);
        } else if (phase.load() == Phase::Closing || result.code == NetworkErrc::ProtocolError ||
                   result.code == NetworkErrc::Timeout) {
            uint16_t status = result.code == NetworkErrc::ProtocolError ? result.native : 1000;
            uint8_t code[] = {uint8_t(status >> 8), uint8_t(status)};
            WriteFrame(kClose, code, sizeof(code));
        }
    }
    if (tls) {
        esp_tls_conn_destroy(tls);
        tls = nullptr;
    }
    xSemaphoreGive(writer);
    if (!result.empty() && phase.load() != Phase::Closing && error)
        error(result);
    if (wasOpen && phase.load() != Phase::Closing && disconnected)
        disconnected();
    Finish();
}

NetworkResult<> WebSocket::State::Connect(const char* uri) {
    if (!writer || !drained)
        return std::unexpected(NetworkError::NotInitialized(ESP_ERR_NO_MEM));
    Phase idle = Phase::Idle;
    if (!phase.compare_exchange_strong(idle, Phase::Connecting))
        return std::unexpected(NetworkError::InvalidArgument(ESP_ERR_INVALID_STATE));
    refs.fetch_add(1);
    cursor = available = closeLength = outgoingSize = outgoingType = 0;
    peerClosed = writeFailed = false;
    outgoingUtf8 = {};
    auto result = Upgrade(uri);
    if (result.empty()) {
        Phase connecting = Phase::Connecting;
        if (phase.compare_exchange_strong(connecting, Phase::Open)) {
            auto receive = [](void* arg) {
                auto self = static_cast<State*>(arg);
                self->callbackTask.store(xTaskGetCurrentTaskHandle());
                if (self->phase.load() == Phase::Open && self->connected)
                    self->connected();
                self->Shutdown(self->Receive(), true);
                vTaskDelete(nullptr);
            };
            // The ESP-compatible xTaskCreate wrapper takes bytes, not words.
            if (xTaskCreate(receive, "wss_rx", 8192, this, 4, nullptr) == pdPASS)
                return {};  // The reader may already have run and released this state.
            result = NetworkError::NotInitialized(ESP_ERR_NO_MEM);
        } else {
            result = NetworkError::ServerDisconnected();
        }
    }
    callbackTask.store(xTaskGetCurrentTaskHandle());
    Shutdown(result, false);
    return std::unexpected(result);
}

WebSocket::WebSocket() : state_(new(std::nothrow) State) {}

WebSocket::~WebSocket() {
    if (state_) {
        state_->Stop();
        state_->Release();
    }
}

void WebSocket::SetHeader(const char* key, const char* value) {
    if (state_ && state_->phase.load() == State::Phase::Idle &&
        (!key || !value || !state_->headers.Set(key, value)))
        state_->invalidHeader = true;
}

void WebSocket::SetReceiveBufferSize(size_t size) {
    if (state_ && state_->phase.load() == State::Phase::Idle)
        state_->limit = std::clamp(size, size_t(1), kMaxIncoming);
}

bool WebSocket::IsConnected() const { return state_ && state_->phase.load() == State::Phase::Open; }

NetworkResult<> WebSocket::Connect(const char* uri) {
    if (!state_)
        return std::unexpected(NetworkError::NotInitialized(ESP_ERR_NO_MEM));
    return state_->Connect(uri);
}

bool WebSocket::Send(const std::string& data) { return Send(data.data(), data.size()); }

bool WebSocket::Send(const void* data, size_t len, bool binary, bool fin) {
    return state_ && state_->Send(binary ? kBinary : kText, data, len, fin);
}

void WebSocket::Ping() {
    if (state_)
        state_->Send(kPing, nullptr, 0);
}

bool WebSocket::SendPong(const void* data, size_t len) {
    return state_ && state_->Send(kPong, data, len);
}

void WebSocket::Close() {
    if (state_)
        state_->Stop();
}

void WebSocket::OnConnected(std::function<void()> callback) {
    if (state_ && state_->phase.load() == State::Phase::Idle)
        state_->connected = std::move(callback);
}

void WebSocket::OnDisconnected(std::function<void()> callback) {
    if (state_ && state_->phase.load() == State::Phase::Idle)
        state_->disconnected = std::move(callback);
}

void WebSocket::OnError(std::function<void(const NetworkError&)> callback) {
    if (state_ && state_->phase.load() == State::Phase::Idle)
        state_->error = std::move(callback);
}

void WebSocket::OnData(std::function<void(const char*, size_t, bool)> callback) {
    if (state_ && state_->phase.load() == State::Phase::Idle)
        state_->data = std::move(callback);
}

void WebSocket::OnPing(std::function<void(const char*, size_t)> callback) {
    if (state_ && state_->phase.load() == State::Phase::Idle)
        state_->ping = std::move(callback);
}

void WebSocket::OnPong(std::function<void(const char*, size_t)> callback) {
    if (state_ && state_->phase.load() == State::Phase::Idle)
        state_->pong = std::move(callback);
}
