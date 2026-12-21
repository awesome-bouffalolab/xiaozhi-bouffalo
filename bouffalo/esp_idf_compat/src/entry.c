// The SDK starts the scheduler and runs C++ constructors before main.
// Return from main so SYSINIT can finish its remaining application hooks.
#include <freertos/task.h>
#include <stdio.h>
#include <stdlib.h>

extern void app_main(void);

#ifndef ESP_COMPAT_MAIN_STACK_BYTES
#define ESP_COMPAT_MAIN_STACK_BYTES 12288
#endif

static void app_task(void* arg) {
    (void)arg;
    app_main();
    vTaskDelete(NULL);
}

int main(void) {
    if (xTaskCreate(app_task, "app_main", ESP_COMPAT_MAIN_STACK_BYTES, NULL, 5, NULL) != pdPASS) {
        printf("app_main task creation failed\r\n");
        abort();
    }
    return 0;
}
