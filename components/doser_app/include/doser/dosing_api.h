// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// REST API of the dosing engine (M2). Amounts in ml (decimal), all require login.
//
//   GET  /api/v1/pumps                        status + settings of all pumps
//   POST /api/v1/pumps/dose       ?pump=1..5&ml=1.5[&tier=0..2][&lock=queue|override]
//                                 409 collision_lock with "retry_at" (UTC),
//                                 "retry_local" (null = other pump still
//                                 running), "pump" (holding the lock) and "ask"
//                                 (policy "ask": repeat with lock=queue to wait or
//                                 lock=override to dose anyway; lock= is refused
//                                 with any other policy), or 202 "queued" if the
//                                 lock policy is "queue" (see schedule_api.h)
//   POST /api/v1/pumps/stop       ?pump=1..5          (also drops a queued dose)
//   POST /api/v1/pumps/prime      ?pump=&action=start|beat|stop
//                                 at the pump's speed, as draining and calibration: a tier is refused
//   POST /api/v1/pumps/drain      ?pump=&action=start|beat|stop
//                                 empty the tube: runs backwards into the container;
//                                 "tube":{"empty":true} afterwards until filled
//                                 (prime) or a calibration run
//   POST /api/v1/pumps/calibrate  ?pump=&action=start[&ml=20]
//                                 ?pump=&action=apply&measured_ml=19.6
//                                 ?pump=&action=cancel
//   POST /api/v1/pumps/settings   ?pump=&name=&mode=auto|manual_only|disabled&tier=
//                                 &daily_limit_ml=&retract_rev=0.25|off|global
//                                 &direction=cw|ccw&warn_days=0..60&low_days=0..60
//                                 &on_empty=continue|pause&remind_months=0..24
//                                 (thresholds: 0 = engineering default, alarm <= warning;
//                                 on_empty: dose on or pause when the container is empty by calculation;
//                                 remind_months: calibration reminder, 0 = off;
//                                 retraction: off from the factory, 0 = off, global = engineering value;
//                                 direction seen from the front, cw = factory setting, 409 pump_busy
//                                 while the pump runs)
//   POST /api/v1/pumps/container  ?pump=&remaining_ml=&capacity_ml=
//   POST /api/v1/pumps/tube       ?pump=&hours=0  (0 = new tube: fill, then calibrate)
//   GET  /api/v1/engineering/dosing           service values
//   POST /api/v1/engineering/dosing ?retract_rev=&calib_ml=&tier1_rpm=&tier2_rpm=&tier3_rpm=
//                                 &prime_max_s=&prime_heartbeat_ms=&min_dose_ml=&tube_life_h=
//                                 &limit_mode=calendar_day|rolling_24h
//                                 &warn_days=0..60&low_days=0..warn_days (days of supply, 0 = off)
//
// The engineering endpoints need the unlocked engineering area (auth.h, spec 11.1).
//
// WebSocket /api/v1/ws (lgal/ws.h):
//   status push      "pumps":[{"pump","activity","phase","trigger"?,"target_ml"?,
//                    "done_ml"?,"rpm"?,"prime_s"?,"remaining_ml","percent"?,
//                    "since_empty_ml","since_empty_doses","used_today_ml","last"?}]
//   {"type":"prime"|"drain","pump":1..5,"action":"start|beat|stop"}
//                    hold-to-run priming or draining (dead man): beat every
//                    ~150 ms; a missing beat or a closed connection stops the pump

#include "esp_err.h"
#include "esp_http_server.h"

namespace doser::dosing_api {

esp_err_t register_handlers(httpd_handle_t server);

// 409 speed_too_high (dose::speeds_ok) with "pump" and "max_rpm", the highest speed of that pump
// (0-based) with so many steps per revolution
esp_err_t send_speed_too_high(httpd_req_t* req, int pump, uint32_t steps_per_rev);

}  // namespace doser::dosing_api
