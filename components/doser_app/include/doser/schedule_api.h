// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// REST API of the scheduler (M3). Amounts in ml (decimal), times "HH:MM"
// local wall-clock, dates "YYYY-MM-DD". Instants come as UTC seconds plus
// the device-local "YYYY-MM-DD HH:MM" (e.g. "at" + "local", "since" +
// "since_local"), because the browser may be in another time zone.
// All require login.
//
//   GET  /api/v1/pumps/schedule ?pump=1..5      schedule, grid_min, today's slots
//   PUT  /api/v1/pumps/schedule ?pump=1..5      JSON body, see below
//   POST /api/v1/pumps/boost    ?pump=&ml=30&days=3 (or &doses=13)
//                               ?pump=&action=stop
//   GET  /api/v1/schedule/status                next slot, delay, queue, boost
//                                               and forecast of all pumps
//   GET  /api/v1/schedule/locks
//   PUT  /api/v1/schedule/locks                 JSON body, see below
//   GET  /api/v1/engineering/scheduler          time grid and longest delay (engineering area)
//   POST /api/v1/engineering/scheduler ?grid_min=5&max_delay_min=30
//
// Schedule body: exactly one plan per pump (unknown members are ignored, so
// a GET result can be sent back after editing):
//   {"kind": "spread", "start": "08:00", "end": "20:00",
//    "count": 12, "ml": 24, "days": {"mode": "daily"},
//    "power_loss": "skip_missed" | "catch_up_window", "catch_up_min": 60}
//   {"kind": "times", "times": [{"time": "08:00", "ml": 2.5}, {"time": "20:00", "ml": 3}],
//    "days": {"mode": "weekdays", "weekdays": ["mon", "wed", "fri"]}}
//   {"kind": "none"}                                     no schedule
//   "spread": "ml" is the total per day, split over "count" doses ("end"
//   only needed for count > 1). "times": up to 24 entries, each with its own
//   amount (sorted when saved). "days" defaults to daily (or
//   {"mode": "interval", "every": 2, "anchor": "2026-11-06"}), "anchor" to
//   today. Whether the plan runs is the pump's mode (auto / manual_only).
//
// Locks body: {"manual": "reject" | "queue" | "ask",
//              "rules": [{"pumps": [1, 2], "gap_min": 5}]}
//
// Errors: 400 with "field" for a member that cannot be read. Every save checks all plans together;
// what does not fit is named by "pump" (which may be another one than the saved plan's), "entry" for
// a single time (1-based), "rule" for a lock rule and "grid_min", the grid it was checked with; 409
// "conflict" lists the colliding slots in "conflicts", 409 "exceeds_daily_limit" names the pump. A
// new grid or minimum dose that the saved plans do not fit is refused with 409 and the same members.

#include "doser/scheduler.h"
#include "esp_err.h"
#include "esp_http_server.h"

namespace doser::schedule_api {

esp_err_t register_handlers(httpd_handle_t server);
// 409 with what r names: right on its own, but the plans do not fit it
esp_err_t send_misfit(httpd_req_t* req, const scheduler::SaveResult& r, const char* message);

}  // namespace doser::schedule_api
