// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Hardware diagnostics (engineering menu, spec 11.2 C/D). All endpoints
// need the unlocked engineering area (auth.h).
//
//   GET  /api/v1/hw/status             board, fitting, drivers, pumps, RTC, EEPROM, UART
//   POST /api/v1/hw/channels           ?pumps=1,2,3,4  fitted pumps, in effect after a restart
//   POST /api/v1/hw/pump/run           ?pump=1..5&steps=±N&sps=N[&force=1] (ramp of the configuration;
//                                      at most 300 revolutions, "max_steps" of the status)
//   POST /api/v1/hw/pump/stop          ?pump=1..5[&mode=soft|hard]
//   POST /api/v1/hw/pump/config        ?pump=&run_ma=&hold_ma=&microsteps=&full_steps=&invert=&accel=&vstart=
//   GET  /api/v1/hw/tmc                ?pump=1..5  raw registers
//   POST /api/v1/hw/rtc/aging          ?offset=-128..127, only without a time server (with one the
//                                      clock is trimmed automatically, lgal/rtc_trim.h)
//   POST /api/v1/hw/eeprom/test
//
// Raw stepper test: bypasses container, schedule and log completely.

#include "esp_err.h"
#include "esp_http_server.h"

namespace doser::hwtest {

esp_err_t register_handlers(httpd_handle_t server);

}  // namespace doser::hwtest
