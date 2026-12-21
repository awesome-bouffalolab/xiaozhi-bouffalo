cmake_minimum_required(VERSION 3.19)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(bouffalo_sdk REQUIRED HINTS $ENV{BL_SDK_BASE})
get_filename_component(here "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
get_filename_component(upstream "${CMAKE_CURRENT_LIST_DIR}/../../main" ABSOLUTE)
get_filename_component(compat "${CMAKE_CURRENT_LIST_DIR}/../esp_idf_compat" ABSOLUTE)
sdk_set_main_file("${compat}/src/entry.c")
project(xiaozhi_app)
if(NOT CHIP STREQUAL "bl616cl" OR NOT CONFIG_BSP_LCD OR NOT CONFIG_LVGL9 OR NOT CONFIG_PSRAM)
    message(FATAL_ERROR "U10 needs BL616CL, BSP_LCD, LVGL9 and PSRAM")
endif()
sdk_add_include_directories(${here})
include("${here}/wl80211_compat.cmake")
include("${compat}/compat.cmake")
include("${compat}/network.cmake")
include("${compat}/audio.cmake")
include("${compat}/local_time.cmake")
esp_compat_attach(app)
esp_compat_attach_network(app)
esp_compat_attach_audio(app)
esp_compat_attach_i2s(app)
include("${compat}/display.cmake")
esp_compat_attach_display(app)
esp_compat_attach_localtime(app)
target_compile_definitions(libutils PRIVATE CJSON_NESTING_LIMIT=16)
target_include_directories(${CMAKE_PROJECT_NAME}.elf PRIVATE "${compat}/include")
target_compile_definitions(${CMAKE_PROJECT_NAME}.elf PRIVATE ESP_COMPAT_MAIN_STACK_BYTES=24576)
target_link_options(${CMAKE_PROJECT_NAME}.elf PRIVATE
    -Wl,--wrap=_ZNSt6chrono3_V212steady_clock3nowEv
    -Wl,--require-defined=pthread_cond_wait,--require-defined=pthread_cond_broadcast,--require-defined=pthread_cond_destroy)

set(audio "${upstream}/audio")
set(protocols "${upstream}/protocols")
set(ui "${upstream}/display")
set(gui "${ui}/lvgl_display")
set(fonts "${here}/display/xiaozhi-fonts")
set(wifi "${here}/vendor/esp-wifi-connect")

# Search order: upstream headers win over the small platform shims. The
# network wrapper must precede the raw wire transport for <web_socket.h>.
target_include_directories(app BEFORE PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:${upstream}>"
    "$<$<COMPILE_LANGUAGE:CXX>:${ui}>"
    "$<$<COMPILE_LANGUAGE:CXX>:${gui}>"
    "$<$<COMPILE_LANGUAGE:CXX>:${here}>"
    "$<$<COMPILE_LANGUAGE:CXX>:${here}/display>"
    "$<$<COMPILE_LANGUAGE:CXX>:${here}/board>"
    "$<$<COMPILE_LANGUAGE:CXX>:${here}/network>"
    "$<$<COMPILE_LANGUAGE:CXX>:${here}/profile>"
    "$<$<COMPILE_LANGUAGE:CXX>:${here}/transport>"
    "$<$<COMPILE_LANGUAGE:CXX>:${here}/transport/include>"
    "$<$<COMPILE_LANGUAGE:CXX>:${upstream}/boards/common>"
    "$<$<COMPILE_LANGUAGE:CXX>:${audio}/demuxer>"
    "$<$<COMPILE_LANGUAGE:CXX>:${audio}>"
    "$<$<COMPILE_LANGUAGE:CXX>:${protocols}>")
target_compile_options(app PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    "$<$<COMPILE_LANGUAGE:CXX>:-include${here}/profile/audio_only.h>")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${upstream}/../CMakeLists.txt")
file(STRINGS "${upstream}/../CMakeLists.txt" version_line REGEX "^set\\(PROJECT_VER ")
if(NOT version_line MATCHES "\"([0-9]+[.][0-9]+[.][0-9]+)\"")
    message(FATAL_ERROR "Unknown upstream PROJECT_VER")
endif()
target_compile_definitions(app PRIVATE BL_APP_VERSION="${CMAKE_MATCH_1}" BL_APP_NAME="${CMAKE_PROJECT_NAME}"
    BOARD_NAME="bl616cldk" CONFIG_IDF_TARGET="bl616cl" BL_BOARD_DISPLAY=1 HAVE_LVGL=1 LV_GIF_CACHE_DECODE_DATA=0 CONFIG_USE_SERVER_AEC=0
    CONFIG_IDF_TARGET_ESP32S3=0 CONFIG_IDF_TARGET_ESP32P4=0 CONFIG_IDF_TARGET_ESP32S31=0
    CONFIG_XIAOZHI_NETWORK_ETHERNET=0 CONFIG_FREERTOS_NUMBER_OF_CORES=1
    CONFIG_OTA_URL="https://api.tenclass.net/xiaozhi/ota/" CONFIG_USE_DEVICE_AEC=0
    CONFIG_USE_AUDIO_DEBUGGER=0 CONFIG_USE_AUDIO_PROCESSOR=0 CONFIG_USE_ESP_WAKE_WORD=0
    CONFIG_WAKE_WORD_MODEL_ID="" CONFIG_WAKE_WORD_DISPLAY_NAME="" CONFIG_SEND_WAKE_WORD_DATA=0
    CONFIG_RECEIVE_CUSTOM_MESSAGE=0)

# The application, protocol, MCP tools and MCP server are upstream sources.
set(core "${upstream}/settings.cc" "${upstream}/boards/common/board.cc" "${upstream}/system_info.cc"
    "${upstream}/ota.cc" "${protocols}/protocol.cc" "${protocols}/websocket_protocol.cc"
    "${upstream}/application.cc" "${upstream}/device_state_machine.cc"
    "${upstream}/notify/notify_player.cc" "${upstream}/mcp_server.cc" "${upstream}/mcp_tools.cc"
    "${protocols}/text_glyph_payload.cc")
target_sources(app PRIVATE ${core}
    "${audio}/audio_service.cc" "${audio}/audio_codec.cc"
    "${audio}/engines/lite_audio_engine.cc" "${audio}/demuxer/ogg_demuxer.cc")
set_source_files_properties(${core} PROPERTIES COMPILE_DEFINITIONS BL_ESP_LOG_LEVEL=0)
set_source_files_properties("${upstream}/application.cc" PROPERTIES
    COMPILE_OPTIONS "-include;${here}/profile/task_budget.h;-Wno-sign-compare")
set_source_files_properties(transport/web_socket.cc PROPERTIES
    COMPILE_OPTIONS "-include;${here}/profile/task_budget.h")
set_source_files_properties("${audio}/audio_service.cc" PROPERTIES COMPILE_DEFINITIONS BL_APP_AUDIO_TASK_BUDGET=1
    COMPILE_OPTIONS "-include;${here}/profile/audio_tasks.h;-Wno-sign-compare")
set_source_files_properties("${upstream}/ota.cc" PROPERTIES COMPILE_OPTIONS "-include;${here}/profile/ota_clock.h")
set_source_files_properties("${upstream}/system_info.cc" PROPERTIES COMPILE_OPTIONS "-Wno-sign-compare")
set_source_files_properties("${protocols}/protocol.cc" "${protocols}/websocket_protocol.cc"
    PROPERTIES COMPILE_OPTIONS "-include;memory")
set_source_files_properties("${protocols}/websocket_protocol.cc" "${upstream}/application.cc"
    PROPERTIES INCLUDE_DIRECTORIES "${here}/profile/byte_order")
include("${here}/language.cmake")

# Board and port sources. The MCP tool table is deliberately not replaced here:
# upstream mcp_tools.cc above owns all tool registration.
set(trust_bundle "$ENV{BL_SDK_BASE}/components/crypto/mbedtls/bl_crt_bundle/cacrt_all.pem")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${trust_bundle}")
file(READ "${trust_bundle}" ca_store)
foreach(root "DigiCert Global Root G2" "SSL.com TLS ECC Root CA 2022")
    string(FIND "${ca_store}" "\n${root}\n" pos)
    if(pos LESS 0)
        message(FATAL_ERROR "Missing required public root: ${root}")
    endif()
    string(SUBSTRING "${ca_store}" ${pos} -1 tail)
    string(REGEX MATCH "-----BEGIN CERTIFICATE-----[^-]+-----END CERTIFICATE-----" pem "${tail}")
    if(NOT pem)
        message(FATAL_ERROR "Cannot parse ${root}")
    endif()
    string(APPEND roots "${pem}\n")
endforeach()
configure_file("${here}/transport/trust.cc.in" "${CMAKE_CURRENT_BINARY_DIR}/trust.cc" @ONLY)
target_sources(app PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/trust.cc"
    board/audio_port.cc board/standalone_board.cc board/backlight_port.cc board/bl616cl_codec.cc board/es8388_port.c
    profile/workers.cc profile/headless.cc profile/restart.c
    network/cloud.cc transport/http.cc transport/network_error.cc transport/web_socket.cc
    "${upstream}/main.cc")
# The transport owns the wire protocol. Interpose the board's typed frame checks
# before the upstream callback casts packet headers.
set_property(SOURCE transport/web_socket.cc APPEND PROPERTY COMPILE_DEFINITIONS WebSocket=WireSocket)
set_source_files_properties(transport/http.cc PROPERTIES COMPILE_OPTIONS "-include;${here}/network/web_socket.h")

# Full upstream UI, including the normal Display vtable.
set(display_sources "${ui}/display.cc" "${ui}/lcd_display.cc"
    "${gui}/lvgl_display.cc" "${gui}/lvgl_theme.cc" "${gui}/lvgl_image.cc"
    "${gui}/lvgl_font.cc" "${gui}/dynamic_glyph_cache.cc" "${gui}/emoji_collection.cc"
    "${gui}/gif/lvgl_gif.cc" "${gui}/gif/gifdec.c")
target_sources(app PRIVATE ${display_sources}
    "${here}/display/screen_hardware.c" "${here}/display/display_dbi_compat.c" "${here}/display/display_port.c"
    "${here}/display/board_display.cc" "${CMAKE_CURRENT_BINARY_DIR}/resources.c"
    "${fonts}/src/material_symbols.c" "${fonts}/src/noto_emoji.c" "${fonts}/src/cbin_font.c"
    "${fonts}/src/font_material_symbols_20_4.c" "${fonts}/src/font_material_symbols_30_4.c"
    "${fonts}/src/font_noto_emoji_30_4.c")
target_include_directories(app PRIVATE "${fonts}/include")
target_compile_definitions(app PRIVATE CONFIG_USE_DEFAULT_MESSAGE_STYLE=1
    CONFIG_USE_WECHAT_MESSAGE_STYLE=0 CONFIG_USE_MULTILINE_CHAT_MESSAGE=1
    CONFIG_LV_USE_SNAPSHOT=0 CONFIG_SOC_CPU_CORES_NUM=1
    CONFIG_SPIRAM=1 CONFIG_LV_USE_BUILTIN_MALLOC=1
    BUILTIN_TEXT_FONT=xiaozhi_font_22 BUILTIN_ICON_FONT=font_material_symbols_20_4)
set_source_files_properties(${display_sources} PROPERTIES COMPILE_DEFINITIONS BL_ESP_LOG_LEVEL=0
    COMPILE_OPTIONS "-Wno-sign-compare")
set_property(SOURCE "${gui}/lvgl_image.cc" APPEND PROPERTY COMPILE_OPTIONS
    "-include${compat}/include/display/bl_bsd.h")
target_link_options(${CMAKE_PROJECT_NAME}.elf PRIVATE -Wl,--wrap=lcd_dbi_transmit_cmd_para)

# Embed the original 128px Noto PNGs in flash. Their 32-bit headers must be aligned.
file(GLOB faces CONFIGURE_DEPENDS "${here}/display/emoji/*.png")
list(LENGTH faces count)
if(NOT count EQUAL 22)
    message(FATAL_ERROR "Incomplete xiaozhi-fonts emoji set")
endif()
set(data "")
set(table "")
foreach(face IN LISTS faces)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${face}")
    get_filename_component(name "${face}" NAME_WE)
    file(READ "${face}" png HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," png "${png}")
    string(APPEND data "alignas(4) static const uint8_t png_${name}[] = {${png}};\n")
    string(APPEND table "{\"${name}\", png_${name}, sizeof(png_${name})},\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/profile/faces.inc"
    CONTENT "${data}static const Face faces[] = {\n${table}};\n")

# Upstream Wi-Fi board plus the original 78/esp-wifi-connect sources.
set(wifi_src "${wifi}/wifi_manager.cc" "${wifi}/wifi_station.cc"
    "${wifi}/wifi_configuration_ap.cc" "${wifi}/ssid_manager.cc"
    "${wifi}/wifi_config_group.cc" "${wifi}/dns_server.cc"
    "${upstream}/boards/common/wifi_board.cc" "${upstream}/boards/common/portal_settings.cc")
target_sources(app PRIVATE ${wifi_src})
target_include_directories(app BEFORE PRIVATE "${wifi}/include")
target_compile_definitions(app PRIVATE BL_STANDALONE_WIFI=1 CONFIG_USE_HOTSPOT_WIFI_PROVISIONING=1
    BOARD_TYPE="bl616cl" BOARD_MANUFACTURER="Bouffalo Lab")
include("${compat}/provision.cmake")
esp_compat_attach_provision(app)
set_source_files_properties(${wifi_src} PROPERTIES COMPILE_DEFINITIONS BL_ESP_LOG_LEVEL=0
    COMPILE_OPTIONS "-Wno-sign-compare;-include${compat}/include/provision/esp_port.h")
set_property(SOURCE "${wifi}/dns_server.cc" APPEND PROPERTY COMPILE_OPTIONS "-include${compat}/include/provision/captive_dns.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${here}/resources.py"
    "${here}/display/fonts/xiaozhi_font_22.c" "${wifi}/assets/wifi_configuration.html"
    "${wifi}/assets/wifi_configuration_done.html" "${wifi}/assets/wifi_config_group.js")
find_program(port_python NAMES python.exe python REQUIRED)
execute_process(COMMAND "${port_python}" "${here}/resources.py" "${CMAKE_CURRENT_BINARY_DIR}/resources.c"
    COMMAND_ERROR_IS_FATAL ANY)
