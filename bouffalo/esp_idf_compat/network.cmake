# Optional components. Never enable networking in a stage-1 consumer implicitly.
function(esp_compat_attach_network target)
    if(NOT CONFIG_WIFI OR NOT CONFIG_WL80211 OR NOT CONFIG_HTTP OR NOT CONFIG_MBEDTLS
       OR NOT CONFIG_MBEDTLS_HAVE_TIME_DATE OR NOT CONFIG_MM_ENABLE_MIN_FREE_TRACKING)
        message(FATAL_ERROR "Network compatibility needs WL80211, HTTP parser, verified TLS and heap statistics")
    endif()
    set(src "${ESP_COMPAT_ROOT}/src")
    target_sources(${target} PRIVATE
        "${src}/system/system.c" "${src}/system/partition.c"
        "${src}/wifi/esp_event.c" "${src}/wifi/esp_wifi.c"
        "${src}/tls/net_io.c" "${src}/tls/bl_net_time.c" "${src}/tls/esp_tls.c"
        "${src}/http/esp_http_client.cc")
    set_target_properties(${target} PROPERTIES CXX_STANDARD 23 CXX_STANDARD_REQUIRED YES)
endfunction()
