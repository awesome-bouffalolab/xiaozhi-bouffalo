#pragma once
#include <stdint.h>

// Only websocket_protocol.cc needs these four byte-order operations. Pulling
// lwIP sockets into that C++ TU redefines the toolchain's errno macros.
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__);
inline uint16_t htons(uint16_t value) { return __builtin_bswap16(value); }
inline uint16_t ntohs(uint16_t value) { return __builtin_bswap16(value); }
inline uint32_t htonl(uint32_t value) { return __builtin_bswap32(value); }
inline uint32_t ntohl(uint32_t value) { return __builtin_bswap32(value); }
