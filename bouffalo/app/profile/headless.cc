#include "assets.h"
#include "ota_clock.h"

Assets::Assets() = default;
Assets::~Assets() = default;
bool Assets::Download(std::string, std::function<void(int, size_t)>) { return false; }
bool Assets::Apply(bool) { return false; }

// Display time is provided by the localtime presentation adapter. Never feed
// the OTA server's local timezone offset back into the system UTC clock.
int app_ignore_ota_local_time(const timeval* tv, const void*) {
    return tv && tv->tv_sec > 0 && tv->tv_usec >= 0 && tv->tv_usec < 1000000 ? 0 : -1;
}

// Allocator choice must remain constant for the lifetime of a glyph vector.
// This build targets the 4 MiB PSRAM board and advertises glyph_push=false.
bool TextGlyphStorageUsesPsram() { return true; }
