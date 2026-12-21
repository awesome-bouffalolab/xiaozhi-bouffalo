# Component-level adapters for ESP audio codecs/effects. No application headers.
function(esp_compat_attach_audio target)
    if(NOT CONFIG_MULTIMEDIA OR NOT CONFIG_OPUS OR NOT CONFIG_SPEEXDSP)
        message(FATAL_ERROR "Enable MULTIMEDIA, OPUS and SPEEXDSP for audio components")
    endif()
    target_sources(${target} PRIVATE
        "${ESP_COMPAT_ROOT}/src/opus/esp_opus.c"
        "${ESP_COMPAT_ROOT}/src/rate/esp_ae_rate_cvt.c")
endfunction()

function(esp_compat_attach_i2s target)
    if(NOT CHIP STREQUAL "bl616cl" OR NOT CONFIG_FREERTOS)
        message(FATAL_ERROR "I2S0 DMA backend requires BL616CL and FreeRTOS")
    endif()
    target_sources(${target} PRIVATE "${ESP_COMPAT_ROOT}/src/i2s/i2s_std.c")
endfunction()
