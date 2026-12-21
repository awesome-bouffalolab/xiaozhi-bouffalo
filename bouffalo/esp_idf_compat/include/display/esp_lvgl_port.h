#pragma once
#include <lvgl.h>
#include "esp_lcd_panel_ops.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    int task_priority;
    int task_stack;
    int task_affinity;
    int task_max_sleep_ms;
    int timer_period_ms;
} lvgl_port_cfg_t;

#define ESP_LVGL_PORT_INIT_CONFIG() \
    {.task_priority = 3,            \
     .task_stack = 16384,           \
     .task_affinity = -1,           \
     .task_max_sleep_ms = 40,       \
     .timer_period_ms = 5}
typedef struct {
    esp_lcd_panel_io_handle_t io_handle;
    esp_lcd_panel_handle_t panel_handle;
    esp_lcd_panel_handle_t control_handle;
    uint32_t buffer_size;
    bool double_buffer;
    uint32_t trans_size;
    uint32_t hres, vres;
    bool monochrome;
    struct {
        bool swap_xy, mirror_x, mirror_y;
    } rotation;
    lv_color_format_t color_format;
    struct {
        bool buff_dma, buff_spiram, sw_rotate, swap_bytes, full_refresh, direct_mode;
    } flags;
} lvgl_port_display_cfg_t;
typedef struct {
    struct {
        bool bb_mode, avoid_tearing;
    } flags;
} lvgl_port_display_rgb_cfg_t;
typedef struct {
    struct {
        bool avoid_tearing;
    } flags;
} lvgl_port_display_dsi_cfg_t;

esp_err_t lvgl_port_init(const lvgl_port_cfg_t* cfg);
bool lvgl_port_lock(uint32_t timeout_ms);
void lvgl_port_unlock(void);
lv_display_t* lvgl_port_add_disp(const lvgl_port_display_cfg_t* cfg);
// No RGB or DSI bus in the current backend. Explicitly reject registration.
static inline lv_display_t* lvgl_port_add_disp_rgb(const lvgl_port_display_cfg_t* disp,
                                                   const lvgl_port_display_rgb_cfg_t* rgb) {
    (void)disp;
    (void)rgb;
    return NULL;
}
static inline lv_display_t* lvgl_port_add_disp_dsi(const lvgl_port_display_cfg_t* disp,
                                                   const lvgl_port_display_dsi_cfg_t* dsi) {
    (void)disp;
    (void)dsi;
    return NULL;
}
// Block until a complete refresh after this request, or the timeout elapses.
// One startup caller, invoked outside LVGL locks.
esp_err_t bl_lvgl_port_refresh(uint32_t timeout_ms);
#ifdef __cplusplus
}
#endif
