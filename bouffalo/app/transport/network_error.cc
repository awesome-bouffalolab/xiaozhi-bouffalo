#include "network_error.h"

#include <cerrno>

const char* NetworkError::Name() const {
    switch (code) {
        case NetworkErrc::InvalidArgument:
            return "InvalidArgument";
        case NetworkErrc::NotInitialized:
            return "NotInitialized";
        case NetworkErrc::Timeout:
            return "Timeout";
        case NetworkErrc::DnsFailed:
            return "DnsFailed";
        case NetworkErrc::ConnectFailed:
            return "ConnectFailed";
        case NetworkErrc::TlsFailed:
            return "TlsFailed";
        case NetworkErrc::ProtocolError:
            return "ProtocolError";
        case NetworkErrc::AuthRejected:
            return "AuthRejected";
        case NetworkErrc::ServerDisconnected:
            return "ServerDisconnected";
        case NetworkErrc::NetworkUnavailable:
            return "NetworkUnavailable";
        case NetworkErrc::TransmitFailed:
            return "TransmitFailed";
        case NetworkErrc::ReceiveFailed:
            return "ReceiveFailed";
        case NetworkErrc::HttpFailed:
            return "HttpFailed";
        default:
            return "Unknown";
    }
}

const char* NetworkError::Message() const { return Name(); }

std::string NetworkError::ToString() const {
    return std::string(Name()) + "(" + std::to_string(native) + ")";
}

NetworkError NetworkError::FromErrno(int n) {
    if (n == ETIMEDOUT || n == EAGAIN)
        return Timeout(n);
    if (n == ENETDOWN || n == ENETUNREACH)
        return NetworkUnavailable(n);
    if (n == ECONNRESET || n == EPIPE)
        return ServerDisconnected(n);
    return ConnectFailed(n);
}

NetworkError NetworkError::FromHErrno(int n) { return DnsFailed(n); }

NetworkError NetworkError::FromEsp(esp_err_t n) {
    if (n == ESP_ERR_TIMEOUT)
        return Timeout(n);
    if (n == ESP_ERR_INVALID_ARG)
        return InvalidArgument(n);
    if (n == ESP_ERR_INVALID_STATE)
        return NotInitialized(n);
    return Unknown(n);
}
