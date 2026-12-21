#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Presentation only: the system clock, SNTP and TLS continue to use UTC.
// The offset applies to localtime() calls in a target using this helper.
void bl_local_time_set_utc_offset_minutes(int minutes);

#ifdef __cplusplus
}
#endif
