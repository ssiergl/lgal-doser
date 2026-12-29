// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/backup_api.h"

#include <cstring>
#include <memory>
#include <new>
#include <string>

#include "doser/backup_json.h"
#include "doser/dosing.h"
#include "doser/dosing_api.h"
#include "doser/event_source.h"
#include "doser/history.h"
#include "doser/hwconfig.h"
#include "doser/motion.h"
#include "doser/schedule_api.h"
#include "doser/schedule_json.h"
#include "doser/scheduler.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "lgal/auth.h"
#include "lgal/device.h"
#include "lgal/http.h"
#include "lgal/json.h"
#include "lgal/mqtt.h"
#include "lgal/net.h"
#include "lgal/settings.h"
#include "lgal/timesync.h"

namespace doser::backup_api {

namespace {
constexpr const char* TAG = "backup";
constexpr size_t kMaxBody = 48 * 1024;
constexpr int kMaxTokens = 3072;

using lgal::Json;
namespace http = lgal::http;
namespace bk = backup;

void collect(bk::Data* d) {
    std::snprintf(d->language, sizeof(d->language), "%s", lgal::settings::language());
    std::snprintf(d->timezone, sizeof(d->timezone), "%s", lgal::timesync::timezone());
    std::snprintf(d->ntp_server, sizeof(d->ntp_server), "%s", lgal::timesync::ntp_server());
    d->led = lgal::settings::led_night();
    d->names = true;
    std::snprintf(d->name, sizeof(d->name), "%s", lgal::device::name().c_str());
    std::snprintf(d->own_hostname, sizeof(d->own_hostname), "%s", lgal::device::own_hostname().c_str());
    d->net = lgal::net::config();
    for (int i = 0; i < kMaxPumps; ++i) {
        d->pumps[i] = dosing::settings(i);
        d->schedules[i] = scheduler::schedule(i);
        d->hw[i] = motion::config(i);
    }
    d->locks = scheduler::locks();
    d->dosing = dosing::engineering();
    d->scheduler = scheduler::config();
    d->history_keep_days = history::keep_days();
    d->fitted = hwconfig::stored_fitted_mask();
    d->mqtt = lgal::mqtt::config();
    d->mqtt_ca = lgal::mqtt::ca_pem();
}

esp_err_t get_backup(httpd_req_t* req) {
    if (!http::authorize_engineering(req)) return ESP_OK;
    int secrets = 0;
    if (!http::optional_int(req, "secrets", 0, 1, &secrets)) return ESP_OK;
    auto d = std::unique_ptr<bk::Data>(new (std::nothrow) bk::Data);
    if (!d) return http::send_error(req, "500 Internal Server Error", "internal_error", "Out of memory");
    collect(d.get());
    d->parts = bk::kSystem | bk::kNetwork | bk::kPumps | bk::kEngineering | bk::kMqtt | (secrets ? bk::kAuth : 0);
    d->wlan_password = secrets != 0;
    d->mqtt_password = secrets != 0;
    const auto ts = lgal::timesync::status();
    const std::string host = lgal::device::hostname();
    Json j;
    bk::write(j, *d, {esp_app_get_description()->version, host.c_str(), ts.valid ? ts.utc : 0},
              [](Json& jj) { lgal::auth::write_secrets(jj); });
    char disp[96];
    char date[11] = "";
    if (ts.valid) sched_json::fmt_date(scheduler::today(), date);
    std::snprintf(disp, sizeof(disp), "attachment; filename=\"%s%s%s%s.json\"", host.c_str(), date[0] ? "-" : "", date,
                  secrets ? "-secrets" : "");
    httpd_resp_set_hdr(req, "Content-Disposition", disp);
    ESP_LOGI(TAG, "Backup exported (%s secrets)", secrets ? "with" : "without");
    return http::send_json(req, j.c_str());
}

void write_applied(Json& j, uint8_t applied) {
    j.arr("applied");
    for (int b = 0; b < 8; ++b)
        if ((applied & (1 << b)) && bk::part_str(static_cast<bk::Part>(1 << b))[0]) j.v(bk::part_str(static_cast<bk::Part>(1 << b)));
    j.end();
}

// Everything is checked before the first part is applied, so this is a storage error
esp_err_t apply_failed(httpd_req_t* req, bk::Part part, const char* code, uint8_t applied) {
    ESP_LOGE(TAG, "Restore of %s failed: %s", bk::part_str(part), code);
    Json j;
    j.obj().obj("error").kv("code", code).kv("message", "Restore failed while applying").kv("part", bk::part_str(part));
    write_applied(j, applied);
    j.end().end();
    return http::send_json(req, j.c_str(), "500 Internal Server Error");
}

// A value of the document is not usable
esp_err_t rejected(httpd_req_t* req, const char* code, const char* field) {
    Json j;
    j.obj().obj("error").kv("code", code).kv("message", "Backup document rejected").kv("field", field).end().end();
    return http::send_json(req, j.c_str(), "400 Bad Request");
}

// Values of the parts `todo` that only the device can check; nullptr or the field and *code
const char* bad_value(const bk::Data& d, const bk::Data& base, uint8_t todo, const lgal::JsonValue& root, const char** code) {
    *code = "invalid_param";
    if (todo & bk::kSystem) {
        if (!lgal::settings::language_supported(d.language)) return "system.language";
        if (!lgal::timesync::timezone_valid(d.timezone)) return "system.timezone";
        if (d.ntp_server[0] && !lgal::timesync::ntp_server_valid(d.ntp_server)) return "system.ntp_server";
    }
    if ((todo & bk::kMqtt) && !d.mqtt_ca.empty() && d.mqtt_ca != base.mqtt_ca &&
        !lgal::mqtt::ca_valid(d.mqtt_ca.data(), d.mqtt_ca.size())) {
        *code = "invalid_certificate";
        return "mqtt.ca_pem";
    }
    if ((todo & bk::kAuth) && !lgal::auth::secrets_valid(root["auth"])) return "auth";
    return nullptr;
}

esp_err_t post_backup(httpd_req_t* req) {
    if (!http::authorize_engineering(req)) return ESP_OK;
    uint8_t want = bk::kAllParts;
    char parts[96] = "";
    bool given = false;
    if (!http::optional_str(req, "parts", parts, sizeof(parts), &given)) return ESP_OK;
    if (given && !bk::parse_parts(parts, &want))
        return http::send_error(req, "400 Bad Request", "invalid_param", "parts");
    // a raw move of the engineering area, too: it would refuse the driver values half way
    const auto pump_busy = [req] { return http::send_error(req, "409 Conflict", "pump_busy", "A pump is running"); };
    if (dosing::busy() || motion::any_running()) return pump_busy();

    std::string text;
    lgal::JsonReader doc;
    std::unique_ptr<lgal::JsonToken[]> tokens(new (std::nothrow) lgal::JsonToken[kMaxTokens]);
    auto base = std::unique_ptr<bk::Data>(new (std::nothrow) bk::Data);
    auto d = std::unique_ptr<bk::Data>(new (std::nothrow) bk::Data);
    if (!tokens || !base || !d) return http::send_error(req, "500 Internal Server Error", "internal_error", "Out of memory");
    if (!http::read_json(req, kMaxBody, &text, &doc, tokens.get(), kMaxTokens)) return ESP_OK;

    collect(base.get());
    // Everything is checked before anything changes, so a restore is done completely or not at all
    bk::Error err;
    if (!bk::parse(doc.root(), *base, scheduler::today(), d.get(), &err)) return rejected(req, err.code, err.field);
    const uint8_t todo = d->parts & want;
    if (!todo) return http::send_error(req, "400 Bad Request", "nothing_to_restore", "No selected part in the document");
    // a backup of a board with more pumps: only the drivers of this board
    for (int i = hwconfig::board_pumps(); i < kMaxPumps; ++i) d->hw[i] = base->hw[i];
    const char* code = nullptr;
    if (const char* field = bad_value(*d, *base, todo, doc.root(), &code)) return rejected(req, code, field);
    // speeds and microsteps come together, for the pumps that are fitted afterwards
    const uint8_t fitted = d->fitted ? d->fitted : base->fitted;
    for (int i = 0; (todo & bk::kEngineering) && i < hwconfig::board_pumps(); ++i) {
        const uint32_t spr = d->hw[i].steps_per_rev();
        if ((fitted >> i & 1) && !dose::speeds_ok(base->dosing, base->hw[i].steps_per_rev(), d->dosing, spr))
            return dosing_api::send_speed_too_high(req, i, spr);
    }
    const sched::Config& cfg = (todo & bk::kEngineering ? *d : *base).scheduler;
    scheduler::SaveResult r;
    r.grid_min = cfg.grid_min;
    if (!bk::fits(*base, *d, todo, scheduler::today(), &err, &r.validation, r.conflicts, scheduler::kMaxConflicts))
        return err.code ? rejected(req, err.code, err.field)
                        : schedule_api::send_misfit(req, r, "Nothing restored: the schedules would not fit afterwards");

    const dosing::Hold hold;  // a dose that comes due waits until all of it is in effect
    if (!hold) return pump_busy();
    uint8_t applied = 0;
    if (todo & bk::kEngineering) {
        if (const char* e = dosing::set_engineering(d->dosing)) return apply_failed(req, bk::kEngineering, e, applied);
        for (int i = 0; i < hwconfig::board_pumps(); ++i) {
            // saved also when the driver does not answer
            if (const char* e = dosing::set_pump_config(i, d->hw[i])) return apply_failed(req, bk::kEngineering, e, applied);
        }
        // channel population: in effect after the next restart, limited to the
        // board (no pump of the backup on this board: unchanged)
        const uint8_t fitted = d->fitted & hwconfig::board_mask();
        if (fitted && hwconfig::save_fitted(fitted) != ESP_OK)
            return apply_failed(req, bk::kEngineering, "storage_error", applied);
        if (d->history_keep_days && history::set_keep_days(d->history_keep_days) != ESP_OK)
            return apply_failed(req, bk::kEngineering, "storage_error", applied);
    }
    // The plans, the lock times and the grid only fit together, so they change in one step. The
    // plans on the device do not matter when the backup replaces them.
    if (todo & bk::kPumps) {
        for (int i = 0; i < kMaxPumps; ++i)
            if (const char* e = dosing::set_settings(i, d->pumps[i])) return apply_failed(req, bk::kPumps, e, applied);
        if (const char* e = scheduler::set_all(d->schedules, d->locks, cfg)) return apply_failed(req, bk::kPumps, e, applied);
    } else if (todo & bk::kEngineering) {
        if (const char* e = scheduler::set_config(cfg)) return apply_failed(req, bk::kEngineering, e, applied);
    }
    applied |= todo & (bk::kEngineering | bk::kPumps);
    if (todo & bk::kSystem) {
        if (lgal::settings::set_language(d->language) != ESP_OK || lgal::timesync::set_timezone(d->timezone) != ESP_OK ||
            lgal::timesync::set_ntp_server(d->ntp_server) != ESP_OK || lgal::settings::set_led_night(d->led) != ESP_OK ||
            (d->names && lgal::device::set_names(d->name, d->own_hostname) != ESP_OK))
            return apply_failed(req, bk::kSystem, "storage_error", applied);
        if (d->names) lgal::net::apply_hostname();
        applied |= bk::kSystem;
    }
    bool net_changed = false;
    if (todo & bk::kNetwork) {
        const auto cur = lgal::net::config();
        Json a, b;
        lgal::netcfg::write(a.obj(), cur);
        lgal::netcfg::write(b.obj(), d->net);
        net_changed = a.str() != b.str() || std::strcmp(cur.password, d->net.password) != 0;
        if (net_changed && lgal::net::set_config(d->net, 2000) != ESP_OK)
            return apply_failed(req, bk::kNetwork, "invalid_param", applied);
        applied |= bk::kNetwork;
    }
    if (todo & bk::kMqtt) {
        // a new certificate first, so that the settings may use it; an old one last
        const std::string cur_ca = lgal::mqtt::ca_pem();
        if (!d->mqtt_ca.empty() && d->mqtt_ca != cur_ca)
            if (const char* e = lgal::mqtt::set_ca(d->mqtt_ca.data(), d->mqtt_ca.size()))
                return apply_failed(req, bk::kMqtt, e, applied);
        if (lgal::mqtt::set_config(d->mqtt) != ESP_OK) return apply_failed(req, bk::kMqtt, "storage_failed", applied);
        if (d->mqtt_ca.empty() && !cur_ca.empty())
            if (const char* e = lgal::mqtt::clear_ca()) return apply_failed(req, bk::kMqtt, e, applied);
        applied |= bk::kMqtt;
    }
    bool signed_out = false;
    if (todo & bk::kAuth) {
        if (const char* e = lgal::auth::restore_secrets(doc.root()["auth"])) return apply_failed(req, bk::kAuth, e, applied);
        applied |= bk::kAuth;
        signed_out = true;
    }
    ESP_LOGW(TAG, "Backup restored (parts 0x%02x)", applied);
    note_system(req, "restored", applied);
    Json j;
    j.obj().kv("status", "ok");
    write_applied(j, applied);
    j.kv("network_changed", net_changed).kv("signed_out", signed_out).end();
    return http::send_json(req, j.c_str());
}
}  // namespace

esp_err_t register_handlers(httpd_handle_t server) {
    if (!server) return ESP_ERR_INVALID_STATE;
    http::route(server, "/api/v1/backup", HTTP_GET, get_backup);
    http::route(server, "/api/v1/backup", HTTP_POST, post_backup);
    return ESP_OK;
}

}  // namespace doser::backup_api
