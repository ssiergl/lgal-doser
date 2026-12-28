// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Web UI (M5): single page application embedded in the firmware image. The core packs and serves
// its files (lgal/webfiles.h): the pages of the doser from www/, the frame around them from
// components/lgal_core/www/. The maintenance page stays reachable at /recovery.

#include "esp_err.h"
#include "esp_http_server.h"

namespace webui {

esp_err_t register_handlers(httpd_handle_t server);

}  // namespace webui
