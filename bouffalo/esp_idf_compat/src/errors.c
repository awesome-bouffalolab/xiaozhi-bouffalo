#include <stdio.h>
#include <stdlib.h>
#include "esp_err.h"

const char* esp_err_to_name(esp_err_t error) {
    switch (error) {
        case ESP_OK:
            return "ESP_OK";
        case ESP_FAIL:
            return "ESP_FAIL";
        case ESP_ERR_NO_MEM:
            return "ESP_ERR_NO_MEM";
        case ESP_ERR_INVALID_ARG:
            return "ESP_ERR_INVALID_ARG";
        case ESP_ERR_INVALID_STATE:
            return "ESP_ERR_INVALID_STATE";
        case ESP_ERR_INVALID_SIZE:
            return "ESP_ERR_INVALID_SIZE";
        case ESP_ERR_NOT_FOUND:
            return "ESP_ERR_NOT_FOUND";
        case ESP_ERR_NOT_SUPPORTED:
            return "ESP_ERR_NOT_SUPPORTED";
        case ESP_ERR_TIMEOUT:
            return "ESP_ERR_TIMEOUT";
        case ESP_ERR_INVALID_RESPONSE:
            return "ESP_ERR_INVALID_RESPONSE";
        case ESP_ERR_INVALID_CRC:
            return "ESP_ERR_INVALID_CRC";
        case ESP_ERR_INVALID_VERSION:
            return "ESP_ERR_INVALID_VERSION";
        case ESP_ERR_INVALID_MAC:
            return "ESP_ERR_INVALID_MAC";
        case ESP_ERR_NVS_NOT_INITIALIZED:
            return "ESP_ERR_NVS_NOT_INITIALIZED";
        case ESP_ERR_NVS_NOT_FOUND:
            return "ESP_ERR_NVS_NOT_FOUND";
        case ESP_ERR_NVS_TYPE_MISMATCH:
            return "ESP_ERR_NVS_TYPE_MISMATCH";
        case ESP_ERR_NVS_READ_ONLY:
            return "ESP_ERR_NVS_READ_ONLY";
        case ESP_ERR_NVS_NOT_ENOUGH_SPACE:
            return "ESP_ERR_NVS_NOT_ENOUGH_SPACE";
        case ESP_ERR_NVS_INVALID_NAME:
            return "ESP_ERR_NVS_INVALID_NAME";
        case ESP_ERR_NVS_INVALID_HANDLE:
            return "ESP_ERR_NVS_INVALID_HANDLE";
        case ESP_ERR_NVS_INVALID_LENGTH:
            return "ESP_ERR_NVS_INVALID_LENGTH";
        case ESP_ERR_NVS_NO_FREE_PAGES:
            return "ESP_ERR_NVS_NO_FREE_PAGES";
        case ESP_ERR_NVS_VALUE_TOO_LONG:
            return "ESP_ERR_NVS_VALUE_TOO_LONG";
        case ESP_ERR_NVS_NEW_VERSION_FOUND:
            return "ESP_ERR_NVS_NEW_VERSION_FOUND";
        default:
            return "UNKNOWN ERROR";
    }
}

void bl_esp_check_failed(esp_err_t error, const char* file, int line, const char* expr) {
    printf("ESP_ERROR_CHECK: %s (0x%x) at %s:%d: %s\r\n", esp_err_to_name(error), (unsigned)error,
           file, line, expr);
    abort();
}
