#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include "nvs_flash.h"
extern "C" {
#include "lfs_kv.h"
}

namespace {
// The SDK closes the LittleFS file before reporting a successful write.
// Store only this adapter's records in one bounded, versioned KV blob.
// No raw structs on disk. Each record is [ns:16][key:16][kind:1][size:LE16][data].
constexpr char kStore[] = "esp.nvs.v1";
constexpr uint8_t kMagic[] = {'N', 'V', 'S', 1};
constexpr size_t kLimit = 8192;
constexpr size_t kHeader = 35;
enum Kind : uint8_t { Namespace, String, I32, U8 };
struct Handle {
    nvs_handle_t id;
    char ns[NVS_NAMESPACE_NAME_MAX_SIZE];
    bool writable;
};
std::mutex guard;
Handle handles[16]{};
nvs_handle_t next_id;
bool initialized;

size_t bounded_length(const char* value, size_t limit) {
    size_t n = 0;
    while (n < limit && value[n])
        ++n;
    return n;
}

bool name_ok(const char* name) { return name && name[0] && bounded_length(name, 16) < 16; }

Handle* lookup(nvs_handle_t id) {
    if (id) {
        for (auto& h : handles)
            if (h.id == id)
                return &h;
    }
    return nullptr;
}

void reset_handles() {
    initialized = false;
    for (auto& h : handles)
        h = {};
}

size_t size_of(const uint8_t* record) {
    return kHeader + size_t(record[33]) + size_t(record[34]) * 256;
}

bool valid_record(const uint8_t* r, size_t left) {
    if (left < kHeader || size_of(r) > left || !r[0] || r[15] || r[31])
        return false;
    const size_t n = size_of(r) - kHeader;
    if (r[32] == Namespace)
        return !r[16] && n == 0;
    if (!r[16])
        return false;
    switch (r[32]) {
        case I32:
            return n == 4;
        case U8:
            return n == 1;
        case String:
            return n && bounded_length(reinterpret_cast<const char*>(r + kHeader), n) == n - 1;
        default:
            return false;
    }
}

// Read an up-to-date snapshot under the same lock for every operation. A
// failed write never poisons subsequent reads, even with multiple open handles.
struct Snapshot {
    uint8_t* data = static_cast<uint8_t*>(std::malloc(kLimit));
    size_t used = 0;

    Snapshot() = default;
    Snapshot(const Snapshot&) = delete;
    Snapshot& operator=(const Snapshot&) = delete;
    ~Snapshot() { std::free(data); }

    esp_err_t load() {
        if (!data)
            return ESP_ERR_NO_MEM;
        errno = 0;
        const size_t got = lfs_kv_get_blob(kStore, data, kLimit, &used);
        if (!got && !used && errno == ENOENT) {
            std::memcpy(data, kMagic, sizeof(kMagic));
            used = sizeof(kMagic);
            return ESP_OK;
        }
        if (got != used || used < sizeof(kMagic) || std::memcmp(data, kMagic, sizeof(kMagic)))
            return ESP_FAIL;
        for (size_t i = sizeof(kMagic); i < used; i += size_of(data + i))
            if (!valid_record(data + i, used - i))
                return ESP_FAIL;
        return ESP_OK;
    }

    esp_err_t save() const {
        const auto result = lfs_kv_set_blob(kStore, data, used);
        if (result == LFS_KV_ERR_FULL)
            return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
        return result == LFS_KV_OK ? ESP_OK : ESP_FAIL;
    }

    uint8_t* find(const char* ns, const char* key) {
        for (auto* r = data + sizeof(kMagic); r < data + used; r += size_of(r)) {
            if (std::strcmp(ns, reinterpret_cast<char*>(r)))
                continue;
            if (!key ? r[32] != Namespace : !std::strcmp(key, reinterpret_cast<char*>(r + 16)))
                return r;
        }
        return nullptr;
    }

    void remove(uint8_t* r) {
        auto* end = r + size_of(r);
        used -= size_of(r);
        std::memmove(r, end, size_t(data + used - r));
    }

    esp_err_t put(const char* ns, const char* key, Kind type, const void* value, size_t length) {
        auto* r = find(ns, key);
        if (r) {
            if (r[32] == type && size_of(r) == kHeader + length &&
                (!length || !std::memcmp(r + kHeader, value, length)))
                return ESP_OK;
            remove(r);
        }
        if (kHeader + length > kLimit - used)
            return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
        r = data + used;
        std::memset(r, 0, kHeader);
        std::memcpy(r, ns, std::strlen(ns));
        std::memcpy(r + 16, key, std::strlen(key));
        r[32] = type;
        r[33] = uint8_t(length);
        r[34] = uint8_t(length >> 8);
        if (length)
            std::memcpy(r + kHeader, value, length);
        used += kHeader + length;
        return save();
    }
};

esp_err_t read_value(nvs_handle_t id, const char* key, Kind type, void* out, size_t* length) {
    std::lock_guard<std::mutex> lock(guard);
    auto* h = lookup(id);
    if (!h)
        return ESP_ERR_NVS_INVALID_HANDLE;
    if (!name_ok(key))
        return ESP_ERR_NVS_INVALID_NAME;
    if (!length || (!out && type != String))
        return ESP_ERR_INVALID_ARG;
    Snapshot snapshot;
    auto err = snapshot.load();
    if (err != ESP_OK)
        return err;
    auto* r = snapshot.find(h->ns, key);
    if (!r)
        return ESP_ERR_NVS_NOT_FOUND;
    if (r[32] != type)
        return ESP_ERR_NVS_TYPE_MISMATCH;
    const size_t n = size_of(r) - kHeader;
    if (out && *length < n) {
        *length = n;
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    *length = n;
    if (out)
        std::memcpy(out, r + kHeader, n);
    return ESP_OK;
}

esp_err_t write_value(nvs_handle_t id, const char* key, Kind type, const void* value, size_t n) {
    std::lock_guard<std::mutex> lock(guard);
    auto* h = lookup(id);
    if (!h)
        return ESP_ERR_NVS_INVALID_HANDLE;
    if (!h->writable)
        return ESP_ERR_NVS_READ_ONLY;
    if (!name_ok(key))
        return ESP_ERR_NVS_INVALID_NAME;
    if (n > 4000)
        return ESP_ERR_NVS_VALUE_TOO_LONG;
    Snapshot snapshot;
    auto err = snapshot.load();
    if (err != ESP_OK)
        return err;
    return snapshot.put(h->ns, key, type, value, n);
}

esp_err_t erase(nvs_handle_t id, const char* key) {
    std::lock_guard<std::mutex> lock(guard);
    auto* h = lookup(id);
    if (!h)
        return ESP_ERR_NVS_INVALID_HANDLE;
    if (!h->writable)
        return ESP_ERR_NVS_READ_ONLY;
    Snapshot snapshot;
    auto err = snapshot.load();
    if (err != ESP_OK)
        return err;
    auto* r = snapshot.find(h->ns, key);
    if (!r)
        return key ? ESP_ERR_NVS_NOT_FOUND : ESP_OK;
    do {
        snapshot.remove(r);
    } while (!key && (r = snapshot.find(h->ns, nullptr)));
    return snapshot.save();
}
}  // namespace

esp_err_t nvs_flash_init() {
    std::lock_guard<std::mutex> lock(guard);
    if (initialized)
        return ESP_OK;
    if (!lfs_kv_fs())
        return ESP_FAIL;
    Snapshot snapshot;
    const auto err = snapshot.load();
    initialized = err == ESP_OK;
    return err;
}

esp_err_t nvs_flash_deinit() {
    std::lock_guard<std::mutex> lock(guard);
    if (!initialized)
        return ESP_ERR_NVS_NOT_INITIALIZED;
    reset_handles();
    return ESP_OK;
}

esp_err_t nvs_flash_erase() {
    std::lock_guard<std::mutex> lock(guard);
    if (!lfs_kv_fs() || lfs_kv_del(kStore) != LFS_KV_OK)
        return ESP_FAIL;
    reset_handles();
    return ESP_OK;
}

esp_err_t nvs_open(const char* ns, nvs_open_mode_t mode, nvs_handle_t* out) {
    if (!out || (mode != NVS_READWRITE && mode != NVS_READONLY))
        return ESP_ERR_INVALID_ARG;
    *out = 0;
    if (!name_ok(ns))
        return ESP_ERR_NVS_INVALID_NAME;
    std::lock_guard<std::mutex> lock(guard);
    if (!initialized)
        return ESP_ERR_NVS_NOT_INITIALIZED;
    Handle* slot = nullptr;
    for (auto& h : handles)
        if (!h.id) {
            slot = &h;
            break;
        }
    if (!slot)
        return ESP_ERR_NO_MEM;
    Snapshot snapshot;
    auto err = snapshot.load();
    if (err != ESP_OK)
        return err;
    if (!snapshot.find(ns, "")) {
        if (mode == NVS_READONLY)
            return ESP_ERR_NVS_NOT_FOUND;
        err = snapshot.put(ns, "", Namespace, nullptr, 0);
        if (err != ESP_OK)
            return err;
    }
    do {
        ++next_id;
    } while (!next_id || lookup(next_id));
    slot->id = *out = next_id;
    slot->writable = mode == NVS_READWRITE;
    std::memcpy(slot->ns, ns, std::strlen(ns) + 1);
    return ESP_OK;
}

void nvs_close(nvs_handle_t id) {
    std::lock_guard<std::mutex> lock(guard);
    if (auto* h = lookup(id))
        *h = {};
}

esp_err_t nvs_commit(nvs_handle_t id) {
    // Write-through: the SDK has already synced on close. No deferred errors.
    std::lock_guard<std::mutex> lock(guard);
    return lookup(id) ? ESP_OK : ESP_ERR_NVS_INVALID_HANDLE;
}

esp_err_t nvs_erase_key(nvs_handle_t id, const char* key) {
    return name_ok(key) ? erase(id, key) : ESP_ERR_NVS_INVALID_NAME;
}
esp_err_t nvs_erase_all(nvs_handle_t id) { return erase(id, nullptr); }
esp_err_t nvs_set_str(nvs_handle_t id, const char* key, const char* value) {
    if (!value)
        return ESP_ERR_INVALID_ARG;
    return write_value(id, key, String, value, bounded_length(value, 4000) + 1);
}
esp_err_t nvs_get_str(nvs_handle_t id, const char* key, char* out, size_t* length) {
    return read_value(id, key, String, out, length);
}
esp_err_t nvs_set_i32(nvs_handle_t id, const char* key, int32_t value) {
    return write_value(id, key, I32, &value, sizeof(value));
}
esp_err_t nvs_get_i32(nvs_handle_t id, const char* key, int32_t* value) {
    size_t length = sizeof(*value);
    return read_value(id, key, I32, value, &length);
}
esp_err_t nvs_set_u8(nvs_handle_t id, const char* key, uint8_t value) {
    return write_value(id, key, U8, &value, sizeof(value));
}
esp_err_t nvs_get_u8(nvs_handle_t id, const char* key, uint8_t* value) {
    size_t length = sizeof(*value);
    return read_value(id, key, U8, value, &length);
}
