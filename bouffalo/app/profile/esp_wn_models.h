#pragma once
#include <model_path.h>
// No ESP-SR models are present. A null model list selects upstream raw PCM.
#define ESP_WN_PREFIX "wn"
inline char* esp_srmodel_filter(srmodel_list_t*, const char*, const char*) { return nullptr; }
