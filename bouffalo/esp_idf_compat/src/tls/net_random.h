#pragma once

#include "bflb_sec_trng.h"

static inline int bl_net_random(unsigned char* out, size_t len) {
    // Serialize the single hardware engine like the SDK's entropy port, but
    // propagate failures instead of reporting uninitialized entropy.
    uintptr_t flags = bflb_irq_save();
    int result = bflb_trng_readlen(out, len);
    bflb_irq_restore(flags);
    return result;
}
