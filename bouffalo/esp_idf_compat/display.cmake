# Opt-in LVGL 9 port. Applications supply a synchronous RGB565 panel backend.
function(esp_compat_attach_display target)
    if(NOT CONFIG_LVGL9 OR NOT CONFIG_PSRAM)
        message(FATAL_ERROR "The BL616CL display port needs LVGL 9 and PSRAM")
    endif()
    set(port "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src/display")
    target_sources(${target} PRIVATE "${port}/panel.c" "${port}/lvgl_port.c")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/include/display")
endfunction()
