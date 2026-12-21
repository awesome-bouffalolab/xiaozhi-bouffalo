#pragma once
#define WebSocket WireSocket
#include "../transport/web_socket.h"
#undef WebSocket

class WebSocket final : public WireSocket {
public:
    void SetHeader(const char* key, const char* value);
    void OnData(std::function<void(const char*, size_t, bool)> callback);
    bool Send(const void* data, size_t len, bool binary = false, bool fin = true);
    using WireSocket::Send;

private:
    int version_ = 1;
};
