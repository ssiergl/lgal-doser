// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/rtc_trim_adopt.h"

#include <cstddef>
#include <cstdint>

#include "esp_log.h"
#include "lgal/nvs_blob.h"
#include "lgal/rtc_trim_core.h"
#include "nvs.h"

namespace doser {

namespace {
constexpr const char* TAG = "rtc_trim";
constexpr const char* kOldNs = "hw";
// where lgal::rtc_trim keeps its state (rtc_trim.cpp of the core); key and version were the same
constexpr const char* kNs = "lgal";
constexpr const char* kKey = "rtctrim";
constexpr uint16_t kVersion = 1;

// The old state has the size of the new one, but one byte more in front: copied as it is, it would
// be read with the wrong meaning.
struct OldState {
    uint8_t reserved;
    uint8_t ever_set;
    uint8_t anchored;
    int8_t aging;
    int32_t anchor_ms;
    int64_t anchor_utc;
    int64_t trim_utc;
    float trim_ppm;
    int8_t trim_from;
    int8_t trim_to;
};
static_assert(sizeof(OldState) == 32 && offsetof(OldState, anchor_ms) == 4 && offsetof(OldState, trim_ppm) == 24);

bool core_has_state() {
    nvs_handle_t h;
    if (nvs_open(kNs, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = 0;
    const bool has = nvs_get_blob(h, kKey, nullptr, &len) == ESP_OK;
    nvs_close(h);
    return has;
}
}  // namespace

void adopt_rtc_trim() {
    OldState old{};
    if (core_has_state() || !lgal::nvs_blob::load(kOldNs, kKey, kVersion, &old)) return;
    lgal::rtc_trim::State s;
    s.ever_set = old.ever_set;
    s.anchored = old.anchored;
    s.aging = old.aging;
    s.anchor_ms = old.anchor_ms;
    s.anchor_utc = old.anchor_utc;
    s.trim_utc = old.trim_utc;
    s.trim_ppm = old.trim_ppm;
    s.trim_from = old.trim_from;
    s.trim_to = old.trim_to;
    if (lgal::nvs_blob::save(kNs, kKey, kVersion, s) == ESP_OK) ESP_LOGI(TAG, "state of the previous firmware taken over");
    else ESP_LOGW(TAG, "state of the previous firmware not taken over");
}

}  // namespace doser
