# Presentation-time helper; does not change time(), mbedTLS or system UTC.
function(esp_compat_attach_localtime target)
    target_sources(${target} PRIVATE "${ESP_COMPAT_ROOT}/src/time/localtime_compat.c")
    target_include_directories(${target} PRIVATE "${ESP_COMPAT_ROOT}/include")
    target_link_options(${CMAKE_PROJECT_NAME}.elf PRIVATE -Wl,--wrap=localtime)
endfunction()
