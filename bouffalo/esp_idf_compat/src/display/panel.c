#include "bl_lcd_panel.h"
esp_err_t esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t p, int x0, int y0, int x1, int y1,
                                    const void* data) {
    if (!p || !data || !p->draw || x0 < 0 || y0 < 0 || x1 <= x0 || y1 <= y0 || x1 > p->width ||
        y1 > p->height || !p->x_align || x0 % p->x_align || x1 % p->x_align)
        return ESP_ERR_INVALID_ARG;
    return p->draw(x0, y0, x1, y1, data);
}
esp_err_t esp_lcd_panel_disp_on_off(esp_lcd_panel_handle_t p, bool on) {
    if (!p)
        return ESP_ERR_INVALID_ARG;
    return p->power ? p->power(on) : ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_lcd_panel_del(esp_lcd_panel_handle_t p) {
    if (!p)
        return ESP_ERR_INVALID_ARG;
    return p->destroy ? p->destroy() : ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_lcd_panel_io_del(esp_lcd_panel_io_handle_t io) {
    // This port uses board-owned I/O with no separate ESP bus object.
    return io ? ESP_ERR_NOT_SUPPORTED : ESP_ERR_INVALID_ARG;
}
