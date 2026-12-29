// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Host test of the run state storage (components/doser_app/include/doser/state_store.h with
// dosing_store.cpp and schedule_store.cpp) against a simulated EEPROM and NVS: whatever fails, a start
// takes the newest state there is, and an old one never comes back.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "doser/dosing_store.h"
#include "doser/schedule_store.h"
#include "doser/state_store.h"
#include "nvs.h"

using namespace doser;

bool g_log_verbose = false;
static int g_checks = 0, g_fail = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) {                                                  \
            ++g_fail;                                                   \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

// ---------------------------------------------------------------------------
// Simulated EEPROM behind the driver: a failing access has made its tries
namespace chip {
uint8_t mem[eeprom::kSize];
bool there = true;       // found at the start
bool answers = true;     // and answers
int writes = 0;
int bad_reads = 0;       // the next reads bring a wrong byte: a transfer has no checksum
uint16_t dead = 0xFFFF;  // reading here fails
}  // namespace chip

namespace doser::eeprom {
bool present() { return chip::there; }
esp_err_t read(uint16_t addr, void* data, size_t len) {
    if (!chip::there) return ESP_ERR_INVALID_STATE;
    if (!chip::answers || (chip::dead >= addr && chip::dead < addr + len)) return ESP_ERR_TIMEOUT;
    CHECK(addr + len <= kSize);
    std::memcpy(data, chip::mem + addr, len);
    if (chip::bad_reads) {
        --chip::bad_reads;
        static_cast<uint8_t*>(data)[len / 2] ^= 1;
    }
    return ESP_OK;
}
esp_err_t write(uint16_t addr, const void* data, size_t len) {
    if (!chip::there) return ESP_ERR_INVALID_STATE;
    if (!chip::answers) return ESP_ERR_TIMEOUT;
    CHECK(addr + len <= kSize - kPage);  // the last page belongs to the self test
    std::memcpy(chip::mem + addr, data, len);
    ++chip::writes;
    return ESP_OK;
}
}  // namespace doser::eeprom

// Simulated NVS: "namespace/key" -> blob
using Bytes = std::vector<uint8_t>;
static std::map<std::string, Bytes> g_nvs;
static std::vector<std::string> g_open;
static int g_nvs_writes = 0;
static bool g_nvs_full = false;

esp_err_t nvs_open(const char* ns, nvs_open_mode_t, nvs_handle_t* out) {
    g_open.emplace_back(ns);
    *out = static_cast<nvs_handle_t>(g_open.size());
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char* key, void* out, size_t* len) {
    const auto it = g_nvs.find(g_open.at(h - 1) + "/" + key);
    if (it == g_nvs.end()) return ESP_ERR_NVS_NOT_FOUND;
    if (*len < it->second.size()) return ESP_ERR_NVS_INVALID_LENGTH;
    std::memcpy(out, it->second.data(), it->second.size());
    *len = it->second.size();
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char* key, const void* value, size_t len) {
    if (g_nvs_full) return ESP_FAIL;
    const auto* p = static_cast<const uint8_t*>(value);
    g_nvs[g_open.at(h - 1) + "/" + key] = Bytes(p, p + len);
    ++g_nvs_writes;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}

// ---------------------------------------------------------------------------
// The store with a record of its own instead of those of the engine: as many "starts of the device"
// as needed, each with a new object
struct Rec {
    uint32_t seq;
    int32_t ml;  // the state
    uint32_t crc;
    uint32_t copy;
};
static uint32_t sum(const Rec& r) { return 0x5EA1ED00u ^ r.seq * 31 ^ static_cast<uint32_t>(r.ml) * 131; }
static bool valid(const Rec& r) { return r.crc == sum(r); }

using Store = StateStore<Rec>;
static constexpr Store::Place kPlace{"test", 0x100, 32, "test", 's'};
static constexpr int kPump = 2;

static esp_err_t put(Store& s, int32_t ml, int pump = kPump) {
    Rec r{s.next_seq(pump), ml, 0, 0};
    r.crc = sum(r);
    return s.save(pump, r);
}

// What a start of the device finds: -1 = nothing
struct Boot {
    Store store{kPlace};
    int32_t ml = -1;
    bool older = false;
    Boot() {
        Rec r{};
        if (store.load(kPump, &r, &older)) ml = r.ml;
    }
};

static void fresh() {
    std::memset(chip::mem, 0xFF, sizeof(chip::mem));
    chip::there = chip::answers = true;
    chip::bad_reads = 0;
    chip::dead = 0xFFFF;
    chip::writes = g_nvs_writes = 0;
    g_nvs.clear();
    g_nvs_full = false;
}

static void test_eeprom() {
    std::printf("Run state: EEPROM\n");
    fresh();
    {
        Boot b;
        CHECK(b.ml == -1 && !b.older && !b.store.copy(kPump));  // a new device
        for (int ml = 500; ml > 495; --ml) {
            CHECK(put(b.store, ml) == ESP_OK);
            Boot next;
            CHECK(next.ml == ml && !next.older);
        }
        CHECK(chip::writes == 5 && g_nvs_writes == 0);  // no flash wear by a dose
        // the pumps do not get in each other's way
        for (int p = 0; p < kMaxPumps; ++p) CHECK(put(b.store, 100 + p, p) == ESP_OK);
        Rec r{};
        bool older = false;
        for (int p = 0; p < kMaxPumps; ++p) CHECK(b.store.load(p, &r, &older) && r.ml == 100 + p);
    }
    // power loss while writing: the slot is torn, the other one holds the state before
    {
        Boot b;
        const Bytes before(chip::mem, chip::mem + sizeof(chip::mem));
        put(b.store, 90);
        for (size_t i = 0; i < before.size(); ++i)
            if (chip::mem[i] != before[i]) chip::mem[i] = 0;
        Boot next;
        CHECK(next.ml == 102 && !next.older);
        put(next.store, 91);  // into the torn slot
        CHECK(Boot().ml == 91);
    }
    // a read with a wrong byte is read again, not taken for an empty slot
    chip::bad_reads = 2;
    CHECK(Boot().ml == 91 && chip::bad_reads == 0);
    // the number wraps around
    fresh();
    for (uint32_t seq : {0xFFFFFFFEu, 0xFFFFFFFFu, 0u, 1u}) {
        Rec r{seq, static_cast<int32_t>(seq), 0, 0};
        r.crc = sum(r);
        Boot().store.save(kPump, r);
    }
    CHECK(Boot().ml == 1);
}

static void test_copy() {
    std::printf("Run state: copy in NVS\n");
    fresh();
    Boot a;
    put(a.store, 989);
    CHECK(a.store.copy(kPump) && g_nvs_writes == 1);
    CHECK(!a.store.copy(kPump) && g_nvs_writes == 1);  // nothing new
    put(a.store, 489);
    CHECK(g_nvs_writes == 1);
    CHECK(Boot().ml == 489);  // the EEPROM is ahead of the copy
    CHECK(Boot().store.copy(kPump) && g_nvs_writes == 2);  // it also follows after a restart
    CHECK(!Boot().store.copy(kPump) && g_nvs_writes == 2);

    // the EEPROM does not answer at the start: the copy, not the state of the last failure
    chip::answers = false;
    {
        Boot b;
        CHECK(b.ml == 489 && b.older);
        // from here on NVS takes every state
        put(b.store, 480);
        CHECK(g_nvs_writes == 3 && !b.store.copy(kPump));
        Boot next;
        CHECK(next.ml == 480 && !next.older);  // the last one that was saved, not a copy
    }
    // it answers again: its old state does not come back, and it takes the next one
    chip::answers = true;
    {
        Boot b;
        CHECK(b.ml == 480 && !b.older);
        const int nvs = g_nvs_writes;
        put(b.store, 470);
        CHECK(g_nvs_writes == nvs);
        CHECK(Boot().ml == 470);
    }
    // the same with a chip that is not found at the start
    fresh();
    {
        Boot b;
        put(b.store, 300);
        b.store.copy(kPump);
        for (int ml = 299; ml > 200; --ml) put(b.store, ml);  // 99 states ahead of the copy
        chip::there = false;
        Boot c;
        CHECK(c.ml == 300 && c.older);
        chip::there = true;
        CHECK(Boot().ml == 201);  // nothing was saved meanwhile: the EEPROM still has the newest
        chip::there = false;
        Boot d;
        put(d.store, 150);
        chip::there = true;
        CHECK(Boot().ml == 150);
        // and with an EEPROM that is empty (another clock module)
        std::memset(chip::mem, 0xFF, sizeof(chip::mem));
        CHECK(Boot().ml == 150 && !Boot().older);
    }
    // nothing found, but the EEPROM did not answer: what is saved now wins against what it holds
    fresh();
    {
        Boot b;
        for (int ml = 60; ml > 50; --ml) put(b.store, ml);
        chip::answers = false;
        Boot c;
        CHECK(c.ml == -1);
        put(c.store, 1000);
        chip::answers = true;
        CHECK(Boot().ml == 1000);
    }
}

static void test_failures() {
    std::printf("Run state: failures\n");
    // one slot does not answer: the other one, but it may be the older one
    for (int slot = 0; slot < 2; ++slot) {
        fresh();
        Boot a;
        put(a.store, 20);
        put(a.store, 19);
        chip::dead = static_cast<uint16_t>(kPlace.addr + (kPump * 2 + slot) * kPlace.slot_size);
        Boot b;
        CHECK(b.ml == (slot == 0 ? 19 : 20) && b.older);
        chip::dead = 0xFFFF;
        put(b.store, 18);
        CHECK(Boot().ml == 18);
    }
    // the EEPROM fails while the device runs, and comes back
    fresh();
    {
        Boot a;
        put(a.store, 80);
        chip::answers = false;
        CHECK(put(a.store, 79) == ESP_OK && g_nvs_writes == 1);
        CHECK(put(a.store, 78) == ESP_OK && g_nvs_writes == 2);
        CHECK(Boot().ml == 78);
        chip::answers = true;
        CHECK(Boot().ml == 78);
        CHECK(put(a.store, 77) == ESP_OK && g_nvs_writes == 2);
        CHECK(Boot().ml == 77);
        // neither takes it: the caller hears of it, and the copy tries again later
        chip::answers = false;
        g_nvs_full = true;
        CHECK(put(a.store, 76) != ESP_OK);
        CHECK(a.store.copy(kPump));  // counts as written, so that the next try comes with the interval
        g_nvs_full = false;
        CHECK(a.store.copy(kPump) && !a.store.copy(kPump));
        CHECK(Boot().ml == 76);
        chip::answers = true;
        CHECK(Boot().ml == 76);
    }
}

// The two stores of the device: their records, addresses and keys as in every firmware so far, so that
// an update finds them
static void test_device_stores() {
    std::printf("Run state: records of the device\n");
    fresh();
    dose::PumpState st{};
    dose::RunningDose running;
    uint8_t alarm = 0;
    sched::RunState run;
    bool older = false;
    for (int p = 0; p < kMaxPumps; ++p) {
        CHECK(!dosing_store::load_state(p, &st, &running, &alarm) && !schedule_store::load_run(p, &run, &older));
        st.remaining_ul = 1000 * (p + 1);
        run.skipped = 10u * (p + 1);
        CHECK(dosing_store::save_state(p, st, dose::RunningDose{50u + p, 1, true}, static_cast<uint8_t>(7 + p)) == ESP_OK);
        CHECK(schedule_store::save_run(p, run) == ESP_OK);
    }
    for (int p = 0; p < kMaxPumps; ++p) {
        dose::Record d;
        std::memcpy(&d, chip::mem + p * 320, sizeof(d));
        CHECK(dose::valid(d) && d.state.remaining_ul == 1000 * (p + 1) && d.copy == 0);
        sched::RunRecord r;
        std::memcpy(&r, chip::mem + 0x640 + p * 192, sizeof(r));
        CHECK(sched::valid(r) && r.state.skipped == 10u * (p + 1) && r.copy == 0);
    }
    CHECK(g_nvs.empty());
    for (int p = 0; p < kMaxPumps; ++p) CHECK(dosing_store::copy_state(p) && schedule_store::copy_run(p));
    for (int p = 0; p < kMaxPumps; ++p) CHECK(!dosing_store::copy_state(p) && !schedule_store::copy_run(p));
    CHECK(g_nvs.size() == 10 && g_nvs.count("dose/s0") && g_nvs.count("dose/s4") && g_nvs.count("sched/r0") &&
          g_nvs.count("sched/r4"));
    // a start with those copies only
    chip::there = false;
    for (int p = 0; p < kMaxPumps; ++p) {
        CHECK(dosing_store::load_state(p, &st, &running, &alarm) && st.remaining_ul == 1000 * (p + 1));
        CHECK(running.ul == 50u + p && running.trigger == 1 && running.timed && alarm == 7 + p);
        older = false;
        CHECK(schedule_store::load_run(p, &run, &older) && run.skipped == 10u * (p + 1) && older);
    }
}

int main(int argc, char**) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    g_log_verbose = argc > 1;
    test_eeprom();
    test_copy();
    test_failures();
    test_device_stores();
    std::printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
