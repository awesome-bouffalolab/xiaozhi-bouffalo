#include <stddef.h>
#include <stdint.h>

int __real_lcd_dbi_transmit_cmd_para(uint8_t cmd, uint32_t* parameters, size_t count);

// The SDK ST7796 driver passes byte arrays (including a single-byte direction
// local), but its DBI FIFO reads ceil(count/4) uint32_t words. WRAM rejects an
// unaligned word load. Bounce only command parameters; pixels stay on DMA.
int __wrap_lcd_dbi_transmit_cmd_para(uint8_t cmd, uint32_t* parameters, size_t count) {
    if (count > UINT8_MAX || (count && !parameters))
        return -1;
    if (!count)
        return __real_lcd_dbi_transmit_cmd_para(cmd, NULL, 0);

    uint32_t aligned[64];
    const size_t words = (count + 3) / 4;
    for (size_t i = 0; i < words; ++i)
        aligned[i] = 0;
    // Volatile byte loads prevent the compiler from combining reads into an
    // unaligned word access. Zero padding makes the final FIFO word safe too.
    const volatile uint8_t* bytes = (const volatile uint8_t*)parameters;
    for (size_t i = 0; i < count; ++i)
        aligned[i / 4] |= (uint32_t)bytes[i] << ((i % 4) * 8);
    return __real_lcd_dbi_transmit_cmd_para(cmd, aligned, count);
}
