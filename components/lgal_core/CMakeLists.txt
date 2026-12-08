# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# The flags of the language picker are part of the shared web design in the brand
# repository (web/ is GPL-3.0-or-later). The device repository has it as Git
# submodule brand/; another place: set LGAL_BRAND_DIR before project() or with
# idf.py -DLGAL_BRAND_DIR=<path>.
if(NOT DEFINED LGAL_BRAND_DIR)
    idf_build_get_property(project_dir PROJECT_DIR)
    set(LGAL_BRAND_DIR "${project_dir}/brand")
endif()
set(flags_js "${LGAL_BRAND_DIR}/web/flags.js")
# the early requirements pass does not see the device's variables: check only in the build
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT EXISTS "${flags_js}")
    message(FATAL_ERROR "${LGAL_BRAND_DIR} is empty: run 'git submodule update --init' (or clone with --recursive)")
endif()

idf_component_register(
    SRCS
        "src/led.cpp"
        "src/button.cpp"
        "src/device.cpp"
        "src/device_name.cpp"
        "src/settings.cpp"
        "src/logbuf.cpp"
        "src/net.cpp"
        "src/http.cpp"
        "src/sysapi.cpp"
        "src/ota.cpp"
        "src/ota_manifest.cpp"
        "src/ota_image.cpp"
        "src/json.cpp"
        "src/json_reader.cpp"
        "src/sha256.cpp"
        "src/entropy.cpp"
        "src/events.cpp"
        "src/auth_core.cpp"
        "src/auth.cpp"
        "src/net_config.cpp"
        "src/mqtt_config.cpp"
        "src/mqtt.cpp"
        "src/netapi.cpp"
        "src/dns_reply.cpp"
        "src/captive.cpp"
        "src/setup.cpp"
        "src/ws_core.cpp"
        "src/ws.cpp"
        "src/timesync.cpp"
    INCLUDE_DIRS "include"
    EMBED_TXTFILES "www/recovery.html" "www/i18n.js" "${flags_js}" "www/login.html" "www/setup.html"
    REQUIRES
        bootloader_support
        esp_bootloader_format
        esp_driver_gpio
        esp_driver_ledc
        esp_driver_spi
        esp_eth
        esp_netif
        esp_event
        esp_wifi
        esp_http_server
        esp_http_client
        esp_app_format
        app_update
        esp_partition
        espcoredump
        nvs_flash
        mbedtls
        esp-tls
        mqtt
        esp_timer
        spi_flash
        log
        lwip
)

# Board descriptor in the image (lgal/ota_image.h): keep it although nothing
# references it
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u lgal_board_desc")
