#pragma once
#include <memory>

#include "http.h"
#include "web_socket.h"

// The two esp-ml307 factories used by upstream Ota and WebsocketProtocol.
class NetworkInterface {
public:
    virtual ~NetworkInterface() = default;
    virtual std::unique_ptr<Http> CreateHttp(int connect_id = -1) = 0;
    virtual std::unique_ptr<WebSocket> CreateWebSocket(int connect_id = -1) = 0;
};

std::unique_ptr<Http> MakeHttp(bool (*accept_body)(const std::string&));
