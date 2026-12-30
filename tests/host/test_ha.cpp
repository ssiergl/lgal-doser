// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Host tests for the pumps in Home Assistant: entities, states and commands. What every device has is
// tested in components/lgal_core/tests/host/test_ha.cpp.
#include <cstdio>
#include <string>
#include <vector>

#include "doser/ha_core.h"
#include "lgal/json_reader.h"

using namespace doser;
using namespace doser::ha;

static int g_checks = 0, g_fail = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_fail;                                                        \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                    \
    } while (0)

static std::string str(const lgal::JsonValue& v) {
    char b[256] = "";
    return v.valid() && v.type() == lgal::JsonType::String && v.get(b, sizeof(b)) ? b : "<none>";
}

static lgal::ha::Info device() {
    lgal::ha::Info d;
    d.id = "lgal_doser_eeff";
    d.name = "LGAL Doser eeff";
    d.product = "LGAL Doser";
    d.model = "LGAL Doser 5";
    d.firmware = "1.2.3";
    d.base = "lgal-doser-eeff";
    return d;
}

static Pump g_pumps[kPumps];

// The whole discovery message, as Home Assistant reads it
struct Doc {
    std::string text;
    lgal::JsonReader r;
    std::vector<lgal::JsonToken> tok = std::vector<lgal::JsonToken>(4096);
    explicit Doc(const lgal::ha::Info& d) {
        lgal::Json j;
        lgal::ha::write_discovery(j, d, [](lgal::ha::Entities& e) { add_entities(e, g_pumps); });
        text = j.c_str();
        CHECK(r.parse(text.data(), text.size(), tok.data(), int(tok.size())));
    }
    lgal::JsonValue components() const { return r.root()["components"]; }
    // Entities that Home Assistant removes: only the platform is left
    int removed() const {
        int n = 0;
        for (int i = 0; i < components().size(); ++i) n += components().value_at(i).size() == 1;
        return n;
    }
};

static void test_discovery() {
    std::printf("HA: entities of the pumps\n");
    lgal::ha::Info d = device();
    g_pumps[1].name = "Kalium";
    const Doc doc(d);
    const auto c = doc.components();
    CHECK(c.type() == lgal::JsonType::Object);
    // 12 per pump and the old stop all; alarm, warning and firmware are those of every device
    CHECK(c.size() == 5 * 12 + 1 + 3);
    // every full component has a unique id equal to its key
    for (int i = 0; i < c.size(); ++i) {
        const std::string key = str(c.key_at(i));
        const auto v = c.value_at(i);
        CHECK(key.starts_with("lgal_doser_eeff_") && str(v["platform"]) != "<none>");
        if (v.size() == 1) continue;
        CHECK(str(v["unique_id"]) == key);
        CHECK(str(v["name"]) != "<none>");
        // Home Assistant allows the device class volume only for totals
        if (str(v["device_class"]) == "volume")
            CHECK(str(v["state_class"]) == "total" || str(v["state_class"]) == "total_increasing");
    }
    // control off: no schedule, amount, dose and stop per pump; the old stop all never;
    // no update source: no firmware entity
    CHECK(doc.removed() == 5 * 4 + 1 + 1);
    const auto total = c["lgal_doser_eeff_p1_total"];
    CHECK(str(total["platform"]) == "sensor");
    CHECK(str(total["state_topic"]) == "lgal-doser-eeff/pump/1/state");
    CHECK(str(total["state_class"]) == "total_increasing");
    CHECK(str(total["name"]) == "Pump 1 Total dosed");
    CHECK(str(c["lgal_doser_eeff_p2_total"]["name"]) == "Kalium Total dosed");
    const auto se = c["lgal_doser_eeff_p1_since_empty"];
    CHECK(str(se["platform"]) == "sensor" && str(se["name"]) == "Pump 1 Since empty");
    CHECK(str(se["value_template"]) == "{{ value_json.since_empty_ml }}" && str(se["unit_of_measurement"]) == "mL");
    // plain measurements without device class (since empty drops when an aborted dose is credited)
    CHECK(str(se["state_class"]) == "measurement" && str(se["device_class"]) == "<none>");
    const auto planned = c["lgal_doser_eeff_p1_planned"];
    CHECK(str(planned["state_class"]) == "measurement" && str(planned["device_class"]) == "<none>");
    CHECK(str(planned["unit_of_measurement"]) == "mL");
    CHECK(str(total["device_class"]) == "volume");
    CHECK(str(c["lgal_doser_eeff_p4_tube"]["unit_of_measurement"]) == "h");
    CHECK(str(c["lgal_doser_eeff_p4_tube"]["entity_category"]) == "diagnostic");
    CHECK(str(c["lgal_doser_eeff_p4_tube"]["name"]) == "Pump 4 Pump tube hours");
    CHECK(c["lgal_doser_eeff_p1_dose"].size() == 1 && str(c["lgal_doser_eeff_p1_dose"]["platform"]) == "button");

    // control on, German
    d.control = d.updates = true;
    d.german = true;
    const Doc de(d);
    const auto c2 = de.components();
    CHECK(str(c2["lgal_doser_eeff_p5_dose"]["command_topic"]) == "lgal-doser-eeff/pump/5/dose/set");
    CHECK(str(c2["lgal_doser_eeff_p5_dose"]["payload_press"]) == "PRESS");
    CHECK(str(c2["lgal_doser_eeff_p4_schedule"]["command_topic"]) == "lgal-doser-eeff/pump/4/schedule/set");
    CHECK(str(c2["lgal_doser_eeff_p4_amount"]["command_topic"]) == "lgal-doser-eeff/pump/4/amount/set");
    CHECK(str(c2["lgal_doser_eeff_p2_stop"]["command_topic"]) == "lgal-doser-eeff/pump/2/stop/set");
    CHECK(str(c2["lgal_doser_eeff_p2_stop"]["payload_press"]) == "PRESS");
    CHECK(str(c2["lgal_doser_eeff_p1_next"]["name"]) == "Pumpe 1 Nächste Dosierung");
    CHECK(str(c2["lgal_doser_eeff_p1_stop"]["name"]) == "Pumpe 1 Stoppen");
    // the stop all button of firmware up to 0.1.2 is removed in Home Assistant
    CHECK(c2["lgal_doser_eeff_stop"].size() == 1 && str(c2["lgal_doser_eeff_stop"]["platform"]) == "button");
    CHECK(de.removed() == 1);

    // pump 3 not fitted: all its entities are removed
    g_pumps[2].fitted = false;
    const Doc nf(d);
    const auto c3 = nf.components();
    CHECK(c3.size() == c2.size());
    CHECK(c3["lgal_doser_eeff_p3_total"].size() == 1 && str(c3["lgal_doser_eeff_p3_total"]["platform"]) == "sensor");
    CHECK(c3["lgal_doser_eeff_p3_tube"].size() == 1 && c3["lgal_doser_eeff_p3_dose"].size() == 1);
    CHECK(c3["lgal_doser_eeff_p4_total"].size() > 1);
    CHECK(nf.removed() == 12 + 1);
}

static void test_states() {
    std::printf("HA: states of the pumps\n");
    PumpState s;
    s.activity = "dosing";
    s.total_ul = 123456;
    s.planned_ul = 5000;
    s.tracked = true;
    s.remaining_ul = 480260;
    s.days = 12.34f;
    s.has_next = true;
    s.next_utc = 1794034800;
    s.automatic = true;
    s.amount_ul = 2500;
    s.tube_h = 12.34f;
    s.last = "success";
    lgal::Json j;
    write_pump_state(j, s);
    CHECK(std::string(j.c_str()) ==
          R"({"activity":"dosing","total_ml":123.456,"planned_ml":5.000,"remaining_ml":480.26,"since_empty_ml":0.00,"days":12.3,)"
          R"("next":"2026-11-07T07:00:00+00:00","schedule":"ON","amount_ml":2.500,"tube_h":12.3,"last":"success"})");
    PumpState e;
    lgal::Json j2;
    write_pump_state(j2, e);
    CHECK(std::string(j2.c_str()) ==
          R"({"activity":"idle","total_ml":0.000,"planned_ml":0.000,"remaining_ml":null,"since_empty_ml":null,"days":null,)"
          R"("next":null,"schedule":"OFF","amount_ml":0.000,"tube_h":0.0,"last":null})");
    // below 0 the container counts the amount since empty
    s.remaining_ul = -5250;
    lgal::Json je;
    write_pump_state(je, s);
    CHECK(std::string(je.c_str()).find(R"("remaining_ml":0.00,"since_empty_ml":5.25,)") != std::string::npos);

}

static void test_commands() {
    std::printf("HA: commands\n");
    uint32_t ul = 0;
    CHECK(parse_ml("2.5", &ul) && ul == 2500);
    CHECK(parse_ml("2,5", &ul) && ul == 2500);
    CHECK(parse_ml(" 10 ", &ul) && ul == 10000);
    CHECK(parse_ml("0.001", &ul) && ul == 1);
    CHECK(parse_ml("1000", &ul) && ul == 1000000);
    CHECK(parse_ml(".5", &ul) && ul == 500);
    const char* bad[] = {"", "0", "0.000", "-1", "1.0001", "1.2.3", "abc", "1e3", "1000.001", "99999999999999999", "."};
    for (const char* b : bad) {
        ul = 77;
        CHECK(!parse_ml(b, &ul) && ul == 77);
    }

    Command c;
    CHECK(parse_command("pump/1/dose/set", "PRESS", &c) && c.cmd == Cmd::Dose && c.pump == 0 && c.press);
    CHECK(parse_command("pump/5/dose/set", "1.25", &c) && c.cmd == Cmd::Dose && c.pump == 4 && !c.press &&
          c.ul == 1250);
    CHECK(parse_command("pump/2/amount/set", "3", &c) && c.cmd == Cmd::Amount && c.pump == 1 && c.ul == 3000);
    CHECK(parse_command("pump/3/schedule/set", "ON", &c) && c.cmd == Cmd::Schedule && c.pump == 2 && c.on);
    CHECK(parse_command("pump/3/schedule/set", "OFF", &c) && c.cmd == Cmd::Schedule && !c.on);
    CHECK(parse_command("pump/2/stop/set", "", &c) && c.cmd == Cmd::Stop && c.pump == 1);
    CHECK(parse_command("pump/5/stop/set", "PRESS", &c) && c.cmd == Cmd::Stop && c.pump == 4);
    c = {};
    const char* bad_topics[] = {"",
                                "stop/set",  // stop all of firmware up to 0.1.2
                                "update/set",  // of the core
                                "pump",
                                "pump/",
                                "pump/1",
                                "pump/1/",
                                "pump/0/dose/set",
                                "pump/6/dose/set",
                                "pump/12/dose/set",
                                "pumps/1/dose/set",
                                "pump/1/dose",
                                "pump/1/dose/set/x",
                                "pump/1/state",
                                "pump/1/stop/setx"};
    for (const char* t : bad_topics) CHECK(!parse_command(t, "PRESS", &c) && c.cmd == Cmd::None);
    CHECK(!parse_command("pump/1/dose/set", "press", &c));
    CHECK(!parse_command("pump/1/dose/set", "0", &c));
    CHECK(!parse_command("pump/1/amount/set", "PRESS", &c));
    CHECK(!parse_command("pump/1/schedule/set", "on", &c));
    CHECK(c.cmd == Cmd::None && c.pump == -1);  // an invalid one leaves nothing behind

    // stored amounts: only what a command can set comes back after a restart
    Amounts a;
    CHECK(valid(a) && a.ul[0] == 1000 && a.ul[4] == 1000);
    CHECK(parse_command("pump/5/amount/set", "1000", &c));
    a.ul[4] = c.ul;
    CHECK(valid(a) && a.ul[4] == kMaxCommandUl);
    ++a.ul[4];
    CHECK(!valid(a));
    a.ul[4] = 1;
    CHECK(valid(a));
    a.ul[0] = 0;
    CHECK(!valid(a));
}

int main() {
    test_discovery();
    test_states();
    test_commands();
    std::printf("\n%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
