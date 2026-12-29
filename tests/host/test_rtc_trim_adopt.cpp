// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of the takeover of the clock trim stored by firmware up to 0.1.6
// (components/doser_app/src/rtc_trim_adopt.cpp), read back with the trim of the
// core itself: an updated device must still know that it had set the clock, or
// it would not report an empty backup battery.

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "doser/rtc_trim_adopt.h"
#include "freertos/task.h"
#include "lgal/i2c_bus.h"
#include "lgal/rtc.h"
#include "lgal/rtc_trim.h"
#include "nvs.h"

bool g_log_verbose = false;

static int g_checks = 0, g_fail = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        ++g_checks;                                                       \
        if (!(cond)) {                                                    \
            ++g_fail;                                                     \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
        }                                                                 \
    } while (0)

// ---------------------------------------------------------------------------
// Simulated NVS: namespace -> key -> blob
using Bytes = std::vector<uint8_t>;
static std::map<std::string, std::map<std::string, Bytes>> g_nvs;
static std::vector<std::pair<std::string, bool>> g_open;  // namespace, writable
static int g_writes = 0;
static bool g_full = false;  // no room for another entry

esp_err_t nvs_open(const char* ns, nvs_open_mode_t mode, nvs_handle_t* out) {
    if (mode == NVS_READONLY && !g_nvs.count(ns)) return ESP_ERR_NVS_NOT_FOUND;
    g_open.emplace_back(ns, mode == NVS_READWRITE);
    *out = static_cast<nvs_handle_t>(g_open.size());
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char* key, void* out, size_t* len) {
    const auto& ns = g_nvs[g_open.at(h - 1).first];
    const auto it = ns.find(key);
    if (it == ns.end()) return ESP_ERR_NVS_NOT_FOUND;
    if (out && *len < it->second.size()) return ESP_ERR_NVS_INVALID_LENGTH;
    if (out) std::memcpy(out, it->second.data(), it->second.size());
    *len = it->second.size();
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char* key, const void* value, size_t len) {
    CHECK(g_open.at(h - 1).second);
    if (g_full) return ESP_FAIL;
    const auto* p = static_cast<const uint8_t*>(value);
    g_nvs[g_open.at(h - 1).first][key] = Bytes(p, p + len);
    ++g_writes;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}

// ---------------------------------------------------------------------------
// Clock module that lost its time while the device was off: it answers, but has none
namespace lgal::i2c {
bool probe(uint8_t) { return true; }
}  // namespace lgal::i2c
namespace lgal::rtc {
bool present() { return true; }
bool lost_at_boot() { return true; }
esp_err_t read(int64_t*, bool*) { return ESP_FAIL; }
esp_err_t aging(int8_t*) { return ESP_FAIL; }
esp_err_t set_aging(int8_t) { return ESP_FAIL; }
esp_err_t edge_offset(int32_t*) { return ESP_FAIL; }
esp_err_t write_aligned() { return ESP_FAIL; }
}  // namespace lgal::rtc
BaseType_t xTaskCreate(TaskFunction_t, const char*, uint32_t, void*, int, void*) { return pdPASS; }

// ---------------------------------------------------------------------------
// "hw"/"rtctrim" as firmware 0.1.6 writes it: version 1, then clock set, anchor taken, aging −7,
// anchor −120 ms at 1797000000, last correction at 1796900000: 0.75 ppm, −14 -> −7
constexpr std::array<uint8_t, 40> kOld = {
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  //
    0x01, 0x01, 0x01, 0xf9, 0x88, 0xff, 0xff, 0xff,  //
    0x40, 0x0b, 0x1c, 0x6b, 0x00, 0x00, 0x00, 0x00,  //
    0xa0, 0x84, 0x1a, 0x6b, 0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x40, 0x3f, 0xf2, 0xf9, 0x00, 0x00,  //
};

static void previous_firmware() {
    g_nvs.clear();
    g_open.clear();
    g_nvs["hw"]["rtctrim"] = Bytes(kOld.begin(), kOld.end());
    g_nvs["lgal"]["name"] = {1, 2, 3};  // the core has other entries there
    g_writes = 0;
}

static bool stored() { return g_nvs["lgal"].count("rtctrim") != 0; }

static void test_new_device() {
    std::printf("Clock trim: nothing stored\n");
    g_nvs.clear();
    doser::adopt_rtc_trim();
    CHECK(g_writes == 0 && !g_nvs.count("lgal"));
    lgal::rtc_trim::init();
    // a brand-new clock module has no time either: no warning
    CHECK(!lgal::rtc_trim::battery_warning());
}

static void test_update() {
    std::printf("Clock trim: first start after the update\n");
    previous_firmware();
    doser::adopt_rtc_trim();
    CHECK(g_writes == 1 && stored());
    lgal::rtc_trim::init();
    CHECK(lgal::rtc_trim::battery_warning());
    const auto s = lgal::rtc_trim::status().state;
    CHECK(s.ever_set == 1 && s.anchored == 1 && s.aging == -7);
    CHECK(s.anchor_ms == -120 && s.anchor_utc == 1797000000);
    CHECK(s.trim_utc == 1796900000 && s.trim_ppm == 0.75f && s.trim_from == -14 && s.trim_to == -7);
    // the old firmware finds its state again after a rollback
    CHECK(g_nvs["hw"]["rtctrim"] == Bytes(kOld.begin(), kOld.end()));
}

static void test_later_starts() {
    std::printf("Clock trim: later starts keep the state of the core\n");
    previous_firmware();
    for (const Bytes& own : {Bytes(40, 0x55), Bytes(64, 0x02)}) {  // changed since; form of a later core
        g_nvs["lgal"]["rtctrim"] = own;
        doser::adopt_rtc_trim();
        CHECK(g_writes == 0 && g_nvs["lgal"]["rtctrim"] == own);
    }
}

static void test_unusable() {
    std::printf("Clock trim: unusable state, storage full\n");
    previous_firmware();
    g_nvs["hw"]["rtctrim"][0] = 2;  // unknown version
    doser::adopt_rtc_trim();
    CHECK(g_writes == 0 && !stored());
    g_nvs["hw"]["rtctrim"] = Bytes(kOld.begin(), kOld.end() - 8);  // other size
    doser::adopt_rtc_trim();
    CHECK(g_writes == 0 && !stored());
    previous_firmware();
    g_full = true;
    doser::adopt_rtc_trim();
    CHECK(!stored());
    g_full = false;  // the next start tries it again
    doser::adopt_rtc_trim();
    CHECK(g_writes == 1 && stored());
}

int main(int argc, char** argv) {
    g_log_verbose = argc > 1 && std::strcmp(argv[1], "-v") == 0;
    test_new_device();
    test_update();
    test_later_starts();
    test_unusable();
    std::printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
