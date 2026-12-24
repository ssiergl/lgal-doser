// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// REST API of the event history (M6, functional spec chapter 9). Instants as
// UTC seconds plus the device-local "YYYY-MM-DD HH:MM:SS". All require login.
//
//   GET    /api/v1/history        ?pump=1..5&kind=dose,skip,...&days=1..90
//                                 (or from_date=&to_date= YYYY-MM-DD, local days, both
//                                 inclusive, at most 90; or from=&to= UTC seconds)
//                                 &limit=1..500&offset=
//                                 {"events":[...], "more":bool}, newest first.
//                                 Event fields: see history_json.h
//   GET    /api/v1/history.csv    same filters, no limit (attachment)
//   GET    /api/v1/history/daily  ?days=1..90 (default 14) up to today, or
//                                 from_date=&to_date= (YYYY-MM-DD, at most 90 days)
//                                 {"today","keep_days","days":[{"date","ml":[5],
//                                 "doses":[5],"skipped":[5]}]} oldest first;
//                                 "days" empty without a valid clock
//   DELETE /api/v1/history        delete everything (engineering area)
//   GET    /api/v1/history/settings  {"keep_days","min_days","max_days"}
//   POST   /api/v1/history/settings  ?keep_days=30..90 retention (engineering area;
//                                 a shorter value deletes older days within a minute)
//
// kinds: dose, prime, drain, calib_run, skip, container, calibration, tube, alarm, alarm_end,
//        boost, mode, schedule, settings, locks, system (history_core.h)
// codes: results (success, aborted, fault, locked, heartbeat_lost, ...), skip reasons (missed,
//        collision_lock, daily_limit, ...), changes (set, refilled, cleared, started, ...), alarms
//        (container_low, tube_worn, rtc_fault, supply_missing, supply_low, ...) and events of the
//        device (boot, updated, restored, ...); unknown: other

#include "esp_err.h"
#include "esp_http_server.h"

namespace doser::history_api {

esp_err_t register_handlers(httpd_handle_t server);

}  // namespace doser::history_api
