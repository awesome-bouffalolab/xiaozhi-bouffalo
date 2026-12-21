# Attach only to the consumer. SDK internals keep native FreeRTOS stack units.
set(ESP_COMPAT_ROOT "${CMAKE_CURRENT_LIST_DIR}")
function(esp_compat_attach target)
    if(NOT CHIP STREQUAL "bl616cl" OR NOT CONFIG_SYSINIT OR NOT CONFIG_FREERTOS
       OR NOT CONFIG_POSIX OR NOT CONFIG_LITTLEFS_KV_EASYFLASH)
        message(FATAL_ERROR "Need BL616CL, SYSINIT, FreeRTOS, POSIX and LittleFS KV")
    endif()
    target_include_directories(${target} PRIVATE "${ESP_COMPAT_ROOT}/include")
    target_sources(${target} PRIVATE
        "${ESP_COMPAT_ROOT}/src/errors.c"
        "${ESP_COMPAT_ROOT}/src/cxx_guard.c"
        "${ESP_COMPAT_ROOT}/src/nvs.cc"
        "${ESP_COMPAT_ROOT}/src/timer/esp_timer.c"
        "${ESP_COMPAT_ROOT}/src/timer/timer_platform.c")
    set_target_properties(${target} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
    target_compile_definitions(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:_GLIBCXX_GTHREAD_USE_WEAK=0>)
    target_link_options(${CMAKE_PROJECT_NAME}.elf PRIVATE
        -Wl,--wrap=__cxa_guard_acquire -Wl,--wrap=__cxa_guard_release -Wl,--wrap=__cxa_guard_abort)
endfunction()
