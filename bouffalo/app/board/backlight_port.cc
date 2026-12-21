#include "backlight.h"

// BL616CL U10 has no controllable backlight and StandaloneBoard does not expose
// one. Upstream mcp_tools.cc still emits the lambda for its brightness tool;
// the original GetBacklight()/nullptr check means the lambda is never called.
// Satisfy that unused link reference without compiling the LEDC backlight driver.
void Backlight::SetBrightness(uint8_t brightness, bool permanent) {
    (void)brightness;
    (void)permanent;
}
