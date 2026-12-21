// BL616CL I2S0. Clock and slot format follow the BL616CL LHAL examples.
// The caller chooses pins, owns mode transitions and supplies the codec policy.
#include "driver/i2s_std.h"

#include <string.h>

#include "FreeRTOS.h"
#include "bflb_dma.h"
#include "bflb_gpio.h"
#include "bflb_i2s.h"
#include "bflb_mtimer.h"
#include "bl616cl_glb.h"
#include "task.h"

enum { BLOCKS = 8, FRAMES = 160, RATE = 16000, BLOCK_MS = FRAMES * 1000 / RATE };

struct bl_i2s_channel {
    struct bflb_device_s* dma;
    bool initialized;
    gpio_num_t data_pin;
};

static struct bl_i2s_channel tx, rx;
static i2s_chan_handle_t volatile active;
static struct bflb_device_s *i2s, *gpio;
static i2s_std_gpio_config_t pins;

// Half-duplex: the directions share the same 5 KiB of non-cacheable SRAM.
// No initial content of a NOINIT buffer is ever sent or returned to the caller.
static ATTR_NOCACHE_NOINIT_RAM_SECTION uint32_t pcm[BLOCKS][FRAMES] __ALIGNED(32);
static ATTR_NOCACHE_NOINIT_RAM_SECTION struct bflb_dma_channel_lli_pool_s lli[BLOCKS] __ALIGNED(32);
static ATTR_NOCACHE_NOINIT_RAM_SECTION uint32_t zero __ALIGNED(32);
static struct bflb_dma_channel_lli_pool_s silence;

static volatile struct {
    uint32_t written, completed;
    bool silent, drained, failed;
} playback;

static struct {
    uint64_t checked_ms;
    uint32_t retired, index;
    size_t offset;
    bool failed;
} capture;

static bool valid_channel(i2s_chan_handle_t channel) {
    return (channel == &tx || channel == &rx) && channel->dma;
}

esp_err_t i2s_new_channel(const i2s_chan_config_t* config, i2s_chan_handle_t* out_tx,
                          i2s_chan_handle_t* out_rx) {
    if (!config || out_tx == out_rx)
        return ESP_ERR_INVALID_ARG;
    if (config->id != I2S_NUM_0 || config->role != I2S_ROLE_MASTER ||
        config->dma_desc_num != BLOCKS || config->dma_frame_num != FRAMES)
        return ESP_ERR_NOT_SUPPORTED;
    if (tx.dma || rx.dma)
        return ESP_ERR_INVALID_STATE;

    i2s = bflb_device_get_by_name("i2s0");
    gpio = bflb_device_get_by_name("gpio");
    struct bflb_device_s* tx_dma = out_tx ? bflb_device_get_by_name("dma0_ch0") : NULL;
    struct bflb_device_s* rx_dma = out_rx ? bflb_device_get_by_name("dma0_ch1") : NULL;
    if (!i2s || !gpio || (out_tx && !tx_dma) || (out_rx && !rx_dma))
        return ESP_ERR_NOT_FOUND;
    if (out_tx) {
        tx.dma = tx_dma;
        *out_tx = &tx;
    }
    if (out_rx) {
        rx.dma = rx_dma;
        *out_rx = &rx;
    }
    return ESP_OK;
}

static bool valid_pin(gpio_num_t pin, unsigned signal) {
    // BL616CL uses fixed alternate functions, not an ESP GPIO matrix.
    return (unsigned)pin < GPIO_PIN_MAX && ((unsigned)pin % 4) == signal;
}

static bool route_mclk(gpio_num_t pin) {
    switch (pin) {
        case I2S_GPIO_UNUSED:
            return true;
        case 0:
            return GLB_Set_Chip_Clock_Out0_Sel(GLB_CHIP_CLK_OUT_0_I2S_REF_CLK) == SUCCESS;
        case 1:
            return GLB_Set_Chip_Clock_Out1_Sel(GLB_CHIP_CLK_OUT_1_I2S_REF_CLK) == SUCCESS;
        case 2:
            return GLB_Set_Chip_Clock_Out2_Sel(GLB_CHIP_CLK_OUT_2_I2S_REF_CLK) == SUCCESS;
        case 3:
            return GLB_Set_Chip_Clock_Out3_Sel(GLB_CHIP_CLK_OUT_3_I2S_REF_CLK) == SUCCESS;
        default:
            return false;
    }
}

static void mux(gpio_num_t pin, uint32_t function) {
    bflb_gpio_init(gpio, pin, function | GPIO_ALTERNATE | GPIO_PULLUP | GPIO_SMT_EN | GPIO_DRV_1);
}

static esp_err_t configure_bus(const i2s_std_config_t* config) {
    const uint32_t rate = config->clk_cfg.sample_rate_hz;
    const uint32_t mclk = rate * config->clk_cfg.mclk_multiple;
    // Existing 320 MHz reference / 26, then / 24 for BCLK. LRCK ~16025.6 Hz.
    const uint8_t divider = (320000000U + mclk / 2) / mclk - 1;
    if (GLB_Set_I2S_CLK(ENABLE, divider, GLB_I2S_DI_SEL_I2S_DI_INPUT,
                        GLB_I2S_DO_SEL_I2S_DO_OUTPT) != SUCCESS)
        return ESP_FAIL;

    const struct bflb_i2s_config_s bus = {
        .bclk_freq_hz = rate * 2 * config->slot_cfg.data_bit_width,
        .role = I2S_ROLE_MASTER,
        .format_mode = I2S_MODE_LEFT_JUSTIFIED,
        .channel_mode = I2S_CHANNEL_MODE_NUM_2,
        .frame_width = I2S_SLOT_WIDTH_16,
        .data_width = I2S_SLOT_WIDTH_16,
        .fs_offset_cycle = 1,
        .tx_fifo_threshold = 4,
        .rx_fifo_threshold = 4,
    };
    bflb_i2s_init(i2s, &bus);
    if (bflb_i2s_feature_control(i2s, I2S_CMD_CHANNEL_LR_MERGE, true) < 0 ||
        !route_mclk(config->gpio_cfg.mclk)) {
        bflb_i2s_deinit(i2s);
        GLB_Set_I2S_CLK(DISABLE, 0, GLB_I2S_DI_SEL_I2S_DI_INPUT, GLB_I2S_DO_SEL_I2S_DO_OUTPT);
        return ESP_FAIL;
    }
    pins = config->gpio_cfg;
    if (pins.mclk != I2S_GPIO_UNUSED)
        mux(pins.mclk, GPIO_FUNC_CLKOUT);
    mux(pins.bclk, GPIO_FUNC_I2S);
    mux(pins.ws, GPIO_FUNC_I2S);
    return ESP_OK;
}

esp_err_t i2s_channel_init_std_mode(i2s_chan_handle_t channel, const i2s_std_config_t* config) {
    if (!valid_channel(channel) || !config)
        return ESP_ERR_INVALID_ARG;
    if (channel->initialized || active)
        return ESP_ERR_INVALID_STATE;
    if (config->clk_cfg.sample_rate_hz != RATE ||
        config->clk_cfg.mclk_multiple != I2S_MCLK_MULTIPLE_768 ||
        config->slot_cfg.data_bit_width != I2S_DATA_BIT_WIDTH_16BIT ||
        config->slot_cfg.slot_mode != I2S_SLOT_MODE_STEREO || !config->slot_cfg.bit_shift)
        return ESP_ERR_NOT_SUPPORTED;

    const i2s_std_gpio_config_t* p = &config->gpio_cfg;
    gpio_num_t data = channel == &tx ? p->dout : p->din;
    if (!valid_pin(p->bclk, 0) || !valid_pin(p->ws, 1) ||
        !valid_pin(data, channel == &tx ? 3 : 2) || p->mclk < I2S_GPIO_UNUSED || p->mclk > 3 ||
        p->mclk == p->bclk || p->mclk == p->ws || p->mclk == data)
        return ESP_ERR_INVALID_ARG;
    if (tx.initialized || rx.initialized) {
        if (p->mclk != pins.mclk || p->bclk != pins.bclk || p->ws != pins.ws)
            return ESP_ERR_INVALID_ARG;
    } else {
        esp_err_t err = configure_bus(config);
        if (err != ESP_OK)
            return err;
    }
    mux(data, GPIO_FUNC_I2S);
    channel->data_pin = data;
    channel->initialized = true;
    return ESP_OK;
}

esp_err_t i2s_del_channel(i2s_chan_handle_t channel) {
    if (!valid_channel(channel))
        return ESP_ERR_INVALID_ARG;
    if (channel == active)
        return ESP_ERR_INVALID_STATE;
    if (channel->initialized) {
        bflb_gpio_deinit(gpio, channel->data_pin);
        channel->initialized = false;
        if (!tx.initialized && !rx.initialized) {
            bflb_i2s_deinit(i2s);
            bflb_gpio_deinit(gpio, pins.bclk);
            bflb_gpio_deinit(gpio, pins.ws);
            if (pins.mclk != I2S_GPIO_UNUSED)
                bflb_gpio_deinit(gpio, pins.mclk);
            GLB_Set_I2S_CLK(DISABLE, 0, GLB_I2S_DI_SEL_I2S_DI_INPUT, GLB_I2S_DO_SEL_I2S_DO_OUTPT);
        }
    }
    channel->dma = NULL;
    return ESP_OK;
}

static bool start_dma(struct bflb_device_s* dma, const struct bflb_dma_channel_lli_pool_s* first) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (bflb_dma_feature_control(dma, DMA_CMD_SET_LLI_CONFIG, (size_t)first) < 0)
        return false;
    bflb_dma_channel_start(dma);
    return true;
}

// TX is deliberately NOT cyclic: an absent writer or delayed IRQ cannot replay
// old PCM. Only the ISR advances completed. SET_LLI_CONFIG loads four registers;
// no buffer copies, allocation, RTOS calls or application callbacks here.
static void tx_complete(void* arg) {
    if (active != arg)
        return;
    if (!playback.silent)
        ++playback.completed;
    // A full silent block after the last payload drains the FIFO and shifter.
    bool empty = playback.completed == playback.written;
    playback.drained = playback.silent && empty;
    playback.silent = empty;
    if (!start_dma(tx.dma, empty ? &silence : &lli[playback.completed % BLOCKS]))
        playback.failed = true;
}

static bool prepare_dma(i2s_chan_handle_t channel) {
    bool output = channel == &tx;
    const struct bflb_dma_channel_config_s cfg = {
        .direction = output ? DMA_MEMORY_TO_PERIPH : DMA_PERIPH_TO_MEMORY,
        .src_req = output ? DMA_REQUEST_NONE : DMA_REQUEST_I2S_RX,
        .dst_req = output ? DMA_REQUEST_I2S_TX : DMA_REQUEST_NONE,
        .src_addr_inc = output,
        .dst_addr_inc = !output,
        .src_burst_count = DMA_BURST_INCR1,
        .dst_burst_count = DMA_BURST_INCR1,
        .src_width = DMA_DATA_WIDTH_32BIT,
        .dst_width = DMA_DATA_WIDTH_32BIT,
    };
    bflb_dma_channel_init(channel->dma, &cfg);
    bflb_dma_channel_tcint_mask(channel->dma, true);
    bflb_dma_channel_tcint_clear(channel->dma);

    union bflb_dma_lli_control_s control = {0};
    control.bits.TransferSize = FRAMES;
    control.bits.SWidth = cfg.src_width;
    control.bits.DWidth = cfg.dst_width;
    control.bits.SI = cfg.src_addr_inc;
    control.bits.DI = cfg.dst_addr_inc;
    control.bits.I = output;
    for (unsigned n = 0; n < BLOCKS; ++n) {
        uint32_t buffer = (uint32_t)(uintptr_t)pcm[n];
        lli[n].src_addr = output ? buffer : DMA_ADDR_I2S_RDR;
        lli[n].dst_addr = output ? DMA_ADDR_I2S_TDR : buffer;
        lli[n].nextlli = output ? 0 : (uint32_t)(uintptr_t)&lli[(n + 1) % BLOCKS];
        lli[n].control = control;
    }
    if (output) {
        zero = 0;
        silence = lli[0];
        silence.src_addr = (uint32_t)(uintptr_t)&zero;
        silence.control.bits.SI = 0;
        playback.written = playback.completed = 0;
        playback.silent = playback.drained = true;
        playback.failed = false;
        bflb_dma_channel_irq_attach(channel->dma, tx_complete, channel);
        bflb_i2s_link_txdma(i2s, true);
    } else {
        memset(&capture, 0, sizeof(capture));
        int counter = bflb_dma_feature_control(channel->dma, DMA_CMD_GET_LLI_COUNT, 0);
        if (counter < 0 || counter > 1023)
            return false;
        capture.retired = (uint32_t)counter;
        capture.checked_ms = bflb_mtimer_get_time_ms();
        bflb_i2s_link_rxdma(i2s, true);
    }
    return true;
}

esp_err_t i2s_channel_enable(i2s_chan_handle_t channel) {
    if (!valid_channel(channel))
        return ESP_ERR_INVALID_ARG;
    if (!channel->initialized || active)
        return ESP_ERR_INVALID_STATE;

    bool output = channel == &tx;
    int clear = output ? I2S_CMD_CLEAR_TX_FIFO : I2S_CMD_CLEAR_RX_FIFO;
    if (bflb_i2s_feature_control(i2s, clear, 0) < 0)
        return ESP_FAIL;
    if (!prepare_dma(channel))
        return ESP_FAIL;
    active = channel;
    unsigned flags = I2S_ARG_CMD_MASTER | (output ? I2S_ARG_CMD_TX : I2S_ARG_CMD_RX);
    if (!start_dma(channel->dma, output ? &silence : lli) ||
        bflb_i2s_feature_control(i2s, I2S_CMD_ENABLE_CONTROL, flags) < 0) {
        i2s_channel_disable(channel);
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t i2s_channel_disable(i2s_chan_handle_t channel) {
    if (!valid_channel(channel))
        return ESP_ERR_INVALID_ARG;
    if (active != channel)
        return ESP_ERR_INVALID_STATE;
    // DMA0 has a shared ISR that calls the registered pointer without a NULL
    // check. Quiesce and clear this channel before detaching, not the whole IRQ.
    taskENTER_CRITICAL();
    active = NULL;
    bflb_dma_channel_stop(channel->dma);
    bflb_dma_channel_tcint_mask(channel->dma, true);
    bflb_dma_channel_tcint_clear(channel->dma);
    if (channel == &tx)
        bflb_dma_channel_irq_detach(channel->dma);
    taskEXIT_CRITICAL();

    unsigned flags = I2S_ARG_CMD_MASTER | I2S_ARG_CMD_TX | I2S_ARG_CMD_RX;
    int rc = bflb_i2s_feature_control(i2s, I2S_CMD_DISABLE_CONTROL, flags);
    bflb_i2s_link_txdma(i2s, false);
    bflb_i2s_link_rxdma(i2s, false);
    // The shared DMA ring is NOINIT. Clear it when stopping the microphone.
    if (channel == &rx) {
        for (unsigned block = 0; block < BLOCKS; ++block) {
            volatile uint32_t* lane = pcm[block];
            for (unsigned i = 0; i < FRAMES; ++i)
                lane[i] = 0;
        }
    }
    int clear = channel == &tx ? I2S_CMD_CLEAR_TX_FIFO : I2S_CMD_CLEAR_RX_FIFO;
    return bflb_i2s_feature_control(i2s, clear, 0) < 0 || rc < 0 ? ESP_FAIL : ESP_OK;
}

static bool wait_tick(uint64_t deadline) {
    if (bflb_mtimer_get_time_ms() >= deadline)
        return false;
    vTaskDelay(1);
    return true;
}

esp_err_t i2s_channel_write(i2s_chan_handle_t channel, const void* src, size_t size,
                            size_t* bytes_written, uint32_t timeout_ms) {
    if (bytes_written)
        *bytes_written = 0;
    if (channel != &tx || (!src && size))
        return ESP_ERR_INVALID_ARG;
    if (active != channel)
        return ESP_ERR_INVALID_STATE;
    if (size % sizeof(uint32_t))
        return ESP_ERR_INVALID_SIZE;

    uint64_t deadline = bflb_mtimer_get_time_ms() + timeout_ms;
    size_t done = 0;
    while (done < size) {
        if (playback.failed)
            return ESP_FAIL;
        if (playback.written - playback.completed >= BLOCKS) {
            if (!wait_tick(deadline))
                return ESP_ERR_TIMEOUT;
            continue;
        }
        // Unpublished slots are task-owned. Never pad a short write midstream.
        unsigned n = playback.written % BLOCKS;
        size_t bytes = size - done < sizeof(pcm[n]) ? size - done : sizeof(pcm[n]);
        memcpy(pcm[n], (const uint8_t*)src + done, bytes);
        lli[n].control.bits.TransferSize = bytes / sizeof(uint32_t);
        taskENTER_CRITICAL();
        ++playback.written;
        playback.drained = false;
        taskEXIT_CRITICAL();
        done += bytes;
        if (bytes_written)
            *bytes_written = done;
    }
    return ESP_OK;
}

esp_err_t bl_i2s_wait_tx_done(i2s_chan_handle_t channel, uint32_t timeout_ms) {
    if (channel != &tx)
        return ESP_ERR_INVALID_ARG;
    if (active != channel)
        return ESP_ERR_INVALID_STATE;
    uint64_t deadline = bflb_mtimer_get_time_ms() + timeout_ms;
    while (!playback.drained && !playback.failed) {
        if (!wait_tick(deadline))
            return ESP_ERR_TIMEOUT;
    }
    return playback.failed ? ESP_FAIL : ESP_OK;
}

esp_err_t i2s_channel_read(i2s_chan_handle_t channel, void* dest, size_t size, size_t* bytes_read,
                           uint32_t timeout_ms) {
    if (bytes_read)
        *bytes_read = 0;
    if (channel != &rx || (!dest && size))
        return ESP_ERR_INVALID_ARG;
    if (active != channel)
        return ESP_ERR_INVALID_STATE;
    if (size % sizeof(uint32_t))
        return ESP_ERR_INVALID_SIZE;

    uint64_t deadline = bflb_mtimer_get_time_ms() + timeout_ms;
    size_t done = 0;
    while (done < size) {
        // Continuous RX, independent of interrupt latency. Like the SDK xcodec
        // driver, use the hardware's 10-bit LLI counter, not IRQ counts. Reject
        // a long scheduling gap even if a full counter wrap would hide it.
        taskENTER_CRITICAL();
        uint64_t now = bflb_mtimer_get_time_ms();
        int count = bflb_dma_feature_control(rx.dma, DMA_CMD_GET_LLI_COUNT, 0);
        uint32_t ready = (count - capture.retired) & 1023U;
        // Leave one full descriptor of margin while copying at most 640 bytes.
        if (capture.failed || count < 0 || count > 1023 || ready >= BLOCKS - 1 ||
            now - capture.checked_ms >= BLOCKS * BLOCK_MS) {
            capture.failed = true;
            taskEXIT_CRITICAL();
            return ESP_FAIL;
        }
        capture.checked_ms = now;
        if (ready) {
            size_t left = sizeof(pcm[0]) - capture.offset;
            size_t bytes = size - done < left ? size - done : left;
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            memcpy((uint8_t*)dest + done, (const uint8_t*)pcm[capture.index] + capture.offset,
                   bytes);
            capture.offset += bytes;
            if (capture.offset == sizeof(pcm[0])) {
                capture.offset = 0;
                capture.index = (capture.index + 1) % BLOCKS;
                ++capture.retired;
            }
            done += bytes;
            if (bytes_read)
                *bytes_read = done;
        }
        taskEXIT_CRITICAL();
        if (!ready && !wait_tick(deadline))
            return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}
