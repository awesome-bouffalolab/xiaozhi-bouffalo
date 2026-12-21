#include <FreeRTOS.h>
#include <stdlib.h>
#include <string.h>
#include <task.h>
#include "bflb_boot2.h"
#include "esp_ota_ops.h"

#ifndef BL_APP_VERSION
#error Define BL_APP_VERSION for the application consuming esp_app_get_description
#endif
#ifndef BL_APP_NAME
#error Define BL_APP_NAME for the application consuming esp_app_get_description
#endif

static const esp_app_desc_t descriptor = {
    .version = BL_APP_VERSION,
    .project_name = BL_APP_NAME,
    .time = __TIME__,
    .date = __DATE__,
    .idf_ver = "Bouffalo SDK / IDF compat",
};

const esp_app_desc_t* esp_app_get_description(void) { return &descriptor; }

// Read-only projection of the active boot2 table. Do not expose backup extents
// as writable ESP OTA slots. Labels and addresses refer to the actual board.
static esp_partition_t parts[PT_ENTRY_MAX];
static unsigned count;

static void load_table(void) {
    taskENTER_CRITICAL();
    const pt_table_stuff_config* table = bflb_boot2_get_pt_config();
    if (!count && table && table->pt_table.magicCode == BFLB_PT_MAGIC_CODE &&
        table->pt_table.entryCnt <= PT_ENTRY_MAX) {
        for (unsigned i = 0; i < table->pt_table.entryCnt; ++i) {
            const pt_table_entry_config* e = &table->pt_entries[i];
            if (e->active_index > 1 || !e->max_len[e->active_index])
                continue;
            esp_partition_t* p = &parts[count++];
            memcpy(p->label, e->name, sizeof(e->name));
            p->address = e->start_address[e->active_index];
            p->size = e->max_len[e->active_index];
            p->type =
                e->type == PT_ENTRY_FW_CPU0 ? ESP_PARTITION_TYPE_APP : ESP_PARTITION_TYPE_DATA;
            p->subtype = e->type;
        }
    }
    taskEXIT_CRITICAL();
}

struct bl_partition_iterator {
    unsigned index;
    esp_partition_type_t type;
    esp_partition_subtype_t subtype;
    char label[17];
};

static esp_partition_iterator_t match(esp_partition_iterator_t it) {
    while (it->index < count) {
        const esp_partition_t* p = &parts[it->index];
        if ((it->type == ESP_PARTITION_TYPE_ANY || it->type == p->type) &&
            (it->subtype == ESP_PARTITION_SUBTYPE_ANY || it->subtype == p->subtype) &&
            (!it->label[0] || strcmp(it->label, p->label) == 0))
            return it;
        ++it->index;
    }
    free(it);
    return NULL;
}

esp_partition_iterator_t esp_partition_find(esp_partition_type_t type,
                                            esp_partition_subtype_t subtype, const char* label) {
    if (label && (!*label || strlen(label) > 16))
        return NULL;
    load_table();
    esp_partition_iterator_t it = calloc(1, sizeof(*it));
    if (!it)
        return NULL;
    it->type = type;
    it->subtype = subtype;
    if (label)
        memcpy(it->label, label, strlen(label) + 1);
    return match(it);
}

const esp_partition_t* esp_partition_get(esp_partition_iterator_t it) {
    return it && it->index < count ? &parts[it->index] : NULL;
}
esp_partition_iterator_t esp_partition_next(esp_partition_iterator_t it) {
    if (!it)
        return NULL;
    ++it->index;
    return match(it);
}
void esp_partition_iterator_release(esp_partition_iterator_t it) { free(it); }

const esp_partition_t* esp_ota_get_running_partition(void) {
    load_table();
    for (unsigned i = 0; i < count; ++i)
        if (parts[i].type == ESP_PARTITION_TYPE_APP && strcmp(parts[i].label, "FW") == 0)
            return &parts[i];
    return NULL;
}

const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t* start) {
    (void)start;
    return NULL;
}
esp_err_t esp_ota_get_state_partition(const esp_partition_t* p, esp_ota_img_states_t* state) {
    (void)p;
    (void)state;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t esp_ota_begin(const esp_partition_t* p, size_t size, esp_ota_handle_t* handle) {
    (void)p;
    (void)size;
    (void)handle;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_ota_write(esp_ota_handle_t handle, const void* data, size_t size) {
    (void)handle;
    (void)data;
    (void)size;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_ota_abort(esp_ota_handle_t handle) {
    (void)handle;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_ota_end(esp_ota_handle_t handle) {
    (void)handle;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t esp_ota_set_boot_partition(const esp_partition_t* p) {
    (void)p;
    return ESP_ERR_NOT_SUPPORTED;
}
