function(esp_compat_attach_provision target)
    target_compile_definitions(${target} PRIVATE BL_ESP_PROVISION=1)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include/provision")
    target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/http/server.cc"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/wifi/captive_dns.c")

    # The SDK's DHCP server always defines DHCP_DNS_SERVER_IP. Without this
    # optional SDK build setting it advertises 0.0.0.0 instead of the original
    # esp-wifi-connect portal address. Configure the existing library; do not
    # patch SDK sources or add another DHCP server.
    if(NOT TARGET liblwip)
        message(FATAL_ERROR "Provisioning requires the target's liblwip")
    endif()
    target_compile_definitions(liblwip PRIVATE CONFIG_DHCPD_DNS_SERVER_IP=\"192.168.4.1\")
endfunction()
