#pragma once
#include <esp_timer.h>
#include <sys/time.h>
#include <cstring>

// Upstream adds the local timezone before calling settimeofday. Keep this
// presentation clock apart from the UTC time used for certificate validity.
int app_ignore_ota_local_time(const timeval* tv, const void*);
#define settimeofday app_ignore_ota_local_time
