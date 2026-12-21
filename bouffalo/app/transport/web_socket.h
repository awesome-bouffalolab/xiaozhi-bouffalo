#pragma once

#include <cstddef>
#include <functional>
#include <string>

#include "network_error.h"

class NetworkInterface;

// One WSS connection. Configure from the owning task before Connect. Send may
// run concurrently with reception. Callbacks borrow their payload until return.
class WebSocket {
public:
    WebSocket();
    WebSocket(NetworkInterface*, int) : WebSocket() {}
    ~WebSocket();
    WebSocket(const WebSocket&) = delete;
    WebSocket& operator=(const WebSocket&) = delete;

    void SetHeader(const char* key, const char* value);
    // Maximum assembled message, not a per-fragment limit. Default 16 KiB, cap 32 KiB.
    void SetReceiveBufferSize(size_t size);
    bool IsConnected() const;
    NetworkResult<> Connect(const char* uri);
    bool Send(const std::string& data);
    bool Send(const void* data, size_t len, bool binary = false, bool fin = true);
    void Ping();
    bool SendPong(const void* data, size_t len);

    // Suppress further callbacks and drain the receive task. Calling this from
    // a callback requests shutdown on return instead of joining the same task.
    void Close();

    void OnConnected(std::function<void()> callback);
    void OnDisconnected(std::function<void()> callback);
    void OnData(std::function<void(const char*, size_t, bool)> callback);
    void OnError(std::function<void(const NetworkError&)> callback);
    // A registered handler takes responsibility for replying via SendPong.
    void OnPing(std::function<void(const char*, size_t)> callback);
    void OnPong(std::function<void(const char*, size_t)> callback);

private:
    struct State;
    State* const state_;
};
