#include "esp_compat_time.h"

#include <limits.h>
#include <time.h>

extern struct tm* __real_localtime(const time_t* timer);

// Asia/Shanghai is UTC+8 all year (no DST). Keep UTC for TLS; only format
// localtime() results in the configured civic time zone.
static int utc_offset_minutes;

void bl_local_time_set_utc_offset_minutes(int minutes) {
    if (minutes < -14 * 60 || minutes > 14 * 60) {
        minutes = 0;
    }
    utc_offset_minutes = minutes;
}

struct tm* __wrap_localtime(const time_t* timer) {
    if (!timer) {
        return NULL;
    }
    time_t shifted = *timer + (time_t)utc_offset_minutes * 60;
    return __real_localtime(&shifted);
}
