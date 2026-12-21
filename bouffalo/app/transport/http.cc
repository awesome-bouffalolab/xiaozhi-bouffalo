#include "network_interface.h"

#include <esp_http_client.h>
#include <strings.h>
#include <cerrno>
#include <climits>
#include <cstring>
#include <memory>
#include <utility>
#include "bl_trust.h"

namespace {
constexpr size_t kReadAllLimit = 8192;

class Https final : public Http {
public:
    explicit Https(bool (*accept_body)(const std::string&)) : accept_body_(accept_body) {}
    ~Https() override { Close(); }
    void SetTimeout(int ms) override { timeout_ = ms; }
    void SetKeepAlive(bool) override {}  // One connection per request.
    void SetContent(std::string&& content) override { content_ = std::move(content); }
    void SetHeader(const std::string& key, const std::string& value) override {
        if (key.empty() || key.size() > 64 || value.size() > 1024 || key.contains('\0') ||
            value.contains('\0') || (headers_.size() >= 16 && !headers_.contains(key))) {
            bad_header_ = true;
            return;
        }
        headers_[key] = value;
    }

    NetworkResult<> Open(const std::string& method, const std::string& url) override {
        Close();
        // Consume request data once. Never replay headers or a body on a subsequent origin.
        auto headers = std::exchange(headers_, {});
        auto content = std::exchange(content_, {});
        if (std::exchange(bad_header_, false) || timeout_ <= 0 || timeout_ > 60000 ||
            (method != "GET" && method != "POST") || (method == "GET" && !content.empty()) ||
            content.size() > 16384 || url.contains('\0') || strncasecmp(url.c_str(), "https://", 8))
            return Fail(NetworkError::InvalidArgument());

        const char* ca = bl_ca_pem();
        if (!ca || !*ca)
            return Fail(NetworkError::TlsFailed());
        esp_http_client_config_t cfg{};
        cfg.url = url.c_str();
        cfg.cert_pem = ca;
        cfg.cert_len = std::strlen(ca) + 1;
        cfg.method = method == "POST" ? HTTP_METHOD_POST : HTTP_METHOD_GET;
        cfg.timeout_ms = timeout_;
        client_ = esp_http_client_init(&cfg);
        if (!client_)
            return Fail(NetworkError::InvalidArgument());
        for (const auto& [key, value] : headers) {
            auto err = esp_http_client_set_header(client_, key.c_str(), value.c_str());
            if (err != ESP_OK)
                return Abort(NetworkError::InvalidArgument(err));
        }
        int len = static_cast<int>(content.size());
        auto err = esp_http_client_open(client_, len);
        if (err != ESP_OK)
            return Abort(NetworkError::TlsFailed(err));
        if (len && esp_http_client_write(client_, content.data(), len) != len)
            return Abort(NetworkError::TransmitFailed());
        if (esp_http_client_fetch_headers(client_) < 0)
            return Abort(NetworkError::ReceiveFailed());
        return {};
    }

    void Close() override {
        if (client_)
            esp_http_client_cleanup(std::exchange(client_, nullptr));
    }
    NetworkResult<int> GetStatusCode() override {
        if (!client_)
            return FailValue<int>(NetworkError::NotInitialized());
        return esp_http_client_get_status_code(client_);
    }
    std::string GetResponseHeader(const std::string& key) const override {
        char* value = nullptr;
        if (!key.contains('\0'))
            esp_http_client_get_response_header(client_, key.c_str(), &value);
        return value ? value : "";
    }
    size_t GetBodyLength() override {
        auto len = esp_http_client_get_content_length(client_);
        return len > 0 ? static_cast<size_t>(len) : 0;
    }
    NetworkResult<int> Write(const char*, size_t) override {
        // This adapter sends the complete SetContent payload before receiving the status.
        return FailValue<int>(NetworkError::TransmitFailed(ESP_ERR_NOT_SUPPORTED));
    }
    NetworkResult<int> Read(char* buffer, size_t size) override {
        if (!client_)
            return FailValue<int>(NetworkError::NotInitialized());
        if (!buffer || !size || size > INT_MAX)
            return FailValue<int>(NetworkError::InvalidArgument());
        int n = esp_http_client_read(client_, buffer, static_cast<int>(size));
        if (n < 0)
            return FailValue<int>(Error(NetworkError::ReceiveFailed()));
        return n;
    }
    std::string ReadAll() override {
        // Http::ReadAll has no error result. Never hand out a parseable prefix on failure.
        const auto length = GetBodyLength();
        if (length > kReadAllLimit) {
            Close();
            return {};
        }
        std::string body;
        body.reserve(length);
        char buf[512];
        for (;;) {
            auto n = Read(buf, sizeof(buf));
            if (!n || static_cast<size_t>(*n) > kReadAllLimit - body.size()) {
                Close();
                return {};
            }
            if (!*n) {
                if (accept_body_ && !accept_body_(body))
                    return {};
                return body;
            }
            body.append(buf, *n);
        }
    }

private:
    NetworkError Error(NetworkError fallback) const {
        switch (esp_http_client_get_errno(client_)) {
            case ETIMEDOUT:
                return NetworkError::Timeout();
            case EPROTO:
                return NetworkError::ProtocolError();
            default:
                return fallback;
        }
    }
    NetworkResult<> Abort(NetworkError error) {
        error = Error(error);
        Close();
        return Fail(error);
    }

    bool (*accept_body_)(const std::string&);
    esp_http_client_handle_t client_ = nullptr;
    std::map<std::string, std::string> headers_;
    std::string content_;
    int timeout_ = 15000;
    bool bad_header_ = false;
};
}  // namespace

std::unique_ptr<Http> MakeHttp(bool (*accept_body)(const std::string&)) {
    return std::make_unique<Https>(accept_body);
}
