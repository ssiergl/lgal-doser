// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Mutation fuzzer for the parsers of the doser that see input from outside the device: API
// request bodies (backup, schedule, lock rules) and query values (times, dates, history
// kinds, backup parts, time zones). Runs on the engine of the core
// (components/lgal_core/tests/fuzz/fuzz.h), which fuzzes the core's parsers itself (JSON
// reader, network and MQTT settings, headers, the update manifest, DNS) under
// AddressSanitizer and UndefinedBehaviorSanitizer (tests/fuzz/run.sh).
//
//   fuzz_parsers [rounds per target] [seed]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "doser/backup_json.h"
#include "doser/history_json.h"
#include "doser/posix_tz.h"
#include "doser/schedule_json.h"
#include "fuzz.h"
#include "lgal/json.h"
#include "lgal/json_reader.h"
#include "lgal/net_config.h"

using namespace doser;
using namespace lgal::fuzz;
namespace bk = doser::backup;

namespace {

// --- targets -----------------------------------------------------------------
bk::Data g_base;

void t_backup(const Bytes& b) {
    lgal::JsonReader doc;
    if (!parse(b, &doc)) return;
    auto d = std::make_unique<bk::Data>();
    bk::Error err;
    if (bk::parse(doc.root(), g_base, 20764, d.get(), &err)) {
        lgal::Json j;  // a parsed document must write again
        bk::write(j, *d, {"1.0.0", "doser", 0});
        sched::Validation v;
        sched::Conflict cf[4];
        if (!bk::fits(g_base, *d, d->parts, 20764, &err, &v, cf, 4) && !err.code && !v.error) std::abort();
    } else if (!err.code) {
        std::abort();  // a rejection always names its reason
    }
    bk::parse(doc.root(), g_base, -1, d.get(), &err);
}

void t_schedule(const Bytes& b) {
    lgal::JsonReader doc;
    if (!parse(b, &doc)) return;
    const auto r = doc.root();
    sched::PumpSchedule ps;
    sched_json::Error se;
    if (sched_json::parse_schedule(r, 20764, &ps, &se)) {
        lgal::Json j;
        sched_json::write_schedule(j.obj(), ps);
    }
    sched_json::parse_schedule(r["schedule"], -1, &ps, &se);
    sched::Locks lk;
    if (sched_json::parse_locks(r, &lk, &se)) {
        lgal::Json j;
        sched_json::write_locks(j.obj(), lk);
    }
}

void t_strings(const Bytes& b) {
    const std::string s = cstr(b);
    const char* c = s.c_str();
    uint16_t u16;
    uint32_t u32;
    int32_t day;
    sched_json::parse_hhmm(c, &u16);
    sched_json::parse_date(c, &day);
    history_json::parse_kinds(c, &u32);
    uint8_t parts;
    bk::parse_parts(c, &parts);
    tz::Zone z;
    tz::parse(c, &z);
}

// --- seeds -------------------------------------------------------------------
std::string backup_seed() {
    bk::Data d;
    d.parts = bk::kSystem | bk::kNetwork | bk::kPumps | bk::kEngineering | bk::kMqtt;
    std::strcpy(d.language, "de");
    std::strcpy(d.timezone, "CET-1CEST,M3.5.0,M10.5.0/3");
    std::strcpy(d.ntp_server, "pool.ntp.org");
    d.names = true;
    std::strcpy(d.name, "Riffbecken");
    d.net.lan.dhcp = false;
    lgal::netcfg::parse_ipv4("192.168.1.50", &d.net.lan.ip);
    lgal::netcfg::parse_ipv4("255.255.255.0", &d.net.lan.netmask);
    lgal::netcfg::parse_ipv4("192.168.1.1", &d.net.lan.gateway);
    std::strcpy(d.net.ssid, "Reef");
    std::strcpy(d.net.password, "test-wlan-pw");
    d.wlan_password = true;
    d.mqtt.enabled = true;
    std::strcpy(d.mqtt.host, "broker.local");
    std::strcpy(d.mqtt.base_topic, "aq/doser");
    d.mqtt_ca = "-----BEGIN CERTIFICATE-----\nMIIBtest\n-----END CERTIFICATE-----\n";
    for (int i = 0; i < 5; ++i) {
        std::snprintf(d.pumps[i].name, sizeof(d.pumps[i].name), "Pumpe \"%d\"", i + 1);
        d.pumps[i].ul_per_rev = 340.5f;
        d.hw[i] = motion::PumpConfig{};
    }
    d.schedules[0].kind = sched::Kind::Spread;
    d.schedules[0].start_min = 480;
    d.schedules[0].end_min = 1200;
    d.schedules[0].count = 12;
    d.schedules[0].amount_ul = 60000;
    d.schedules[1].kind = sched::Kind::Times;
    d.schedules[1].time_count = 2;
    d.schedules[1].times[0] = {510, 0, 5000};
    d.schedules[1].times[1] = {1230, 0, 2500};
    d.locks.count = 1;
    d.locks.rules[0] = {0, 1, 5};
    d.fitted = 0x0F;
    d.history_keep_days = 90;
    lgal::Json j;
    bk::write(j, d, {"1.2.3", "doser-riff", 1793000000});
    return j.str();
}

std::vector<Bytes> json_seeds() {
    return {
        bytes(backup_seed()),
        bytes(R"({"mode":"auto","lan":{"dhcp":false,"ip":"10.0.0.2","netmask":"255.0.0.0","gateway":"10.0.0.1",)"
              R"("dns":"1.1.1.1"},"wlan":{"dhcp":true},"ssid":"Reef","password":"test-wlan-pw"})"),
        bytes(R"({"enabled":true,"host":"broker.local","port":8883,"tls":"custom","username":"u",)"
              R"("password":"test-mqtt-pw","base_topic":"aq/doser","ha_discovery":true,"control":true})"),
        bytes(R"({"type":"spread","daily_ml":12.5,"doses":24,"start":"08:00","end":"20:00","interval_days":1,)"
              R"("weekdays":[1,2,3,4,5,6,7],"times":[{"at":"09:30","ml":1.25},{"at":"21:00","ml":0.5}]})"),
        bytes(R"({"min_gap_min":15,"rules":[{"a":1,"b":2,"gap_min":30},{"a":3,"b":5}]})"),
        bytes(R"([1,-2.5e3,"ä😀\n",null,true,false,{"a":{"b":[[]]}}])"),
    };
}

std::vector<Bytes> string_seeds() {
    return {bytes("CET-1CEST,M3.5.0,M10.5.0/3"),
            bytes("<+0545>-5:45"),
            bytes("23:59"),
            bytes("2026-11-12"),
            bytes("dose,boost,alarm,manual"),
            bytes("system,pumps,engineering,mqtt")};
}

}  // namespace

int main(int argc, char** argv) {
    g_base = bk::Data{};
    std::strcpy(g_base.language, "de");
    std::strcpy(g_base.timezone, "UTC0");
    return run(argc, argv,
               {
                   {"backup", t_backup, json_seeds(), true},
                   {"schedule", t_schedule, json_seeds(), true},
                   {"strings", t_strings, string_seeds(), false},
               },
               {"\"spread\"", "\"times\""});  // the plan types of a schedule
}
