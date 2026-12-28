// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/engineering_api.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>

#include "doser/event_source.h"
#include "doser/history.h"
#include "driver/temperature_sensor.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lgal/http.h"
#include "lgal/json.h"
#include "lgal/net.h"
#include "lgal/net_config.h"
#include "lgal/sysapi.h"
#include "nvs.h"

namespace doser::engineering {

namespace {
using lgal::Json;
namespace http = lgal::http;

constexpr const char* TAG = "engineering";

// Internal temperature sensor of the ESP32-S3, installed on first use
temperature_sensor_handle_t s_tsens = nullptr;
bool s_tsens_failed = false;

// Stack reserve per task: the least stack ever left since the task started, in bytes
// (FreeRTOS high water mark). Near 0 the task almost overflowed its stack. Tightest first.
void add_stacks(Json& j) {
    struct Entry {
        char name[configMAX_TASK_NAME_LEN];
        uint32_t free;
    };
    const UBaseType_t cap = uxTaskGetNumberOfTasks() + 4;  // room for tasks started meanwhile
    std::unique_ptr<TaskStatus_t[]> ts(new (std::nothrow) TaskStatus_t[cap]);
    std::unique_ptr<Entry[]> e(new (std::nothrow) Entry[cap]);
    j.arr("stacks");
    if (ts && e) {
        const UBaseType_t n = uxTaskGetSystemState(ts.get(), cap, nullptr);
        // copy the names right away: a task deleted meanwhile frees its name
        for (UBaseType_t i = 0; i < n; ++i) {
            std::strncpy(e[i].name, ts[i].pcTaskName, sizeof(e[i].name) - 1);
            e[i].name[sizeof(e[i].name) - 1] = 0;
            e[i].free = ts[i].usStackHighWaterMark;
        }
        std::sort(e.get(), e.get() + n, [](const Entry& a, const Entry& b) { return a.free < b.free; });
        for (UBaseType_t i = 0; i < n; ++i) j.obj().kv("task", e[i].name).kv("free", static_cast<int64_t>(e[i].free)).end();
    }
    j.end();
}

bool chip_temp(float* c) {
    if (!s_tsens && !s_tsens_failed) {
        temperature_sensor_config_t cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
        if (temperature_sensor_install(&cfg, &s_tsens) != ESP_OK || temperature_sensor_enable(s_tsens) != ESP_OK) {
            ESP_LOGW(TAG, "chip temperature sensor not available");
            s_tsens_failed = true;
            s_tsens = nullptr;
        }
    }
    return s_tsens && temperature_sensor_get_celsius(s_tsens, c) == ESP_OK;
}

esp_err_t get_telemetry(httpd_req_t* req) {
    if (!http::authorize_engineering(req)) return ESP_OK;
    Json j;
    j.obj()
        .kv("uptime_s", esp_timer_get_time() / 1000000)
        .kv("reset_reason", lgal::sysapi::reset_reason_str(esp_reset_reason()))
        .kv("tasks", static_cast<int64_t>(uxTaskGetNumberOfTasks()));
    float t = 0;
    if (chip_temp(&t)) j.kv("chip_temp_c", static_cast<double>(t), 1);
    else j.null("chip_temp_c");

    const size_t free_b = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    j.obj("heap")
        .kv("free", static_cast<int64_t>(free_b))
        .kv("min_free", static_cast<int64_t>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)))
        .kv("largest_block", static_cast<int64_t>(largest))
        .kv("total", static_cast<int64_t>(heap_caps_get_total_size(MALLOC_CAP_INTERNAL)))
        .kv("fragmentation_pct", free_b ? 100.0 * (1.0 - static_cast<double>(largest) / free_b) : 0.0, 1)
        .end();
    j.obj("psram")
        .kv("free", static_cast<int64_t>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)))
        .kv("total", static_cast<int64_t>(heap_caps_get_total_size(MALLOC_CAP_SPIRAM)))
        .end();

    nvs_stats_t ns{};
    j.obj("nvs");
    if (nvs_get_stats(nullptr, &ns) == ESP_OK) {
        j.kv("used_entries", static_cast<int64_t>(ns.used_entries))
            .kv("free_entries", static_cast<int64_t>(ns.free_entries))
            .kv("total_entries", static_cast<int64_t>(ns.total_entries))
            .kv("namespaces", static_cast<int64_t>(ns.namespace_count));
    }
    j.end();

    const history::Usage u = history::usage();
    j.obj("storage")
        .kv("total", static_cast<int64_t>(u.fs_total))
        .kv("used", static_cast<int64_t>(u.fs_used))
        .kv("history_days", u.days)
        .kv("history_bytes", static_cast<int64_t>(u.bytes))
        .kv("history_dropped", static_cast<int64_t>(u.dropped))
        .end();
    add_stacks(j);
    j.end();
    return http::send_json(req, j.str().c_str());
}

esp_err_t post_reset(httpd_req_t* req) {
    if (!http::authorize_engineering(req)) return ESP_OK;
    char what[12];
    if (!http::query_str(req, "what", what, sizeof(what))) what[0] = '\0';  // refused below
    if (std::strcmp(what, "network") == 0) {
        ESP_LOGW(TAG, "network settings reset via API");
        const esp_err_t err = lgal::net::set_config(lgal::netcfg::Config{}, 1000);
        if (err != ESP_OK)
            return http::send_error(req, "500 Internal Server Error", "internal_error", esp_err_to_name(err));
        note_system(req, "network");
        return http::send_json(req, "{\"status\":\"ok\"}");
    }
    // the factory reset is the admin's (maintenance, with password), not here
    return http::send_error(req, "400 Bad Request", "invalid_param", "what=network");
}
}  // namespace

esp_err_t register_handlers(httpd_handle_t server) {
    if (!server) return ESP_ERR_INVALID_STATE;
    http::route(server, "/api/v1/engineering/telemetry", HTTP_GET, get_telemetry);
    http::route(server, "/api/v1/engineering/reset", HTTP_POST, post_reset);
    return ESP_OK;
}

}  // namespace doser::engineering
