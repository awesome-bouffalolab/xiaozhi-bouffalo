#include "esp_event.h"

#include "FreeRTOS.h"
#include "event_internal.h"
#include "semphr.h"
#include "task.h"

enum { MAX_HANDLERS = 16 };
typedef struct {
    esp_event_base_t base;
    int32_t id;
    esp_event_handler_t fn;
    void* arg;
    uintptr_t cookie;
} handler_entry_t;

static StaticTask_t event_tcb;
#ifdef BL_ESP_PROVISION
static StackType_t event_stack[16384/sizeof(StackType_t)] __attribute__((section(".psram_noinit.wifi"),aligned(16)));
#else
static StackType_t event_stack[4096 / sizeof(StackType_t)] __attribute__((aligned(16)));
#endif
static TaskHandle_t event_task;
static StaticSemaphore_t handler_mutex;
static SemaphoreHandle_t handler_lock;
static handler_entry_t handlers[MAX_HANDLERS];
static size_t count;
static bool dispatching;
static uintptr_t sequence;

static void event_worker(void* arg) {
    (void)arg;
    for (;;) {
        uint32_t signals;
        if (xTaskNotifyWait(0, UINT32_MAX, &signals, portMAX_DELAY) == pdTRUE)
            bl_esp_wifi_process(signals);
    }
}

esp_err_t esp_event_loop_create_default(void) {
    // The SDK's async event loop is already running. This is a separate app
    // task below WL80211's priority-20 link and DHCP management tasks.
    vTaskSuspendAll();
    if (event_task) {
        xTaskResumeAll();
        return ESP_ERR_INVALID_STATE;
    }
    handler_lock = xSemaphoreCreateRecursiveMutexStatic(&handler_mutex);
    if (handler_lock)
        event_task =
            xTaskCreateStatic(event_worker, "esp_event", sizeof(event_stack) / sizeof(StackType_t),
                              NULL, 10, event_stack, &event_tcb);
    xTaskResumeAll();
    return event_task ? ESP_OK : ESP_ERR_NO_MEM;
}

bool bl_esp_event_ready(void) { return event_task != NULL; }

bool bl_esp_event_notify(uint32_t signals) {
    // eSetBits never blocks, allocates, or drops an event because a queue is full.
    return event_task && xTaskNotify(event_task, signals, eSetBits) == pdPASS;
}

static void compact_handlers(void) {
    size_t next = 0;
    for (size_t i = 0; i < count; ++i) {
        if (handlers[i].fn)
            handlers[next++] = handlers[i];
    }
    count = next;
}

static esp_err_t update_handler(esp_event_base_t base, int32_t id, esp_event_handler_t handler,
                                void* arg, bool remove) {
    if (!handler || (!base && id != ESP_EVENT_ANY_ID))
        return ESP_ERR_INVALID_ARG;
    if (!event_task || xSemaphoreTakeRecursive(handler_lock, portMAX_DELAY) != pdTRUE)
        return ESP_ERR_INVALID_STATE;

    size_t i = 0;
    while (i < count &&
           (handlers[i].cookie || handlers[i].base != base || handlers[i].id != id || handlers[i].fn != handler))
        ++i;

    esp_err_t result = ESP_OK;
    if (remove) {
        if (i < count) {
            handlers[i].fn = NULL;
            if (!dispatching)
                compact_handlers();
        }
    } else if (i < count) {
        handlers[i].arg = arg;
    } else if (count == MAX_HANDLERS) {
        result = ESP_ERR_NO_MEM;
    } else {
        handlers[count++] = (handler_entry_t){base, id, handler, arg, 0};
    }
    xSemaphoreGiveRecursive(handler_lock);
    return result;
}

esp_err_t esp_event_handler_register(esp_event_base_t base, int32_t id, esp_event_handler_t handler,
                                     void* arg) {
    return update_handler(base, id, handler, arg, false);
}

esp_err_t esp_event_handler_unregister(esp_event_base_t base, int32_t id,
                                       esp_event_handler_t handler) {
    return update_handler(base, id, handler, NULL, true);
}

void bl_esp_event_dispatch(esp_event_base_t base, int32_t id, void* data) {
    // Match ESP's callback lifetime: another task cannot free the argument via
    // unregister while a handler runs. The handler itself may unregister or add
    // a handler; additions are first considered at the next dispatch.
    xSemaphoreTakeRecursive(handler_lock, portMAX_DELAY);
    dispatching = true;
    const size_t end = count;
    for (size_t i = 0; i < end; ++i) {
        const handler_entry_t* h = &handlers[i];
        if (h->fn && (!h->base || h->base == base) && (h->id == ESP_EVENT_ANY_ID || h->id == id))
            h->fn(h->arg, base, id, data);
    }
    dispatching = false;
    compact_handlers();
    xSemaphoreGiveRecursive(handler_lock);
}

esp_err_t esp_event_handler_instance_register(esp_event_base_t base, int32_t id, esp_event_handler_t handler, void* arg, esp_event_handler_instance_t* out) {
    if (!handler || (!base && id != ESP_EVENT_ANY_ID)) return ESP_ERR_INVALID_ARG;
    if (!event_task || xSemaphoreTakeRecursive(handler_lock, portMAX_DELAY)!=pdTRUE) return ESP_ERR_INVALID_STATE;
    esp_err_t rc=ESP_ERR_NO_MEM;
    if(count<MAX_HANDLERS){
        if(!++sequence) ++sequence;
        handlers[count++]=(handler_entry_t){base,id,handler,arg,sequence};
        if(out)*out=(void*)sequence;
        rc=ESP_OK;
    }
    xSemaphoreGiveRecursive(handler_lock);
    return rc;
}
esp_err_t esp_event_handler_instance_unregister(esp_event_base_t base, int32_t id, esp_event_handler_instance_t token) {
    if(!token)return ESP_ERR_INVALID_ARG;
    if(!event_task||xSemaphoreTakeRecursive(handler_lock,portMAX_DELAY)!=pdTRUE)return ESP_ERR_INVALID_STATE;
    for (size_t i=0;i<count;++i){
        if(handlers[i].cookie==(uintptr_t)token&&handlers[i].base==base&&handlers[i].id==id){
            handlers[i].fn=NULL;
            if(!dispatching)compact_handlers();
            break;
        }
    }
    xSemaphoreGiveRecursive(handler_lock);
    return ESP_OK;
}
