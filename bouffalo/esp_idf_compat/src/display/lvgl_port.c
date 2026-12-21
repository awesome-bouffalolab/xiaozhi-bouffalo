#include "bl_lcd_panel.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

// One fixed-lifetime LVGL display. No per-frame heap allocations or second
// DMA buffer. The board supplies a synchronous, alignment-aware panel.
#ifndef BL_LVGL_TILE_PIXELS
#define BL_LVGL_TILE_PIXELS 960
#endif
static uint16_t pixels[BL_LVGL_TILE_PIXELS]
    __attribute__((section(".nocache_noinit_ram"), aligned(64)));
static StackType_t stack[16384 / sizeof(StackType_t)]
    __attribute__((section(".psram_noinit.display"), aligned(16)));
static StaticTask_t worker;
static lvgl_port_cfg_t config;
static SemaphoreHandle_t mutex, refreshed;
static lv_display_t* screen;
static esp_lcd_panel_handle_t panel;
static bool request;
static esp_err_t fault, refresh_result;

bool lvgl_port_lock(uint32_t timeout_ms) {
    TickType_t ticks = timeout_ms ? pdMS_TO_TICKS(timeout_ms) : portMAX_DELAY;
    return mutex && xSemaphoreTakeRecursive(mutex, ticks ? ticks : 1) == pdTRUE;
}
void lvgl_port_unlock(void) {
    if (mutex)
        xSemaphoreGiveRecursive(mutex);
}
static uint32_t Milliseconds(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static void RoundArea(lv_event_t* event) {
    lv_area_t* a = lv_event_get_param(event);
    const int align = panel->x_align;
    a->x1 -= a->x1 % align;
    a->x2 = ((a->x2 + align) / align) * align - 1;
}
static void Flush(lv_display_t* d, const lv_area_t* a, uint8_t* buf) {
    if (fault == ESP_OK)
        fault = esp_lcd_panel_draw_bitmap(panel, a->x1, a->y1, a->x2 + 1, a->y2 + 1, buf);
    lv_display_flush_ready(d);
}

static void Run(void* arg) {
    (void)arg;
    for (;;) {
        uint32_t sleep = config.task_max_sleep_ms;
        if (lvgl_port_lock(0)) {
            if (request) {
                lv_obj_invalidate(lv_display_get_screen_active(screen));
                lv_refr_now(screen);
                refresh_result = fault;
                request = false;
                xSemaphoreGive(refreshed);
            }
            uint32_t next = lv_timer_handler();
            if (next < sleep)
                sleep = next;
            lvgl_port_unlock();
        }
        if (sleep < (uint32_t)config.timer_period_ms)
            sleep = config.timer_period_ms;
        TickType_t ticks = pdMS_TO_TICKS(sleep);
        vTaskDelay(ticks ? ticks : 1);
    }
}

esp_err_t bl_lvgl_port_refresh(uint32_t timeout_ms) {
    if (!screen || !timeout_ms)
        return ESP_ERR_INVALID_STATE;
    if (!lvgl_port_lock(timeout_ms))
        return ESP_ERR_TIMEOUT;
    if (request) {
        lvgl_port_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    request = true;
    lvgl_port_unlock();
    if (xSemaphoreTake(refreshed, pdMS_TO_TICKS(timeout_ms)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    return refresh_result;
}

esp_err_t lvgl_port_init(const lvgl_port_cfg_t* cfg) {
    if (mutex)
        return ESP_ERR_INVALID_STATE;
    if (!cfg || cfg->task_priority < 0 || cfg->task_priority >= configMAX_PRIORITIES ||
        cfg->task_affinity < -1 || cfg->task_affinity > 0 || cfg->task_stack < 4096 ||
        cfg->task_stack > (int)sizeof(stack) || cfg->timer_period_ms <= 0 ||
        cfg->task_max_sleep_ms < cfg->timer_period_ms)
        return ESP_ERR_INVALID_ARG;
    mutex = xSemaphoreCreateRecursiveMutex();
    if (!mutex)
        return ESP_ERR_NO_MEM;
    refreshed = xSemaphoreCreateBinary();
    if (!refreshed) {
        vSemaphoreDelete(mutex);
        mutex = NULL;
        return ESP_ERR_NO_MEM;
    }
    config = *cfg;
    if (!lv_is_initialized())
        lv_init();
    lv_tick_set_cb(Milliseconds);
    return ESP_OK;
}

lv_display_t* lvgl_port_add_disp(const lvgl_port_display_cfg_t* cfg) {
    if (!mutex || screen || !cfg || !cfg->panel_handle || !cfg->panel_handle->draw || !cfg->hres ||
        !cfg->vres || cfg->hres != cfg->panel_handle->width ||
        cfg->vres != cfg->panel_handle->height || !cfg->panel_handle->x_align ||
        cfg->hres % cfg->panel_handle->x_align || cfg->buffer_size < cfg->hres ||
        cfg->buffer_size > BL_LVGL_TILE_PIXELS || cfg->color_format != LV_COLOR_FORMAT_RGB565 ||
        cfg->double_buffer || cfg->monochrome || cfg->trans_size || cfg->flags.full_refresh ||
        cfg->flags.direct_mode || cfg->flags.sw_rotate || cfg->flags.swap_bytes ||
        cfg->flags.buff_spiram || cfg->rotation.swap_xy || cfg->rotation.mirror_x ||
        cfg->rotation.mirror_y || cfg->io_handle || cfg->control_handle)
        return NULL;
    panel = cfg->panel_handle;
    screen = lv_display_create(cfg->hres, cfg->vres);
    if (!screen)
        return NULL;
    lv_display_set_color_format(screen, cfg->color_format);
    lv_display_set_buffers(screen, pixels, NULL, cfg->buffer_size * sizeof(*pixels),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(screen, Flush);
    lv_display_add_event_cb(screen, RoundArea, LV_EVENT_INVALIDATE_AREA, NULL);
    if (!xTaskCreateStatic(Run, "lvgl_port", config.task_stack / sizeof(*stack), NULL,
                           config.task_priority, stack, &worker)) {
        lv_display_delete(screen);
        screen = NULL;
        return NULL;
    }
    return screen;
}
