// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

#include "doser/mqtt_ha.h"

#include <cinttypes>
#include <string>
#include <string_view>

#include "doser/dosing.h"
#include "doser/event_cursor.h"
#include "doser/ha_core.h"
#include "doser/history.h"
#include "doser/history_json.h"
#include "doser/hwconfig.h"
#include "doser/scheduler.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "lgal/json.h"
#include "lgal/mqtt.h"
#include "lgal/nvs_blob.h"
#include "lgal/timesync.h"
#include "nvs.h"

namespace doser::mqtt_ha {

namespace {
constexpr const char* TAG = "mqtt_ha";
// Event stream "<base>/event" (event_cursor.h)
constexpr size_t kEvBatch = 20;          // events per round
constexpr size_t kEvKeep = 64;           // oldest events of a window held in RAM
constexpr uint32_t kEvLagS = 2;          // younger events may still sit in the history queue
constexpr int64_t kEvSaveMs = 60000;     // cursor written to NVS at most once a minute
constexpr const char* kEvNs = "mqtt_ev";
constexpr const char* kAmountNs = "mqtt_ha";
constexpr uint16_t kAmountVersion = 1;

portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
ha::Amounts s_amounts;  // written by the MQTT task only, read by the publishing one (s_mux)

uint32_t amount(int p) {
    portENTER_CRITICAL(&s_mux);
    const uint32_t v = s_amounts.ul[p];
    portEXIT_CRITICAL(&s_mux);
    return v;
}

// --- commands (MQTT task) ----------------------------------------------------

// Saved first, as the settings: what counts is what a restart brings back
void set_amount(int p, uint32_t ul) {
    ha::Amounts a = s_amounts;
    if (a.ul[p] == ul) return;
    a.ul[p] = ul;
    if (lgal::nvs_blob::save(kAmountNs, "amount", kAmountVersion, a) != ESP_OK) {
        ESP_LOGW(TAG, "Pump %d: dose amount not changed (storage_error)", p + 1);
        return;
    }
    portENTER_CRITICAL(&s_mux);
    s_amounts = a;
    portEXIT_CRITICAL(&s_mux);
}

void execute(const ha::Command& c) {
    switch (c.cmd) {
        case ha::Cmd::Dose: {
            const uint32_t ul = c.press ? amount(c.pump) : c.ul;
            int64_t retry_at = 0;
            bool queued = false;
            const char* e = scheduler::manual_dose(c.pump, ul, dosing::Trigger::Mqtt, -1, &retry_at, &queued);
            if (e) ESP_LOGW(TAG, "Pump %d: dose of %lu ul rejected (%s)", c.pump + 1, (unsigned long)ul, e);
            else ESP_LOGI(TAG, "Pump %d: dose of %lu ul %s", c.pump + 1, (unsigned long)ul, queued ? "queued" : "started");
            break;
        }
        case ha::Cmd::Amount: set_amount(c.pump, c.ul); break;
        case ha::Cmd::Schedule:
            if (const char* e = dosing::set_automatic(c.pump, c.on, history::Source::Mqtt))
                ESP_LOGW(TAG, "Pump %d: mode not changed (%s)", c.pump + 1, e);
            break;
        case ha::Cmd::Stop:
            // as the stop button: also discards a dose waiting for a lock time
            ESP_LOGI(TAG, "Pump %d: stop (MQTT)", c.pump + 1);
            scheduler::cancel_queued(c.pump);
            dosing::stop(c.pump);
            break;
        case ha::Cmd::None: break;
    }
}

bool run_command(std::string_view topic, std::string_view payload) {
    ha::Command c;
    if (!ha::parse_command(topic, payload, &c)) return false;
    execute(c);
    return true;
}

// --- entities and states (publishing task) -----------------------------------

void add_entities(lgal::ha::Entities& e) {
    ha::Pump pumps[ha::kPumps];
    for (int p = 0; p < ha::kPumps; ++p) pumps[p] = {hwconfig::fitted(p), dosing::settings(p).name};
    ha::add_entities(e, pumps);
}

ha::PumpState pump_state(int p) {
    const auto d = dosing::status(p);
    const auto s = scheduler::status(p);
    ha::PumpState st;
    st.activity = dosing::activity_str(d.activity);
    st.total_ul = d.total_ul;  // a running dose at its end: total_increasing never drops
    st.planned_ul = s.planned_today_ul;
    st.tracked = d.settings.capacity_ul > 0;
    st.remaining_ul = d.state.remaining_ul;
    st.days = s.remaining_days;
    st.has_next = s.clock_valid && s.has_next;
    st.next_utc = s.next_utc;
    st.automatic = d.settings.mode == dose::Mode::Auto;
    st.amount_ul = amount(p);
    st.tube_h = static_cast<float>(d.state.tube_ms) / 3600000.0f;
    st.last = d.last_result;
    return st;
}

// --- event stream ------------------------------------------------------------

struct Window {
    history::Event seen[kEvKeep];  // ring of the last seen = oldest events
    size_t total = 0;
    history::Event ordered[kEvKeep];
};

struct Events {
    event_cursor::Cursor cur, saved;
    bool loaded = false;
    int64_t saved_ms = 0;
    uint32_t conn_utc = 0;  // events before this connection count as replay
};

bool keep_oldest(const history::Event& e, void* ctx) {
    auto* w = static_cast<Window*>(ctx);
    w->seen[w->total++ % kEvKeep] = e;  // query runs newest first
    return true;
}

bool publish_event(const history::Event& e, void* ctx) {
    const auto* ev = static_cast<const Events*>(ctx);
    lgal::Json j;
    history_json::write_event(j, e, scheduler::to_local(e.utc), true);
    j.kv("replay", e.utc < ev->conn_utc).end();
    return lgal::mqtt::publish(lgal::mqtt::topic("event"), j.c_str(), int(j.str().size()), false, 1);
}

void save_cursor(Events* ev, int64_t now_ms) {
    nvs_handle_t h;
    if (nvs_open(kEvNs, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_blob(h, "cur", &ev->cur, sizeof(ev->cur)) == ESP_OK && nvs_commit(h) == ESP_OK) {
        ev->saved = ev->cur;
        ev->saved_ms = now_ms;
    }
    nvs_close(h);
}

// One round: sends up to kEvBatch events after the cursor. true = more to send.
bool pump_events(Events* ev, int64_t now_ms) {
    static Window w;  // task only; too large for the stack
    const auto ts = lgal::timesync::status();
    if (!history::ready() || !ts.valid) return false;
    const uint32_t now = static_cast<uint32_t>(ts.utc);
    if (!ev->loaded) {
        ev->loaded = true;
        nvs_handle_t h;
        size_t len = sizeof(ev->cur);
        if (nvs_open(kEvNs, NVS_READONLY, &h) == ESP_OK) {
            if (nvs_get_blob(h, "cur", &ev->cur, &len) != ESP_OK || len != sizeof(ev->cur)) ev->cur = {};
            nvs_close(h);
        }
        ev->saved = ev->cur;
        ESP_LOGI(TAG, "events from %" PRIu32 " (+%u)", ev->cur.utc, unsigned(ev->cur.n));
    }
    if (ev->cur.utc > now) ESP_LOGW(TAG, "Clock set back: the events go on from now");
    ev->cur = event_cursor::go_on(ev->cur, now);
    if (!ev->conn_utc || ev->conn_utc > now) ev->conn_utc = now;
    const uint32_t until = now - kEvLagS;
    size_t budget = kEvBatch;
    bool stalled = false;
    for (int round = 0; round < 8 && budget && !stalled && ev->cur.utc <= until; ++round) {
        const uint32_t end = event_cursor::window_end(ev->cur, until);
        history::Filter f;
        f.from = ev->cur.utc;
        f.to = end;
        w.total = 0;
        history::query(f, keep_oldest, &w);
        const size_t n = w.total < kEvKeep ? w.total : kEvKeep;
        for (size_t i = 0; i < n; ++i) w.ordered[i] = w.seen[(w.total - 1 - i) % kEvKeep];
        size_t sent = 0;
        const bool done = event_cursor::advance(&ev->cur, end, w.ordered, n, w.total <= kEvKeep, budget,
                                                publish_event, ev, &sent);
        budget -= sent;
        stalled = !done && sent == 0;  // broker gone (or nothing to do in a partial window)
    }
    if ((ev->cur.utc != ev->saved.utc || ev->cur.n != ev->saved.n) && now_ms - ev->saved_ms >= kEvSaveMs)
        save_cursor(ev, now_ms);
    return !stalled && budget == 0 && ev->cur.utc <= until;
}

bool put_topics(lgal::ha::Topics& t) {
    for (int p = 0; p < ha::kPumps; ++p) {
        lgal::Json j;  // a pump that is not fitted: nothing, this clears a retained state from before
        if (hwconfig::fitted(p)) ha::write_pump_state(j, pump_state(p));
        t.put("pump/" + std::to_string(p + 1) + "/state", j.str());
    }
    static Events events;
    if (t.all()) events.conn_utc = 0;  // new connection: what is buffered now is a replay
    return pump_events(&events, esp_timer_get_time() / 1000);
}

}  // namespace

lgal::ha::Device device() {
    ha::Amounts a;
    if (lgal::nvs_blob::load(kAmountNs, "amount", kAmountVersion, &a) && ha::valid(a)) s_amounts = a;
    return {.product = "LGAL Doser",
            .entities = add_entities,
            .topics = put_topics,
            .commands = {ha::kCommands},
            .command = run_command};
}

}  // namespace doser::mqtt_ha
