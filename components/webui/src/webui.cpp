// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "webui/webui.h"

#include "lgal/sysapi.h"
#include "lgal/webfiles.h"

extern const char core_i18n_js_start[] asm("_binary_core_i18n_js_start");

namespace webui {

esp_err_t register_handlers(httpd_handle_t server) {
    lgal::sysapi::add_i18n(core_i18n_js_start);  // EMBED_TXTFILES ends it with a 0
    return lgal::webfiles::register_handlers(server);
}

}  // namespace webui
