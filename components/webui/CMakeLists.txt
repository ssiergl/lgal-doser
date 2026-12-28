# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# www/ is packed into the firmware and served by lgal_core (CONFIG_LGAL_WEB_UI_DIR)
idf_component_register(
    SRCS "src/webui.cpp"
    INCLUDE_DIRS "include"
    REQUIRES lgal_core esp_http_server
    # the doser's texts on the pages of lgal_core (lgal::sysapi::add_i18n)
    EMBED_TXTFILES "core_i18n.js"
)
