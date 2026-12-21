#include "bl616cl_glb.h"
void esp_restart(void) {
    GLB_SW_System_Reset();
    for (;;) {
    }
}
