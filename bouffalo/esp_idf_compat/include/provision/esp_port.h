#pragma once
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_wifi.h>
#include <esp_mac.h>
#include <nvs.h>
extern "C" void esp_restart(void);
inline esp_err_t nvs_get_i8(nvs_handle_t h, const char *key, int8_t *v){
 return nvs_get_u8(h,key,reinterpret_cast<uint8_t*>(v));
}
inline esp_err_t nvs_set_i8(nvs_handle_t h,const char *key,int8_t v){
 return nvs_set_u8(h,key,static_cast<uint8_t>(v));
}
#ifndef BIT0
#define BIT0 (1U << 0)
#define BIT1 (1U << 1)
#define BIT2 (1U << 2)
#define BIT3 (1U << 3)
#endif
// SDK station transitions run on the caller's stack.
#undef xTaskCreate
#define xTaskCreate(fn,name,n,arg,pri,out) bl_esp_task_create(fn,name,std::max<uint32_t>(n,12288),arg,pri,out)

#define bzero(p,n) memset(p,0,n)
#ifndef MACSTR
#define MACSTR "%02x:%02x:%02x:%02x:%02x:%02x"
#define MAC2STR(m) (m)[0],(m)[1],(m)[2],(m)[3],(m)[4],(m)[5]
#endif
