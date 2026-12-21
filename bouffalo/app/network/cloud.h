#pragma once
#include <atomic>
#include "network_interface.h"

struct Session {
    std::atomic<bool> route{false}, failed{false}, connected{false};
    std::atomic<unsigned> sent{0}, received{0}, played{0};
};
extern Session session;
class Cloud final : public NetworkInterface {
public:
    std::unique_ptr<Http> CreateHttp(int) override;
    std::unique_ptr<WebSocket> CreateWebSocket(int) override;
};
