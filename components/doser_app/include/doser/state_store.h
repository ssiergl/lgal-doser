// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
// Place of the run state, which changes with every dose: one sealed record per
// pump with a sequence number and a CRC32 (dose::Record, sched::RunRecord).
//
//  * EEPROM: two slots per pump (A/B). The older one is always written, a power
//    loss while writing leaves the other slot intact.
//  * NVS: a copy (copy(), called by main.cpp) for a start at which the EEPROM
//    does not answer, and every record the EEPROM does not take.
//
// On load the valid record with the highest sequence number wins. An EEPROM that
// did not answer may hold a newer one than the copy: the numbers then go on
// kSeqGap higher, so that what is saved from there on wins once it answers again.

#include <cinttypes>
#include <cstdint>

#include "doser/eeprom.h"
#include "doser/limits.h"
#include "esp_log.h"
#include "lgal/nvs_blob.h"

namespace doser {

template <typename Record>
class StateStore {
  public:
    struct Place {
        const char* tag;     // of the log lines
        uint16_t addr;       // EEPROM: first slot of pump 1
        uint16_t slot_size;  //   and the distance of the slots
        const char* ns;      // NVS namespace
        char key;            //   and key: this letter and the pump (0..4)
    };
    explicit constexpr StateStore(const Place& at) : at_(at) {}

    // The newest record of a pump, false = none. *older: it is the copy in NVS, and the EEPROM,
    // which does not answer, may hold a newer one.
    bool load(int pump, Record* out, bool* older) {
        Pump& p = pumps_[pump];
        Record r[3];  // EEPROM A and B, NVS
        bool have[3] = {};
        bool unread = false;
        for (int i = 0; i < 2; ++i) unread |= !read_slot(slot(pump, i), &r[i], &have[i]);
        const Key key(at_.key, pump);
        have[2] = lgal::nvs_blob::load(at_.ns, key.s, kNvsVersion, &r[2]) && valid(r[2]);

        int best = -1;
        for (int i = 0; i < 3; ++i)
            if (have[i] && (best < 0 || newer(r[i], r[best]))) best = i;
        p.next = have[0] && !(have[1] && newer(r[1], r[0])) ? 1 : 0;  // the older or an invalid one
        p.seq = (best < 0 ? 0 : r[best].seq) + (unread ? kSeqGap : 0);
        if (best < 0) return false;
        p.last = r[best];
        p.to_copy = !(have[2] && r[2].seq == r[best].seq);
        *out = r[best];
        *older = unread && (best < 2 || r[2].copy);
        if (*older) ESP_LOGW(at_.tag, "Pump %d: EEPROM not readable, state #%" PRIu32 " may be old", pump + 1, out->seq);
        else ESP_LOGI(at_.tag, "Pump %d: state #%" PRIu32 " from %s", pump + 1, out->seq, best == 2 ? "NVS" : "EEPROM");
        return true;
    }

    // Number of the next record: seal it with this one, then save() it
    uint32_t next_seq(int pump) const { return pumps_[pump].seq + 1; }

    // ESP_OK = in the EEPROM or, when that does not take it, in NVS
    esp_err_t save(int pump, const Record& r) {
        Pump& p = pumps_[pump];
        p.last = r;
        p.seq = r.seq;
        p.to_copy = true;
        const esp_err_t err = eeprom::write(slot(pump, p.next), &r, sizeof(r));
        if (err == ESP_OK) {
            p.next ^= 1;
            return ESP_OK;
        }
        if (eeprom::present())
            ESP_LOGW(at_.tag, "Pump %d: EEPROM write failed (%s), using NVS", pump + 1, esp_err_to_name(err));
        return to_nvs(pump, r);
    }

    // Brings the copy in NVS up to date. true = it was behind (written, or the try failed).
    bool copy(int pump) {
        if (!pumps_[pump].to_copy) return false;
        Record r = pumps_[pump].last;
        r.copy = 1;
        to_nvs(pump, r);
        return true;
    }

  private:
    // More than the records between two copies
    static constexpr uint32_t kSeqGap = 1u << 20;
    static constexpr uint16_t kNvsVersion = 1;
    static constexpr int kReads = 3;  // of a slot without a valid record: a transfer has no checksum

    struct Pump {
        Record last{};         // loaded or saved last
        uint32_t seq = 0;      // highest number in use
        uint8_t next = 0;      // EEPROM slot to write next
        bool to_copy = false;  // NVS does not hold `last`
    };
    struct Key {
        Key(char c, int pump) : s{c, static_cast<char>('0' + pump), 0} {}
        char s[3];
    };

    static bool newer(const Record& a, const Record& b) { return static_cast<int32_t>(a.seq - b.seq) > 0; }

    uint16_t slot(int pump, int i) const { return static_cast<uint16_t>(at_.addr + (pump * 2 + i) * at_.slot_size); }

    // false = the EEPROM does not answer. *have: the slot holds a valid record
    static bool read_slot(uint16_t addr, Record* r, bool* have) {
        for (int i = 0; i < kReads && !*have; ++i) {
            if (eeprom::read(addr, r, sizeof(*r)) != ESP_OK) return false;
            *have = valid(*r);
        }
        return true;
    }

    esp_err_t to_nvs(int pump, const Record& r) {
        const Key key(at_.key, pump);
        const esp_err_t err = lgal::nvs_blob::save(at_.ns, key.s, kNvsVersion, r);
        if (err == ESP_OK) pumps_[pump].to_copy = false;
        else ESP_LOGE(at_.tag, "Pump %d: state not saved in NVS (%s)", pump + 1, esp_err_to_name(err));
        return err;
    }

    const Place at_;
    Pump pumps_[kMaxPumps];
};

}  // namespace doser
