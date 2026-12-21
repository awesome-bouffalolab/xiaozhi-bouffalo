#include "cloud.h"
#include <esp_log.h>
#include <cstring>
#include <string_view>
#include "cjson_utils.h"

Session session;

namespace {
constexpr const char* tag = "network";
const char* field(const cJSON* obj, const char* name) {
    auto value = cJSON_GetObjectItemCaseSensitive(obj, name);
    return cJSON_IsString(value) ? value->valuestring : nullptr;
}

bool safe_field(const char* value, size_t limit) {
    if (!value || std::strlen(value) > limit)
        return false;
    for (; *value; ++value)
        if (static_cast<unsigned char>(*value) < 32 || *value == 127)
            return false;
    return true;
}

// Adapt discovery to available hardware. Only hand the original OTA parser a
// complete WSS tuple from this response. Never combine new URLs with old tokens,
// start an ESP firmware upgrade, or silently choose MQTT when both are offered.
std::string select_route(const std::string& body) {
    session.route = false;
    if (body.contains('\0') || body.contains("\\u0000"))
        return {};
    CJsonUniquePtr src(cJSON_ParseWithLengthOpts(body.c_str(), body.size() + 1, nullptr, true));
    if (!cJSON_IsObject(src.get()))
        return {};
    auto activation = cJSON_GetObjectItem(src.get(), "activation");
    auto code = field(activation, "code");
    auto challenge = field(activation, "challenge");
    CJsonUniquePtr dst(cJSON_CreateObject());
    if (!dst)
        return {};
    if (code || challenge) {
        if (code && (!*code || std::strlen(code) > 12 ||
                     std::strspn(code, "0123456789") != std::strlen(code)))
            return {};
        if (challenge && !safe_field(challenge, 512))
            return {};
        ESP_LOGI(tag, "Activation required, enter code locally: %s", code ? code : "(challenge)");
        CJsonUniquePtr section(cJSON_DetachItemViaPointer(src.get(), activation));
        if (!cJSON_AddItemToObject(dst.get(), "activation", section.get()))
            return {};
        section.release();
    } else {
        auto ws = cJSON_GetObjectItem(src.get(), "websocket");
        auto url = field(ws, "url");
        auto token = field(ws, "token");
        auto version = cJSON_GetObjectItemCaseSensitive(ws, "version");
        if (!safe_field(url, 1024) || !std::string_view(url).starts_with("wss://") ||
            (cJSON_GetObjectItemCaseSensitive(ws, "token") && !safe_field(token, 768)) ||
            (version && (!cJSON_IsNumber(version) || version->valuedouble != version->valueint ||
                         version->valueint < 1 || version->valueint > 3)))
            return {};
        auto out = cJSON_AddObjectToObject(dst.get(), "websocket");
        if (!out || !cJSON_AddStringToObject(out, "url", url) ||
            !cJSON_AddStringToObject(out, "token", token ? token : "") ||
            !cJSON_AddNumberToObject(out, "version", version ? version->valueint : 1))
            return {};
        session.route = true;
        ESP_LOGI(tag, "HTTPS config WSS v%d", version ? version->valueint : 1);
    }
    CJsonStringUniquePtr encoded(cJSON_PrintUnformatted(dst.get()));
    return encoded ? std::string(encoded.get()) : std::string();
}

class Discovery final : public Http {
    std::unique_ptr<Http> wire = MakeHttp(nullptr);
    bool activation = false;

public:
    void SetTimeout(int t) override { wire->SetTimeout(t); }
    void SetHeader(const std::string& k, const std::string& v) override { wire->SetHeader(k, v); }
    void SetContent(std::string&& content) override { wire->SetContent(std::move(content)); }
    void SetKeepAlive(bool enabled) override { wire->SetKeepAlive(enabled); }
    NetworkResult<> Open(const std::string& method, const std::string& url) override {
        activation = url == CONFIG_OTA_URL "activate";
        if (method != "POST" || (url != CONFIG_OTA_URL && !activation) || session.failed) {
            session.failed = true;
            return Fail(NetworkError::InvalidArgument());
        }
        auto result = wire->Open(method, url);
        if (!result)
            ESP_LOGW(tag, "HTTPS open failed");
        return result;
    }
    void Close() override { wire->Close(); }
    NetworkResult<int> Read(char* p, size_t n) override { return wire->Read(p, n); }
    NetworkResult<int> Write(const char* p, size_t n) override { return wire->Write(p, n); }
    NetworkResult<int> GetStatusCode() override {
        auto rc = wire->GetStatusCode();
        if (rc)
            ESP_LOGI(tag, "HTTPS status=%d", *rc);
        return rc;
    }
    std::string GetResponseHeader(const std::string& k) const override {
        return wire->GetResponseHeader(k);
    }
    size_t GetBodyLength() override { return wire->GetBodyLength(); }
    std::string ReadAll() override {
        auto body = wire->ReadAll();
        if (activation)
            return {};
        auto result = select_route(body);
        if (result.empty()) {
            ESP_LOGE(tag, "No valid WSS or activation response");
            session.failed = true;
        }
        return result;
    }
};

bool accept_audio(const uint8_t* p, size_t n, int v) {
    size_t header = v == 2 ? 16 : v == 3 ? 4 : 0;
    if (n <= header || n - header > 1275)
        return false;
    if (v == 2 && (p[0] || p[1] != 2 || p[2] || p[3] || p[12] || p[13]))
        return false;
    if (v == 3 && p[0])
        return false;
    return !header || size_t(p[header - 2] * 256 + p[header - 1]) == n - header;
}
bool accept_text(const char* p, size_t n) {
    if (!n || n > 8192 || std::memchr(p, 0, n) || std::string_view(p, n).contains("\\u0000"))
        return false;
    const char* end = nullptr;
    CJsonUniquePtr json(cJSON_ParseWithLengthOpts(p, n, &end, false));
    if (!json || !end || end > p + n ||
        std::string_view(end, p + n).find_first_not_of(" \r\n\t") != std::string_view::npos)
        return false;
    auto name = field(json.get(), "type");
    if (!name)
        return false;
    std::string_view type(name);
    if (type == "hello") {
        auto id = field(json.get(), "session_id");
        auto params = cJSON_GetObjectItem(json.get(), "audio_params");
        auto rate = cJSON_GetObjectItem(params, "sample_rate");
        auto ms = cJSON_GetObjectItem(params, "frame_duration");
        auto fmt = field(params, "format");
        auto channels = cJSON_GetObjectItem(params, "channels");
        if ((id && (!safe_field(id, 128) || std::strpbrk(id, "\"\\"))) ||
            (fmt && std::strcmp(fmt, "opus")) || (channels && channels->valueint != 1) ||
            (rate && (rate->valueint != 16000 && rate->valueint != 24000)) ||
            (ms && ms->valueint != 60 && ms->valueint != 40 && ms->valueint != 20))
            return false;
        ESP_LOGI(tag, "WSS hello");
        return true;
    }
    if (type == "mcp")
        ESP_LOGI(tag, "MCP request");
    return type == "mcp" || type == "tts" || type == "stt" || type == "llm" || type == "alert";
}
}  // namespace

void WebSocket::SetHeader(const char* key, const char* value) {
    if (!std::strcmp(key, "Protocol-Version"))
        version_ = value[0] - '0';
    WireSocket::SetHeader(key, value);
}
void WebSocket::OnData(std::function<void(const char*, size_t, bool)> fn) {
    WireSocket::OnData([v = version_, fn = std::move(fn)](const char* p, size_t n, bool audio) {
        if (session.failed || !fn)
            return;
        if (audio) {
            if (!accept_audio(reinterpret_cast<const uint8_t*>(p), n, v)) {
                ESP_LOGW(tag, "Dropped invalid audio frame");
                return;
            }
            ++session.received;
        } else if (!accept_text(p, n))
            return;
        fn(p, n, audio);
    });
}
bool WebSocket::Send(const void* data, size_t n, bool audio, bool fin) {
    if (session.failed || !WireSocket::Send(data, n, audio, fin))
        return false;
    if (audio)
        ++session.sent;
    return true;
}
std::unique_ptr<Http> Cloud::CreateHttp(int) { return std::make_unique<Discovery>(); }
std::unique_ptr<WebSocket> Cloud::CreateWebSocket(int) {
    if (!session.route || session.failed || !session.connected)
        return nullptr;
    return std::make_unique<WebSocket>();
}
