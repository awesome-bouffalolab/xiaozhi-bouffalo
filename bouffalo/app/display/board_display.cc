#include "board_display.h"
#include <esp_lvgl_port.h>
#include <material_symbols.h>
#include "display_port.h"
#include "lcd_display.h"
#include "lvgl_theme.h"

namespace {
struct Face {
    const char* name;
    const uint8_t* png;
    uint32_t bytes;
};
#include "faces.inc"

// Board binding only. Inherit UI construction, status, notifications, subtitles,
// emoji selection, theme switching and locking from the upstream display stack.
class U10Display final : public LcdDisplay {
public:
    explicit U10Display(esp_lcd_panel_handle_t panel) : LcdDisplay(nullptr, panel, 480, 320) {}
    bool Attach() {
        const lvgl_port_display_cfg_t cfg = {
            .panel_handle = panel_,
            .buffer_size = 480 * 2,
            .hres = 480,
            .vres = 320,
            .color_format = LV_COLOR_FORMAT_RGB565,
            .flags = {.buff_dma = true},
        };
        display_ = lvgl_port_add_disp(&cfg);
        if (!display_)
            return false;
    auto& themes = LvglThemeManager::GetInstance();
        auto* light = themes.GetTheme("light");
        auto* dark = themes.GetTheme("dark");
        if (!light || !dark)
            return false;
        if (!current_theme_)
            current_theme_ = light;
        auto artwork = std::make_shared<EmojiCollection>();
        for (const auto& face : faces) {
            // LvglRawImage holds a read-only view. PNGs stay in flash.
            artwork->AddEmoji(face.name,
                              new LvglRawImage(const_cast<uint8_t*>(face.png), face.bytes));
        }
        light->set_emoji_collection(artwork);
        dark->set_emoji_collection(artwork);
        return true;
    }
};
U10Display* screen = nullptr;
}  // namespace

bool StartBoardDisplay() {
    auto panel = OpenU10Panel();
    if (!panel)
        return false;
    lvgl_port_cfg_t cfg = ESP_LVGL_PORT_INIT_CONFIG();
    if (lvgl_port_init(&cfg) != ESP_OK)
        return false;
    static U10Display lcd(panel);
    if (!lcd.Attach())
        return false;
    screen = &lcd;
    return true;
}
Display* BoardDisplay() { return screen; }
const char* BoardNetworkIcon(bool connected) {
    return connected ? MATERIAL_SYMBOLS_WIFI : MATERIAL_SYMBOLS_WIFI_OFF;
}
