// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: GPL-3.0-or-later

// Host tests for the full backup document (write -> parse round trip,
// secrets, partial documents and validation errors).
#include <cstdio>
#include <cstring>
#include <string>

#include "doser/backup_json.h"

using namespace doser;
namespace bk = doser::backup;

static int g_checks = 0, g_fail = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_fail;                                                        \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                    \
    } while (0)

static lgal::JsonToken g_tok[2048];
static const int32_t kToday = 20764;

static void sample(bk::Data* d) {
    *d = bk::Data{};
    d->parts = bk::kAllParts;
    std::strcpy(d->language, "de");
    std::strcpy(d->timezone, "CET-1CEST,M3.5.0,M10.5.0/3");
    std::strcpy(d->ntp_server, "pool.ntp.org");
    d->led = {true, 22 * 60 + 30, 6 * 60, 10};
    d->names = true;
    std::strcpy(d->name, "Riffbecken");
    std::strcpy(d->own_hostname, "riff-1");
    d->net.mode = lgal::netcfg::Mode::Auto;
    d->net.lan.dhcp = false;
    lgal::netcfg::parse_ipv4("192.168.1.50", &d->net.lan.ip);
    lgal::netcfg::parse_ipv4("255.255.255.0", &d->net.lan.netmask);
    lgal::netcfg::parse_ipv4("192.168.1.1", &d->net.lan.gateway);
    std::strcpy(d->net.ssid, "Reef");
    std::strcpy(d->net.password, "test-wlan-pw");
    d->wlan_password = true;
    d->mqtt.enabled = true;
    std::strcpy(d->mqtt.host, "broker.local");
    d->mqtt.tls = lgal::mqttcfg::Tls::Custom;
    std::strcpy(d->mqtt.username, "doser");
    std::strcpy(d->mqtt.password, "test-mqtt-pw");
    std::strcpy(d->mqtt.base_topic, "aq/doser");
    d->mqtt.control = true;
    d->mqtt_password = true;
    d->mqtt_ca = "-----BEGIN CERTIFICATE-----\nMIIBtest\n-----END CERTIFICATE-----\n";
    std::strcpy(d->pumps[0].name, "KH \"Balling\"");
    d->pumps[0].mode = dose::Mode::Auto;
    d->pumps[0].speed_tier = 2;
    d->pumps[0].ul_per_rev = 342.25f;
    d->pumps[0].retract_mrev = -1;
    d->pumps[0].daily_limit_ul = 80000;
    d->pumps[0].capacity_ul = 2000000;
    d->pumps[0].calibrated_at = 1793000000;
    d->pumps[3].mode = dose::Mode::Disabled;
    d->pumps[4].mode = dose::Mode::ManualOnly;
    d->pumps[1].warn_days = 14;
    d->pumps[1].low_days = 5;
    d->pumps[1].recal_months = 6;
    d->pumps[2].recal_months = 0;
    auto& s = d->schedules[0];
    s.kind = sched::Kind::Spread;
    s.count = 12;
    s.start_min = 8 * 60;
    s.end_min = 20 * 60;
    s.amount_ul = 60000;
    auto& t = d->schedules[2];
    t.kind = sched::Kind::Times;
    t.time_count = 2;
    t.times[0] = {10 * 60, 0, 5000};
    t.times[1] = {22 * 60, 0, 2500};
    d->locks.count = 1;
    d->locks.rules[0].a = 0;
    d->locks.rules[0].b = 1;
    d->locks.rules[0].gap_min = 5;
    d->dosing.tier_rpm[2] = 450;
    d->dosing.limit_mode = dose::LimitMode::Rolling24h;
    d->dosing.warn_days = 10;
    d->scheduler.grid_min = 10;
    d->hw[1].driver.run_ma = 700;
    d->hw[1].driver.hold_ma = 100;
    d->hw[1].driver.invert = true;
    d->hw[1].driver.microsteps = 32;
    d->history_keep_days = 30;
    d->fitted = 0x0F;  // pump 5 not fitted
}

static void fake_auth(lgal::Json& j) { j.kv("password", "00").kv("keys", "11"); }

static std::string doc_of(const bk::Data& d) {
    lgal::Json j;
    bk::write(j, d, {"1.0.0", "lgal-doser-test", 1794000000}, fake_auth);
    return j.str();
}

static bool parse_str(const std::string& s, const bk::Data& base, bk::Data* out, bk::Error* err, lgal::JsonReader* r) {
    if (!r->parse(s.c_str(), s.size(), g_tok, 2048)) return false;
    return bk::parse(r->root(), base, kToday, out, err);
}

static void replace(std::string* s, const char* from, const char* to) {
    const size_t p = s->find(from);
    if (p == std::string::npos) {
        std::printf("  (pattern not found: %s)\n", from);
        return;
    }
    s->replace(p, std::strlen(from), to);
}

static void test_round_trip() {
    std::printf("Round trip\n");
    static bk::Data d, base, out;
    sample(&d);
    const std::string doc = doc_of(d);
    CHECK(doc.find("\"format\":\"lgal-doser-backup\"") != std::string::npos);
    CHECK(doc.find("\"wlan_password\":\"test-wlan-pw\"") != std::string::npos);
    CHECK(doc.find("\"auth\":{\"password\":\"00\"") != std::string::npos);
    lgal::JsonReader r;
    bk::Error err;
    CHECK(parse_str(doc, base, &out, &err, &r));
    CHECK(out.parts == bk::kAllParts);
    CHECK(!std::strcmp(out.language, "de") && !std::strcmp(out.timezone, d.timezone) && !std::strcmp(out.ntp_server, "pool.ntp.org"));
    CHECK(out.led.enabled && out.led.start_min == 22 * 60 + 30 && out.led.end_min == 360 && out.led.brightness == 10);
    CHECK(out.names && !std::strcmp(out.name, "Riffbecken") && !std::strcmp(out.own_hostname, "riff-1"));
    CHECK(!out.net.lan.dhcp && out.net.lan.ip == d.net.lan.ip && out.net.lan.gateway == d.net.lan.gateway);
    CHECK(!std::strcmp(out.net.ssid, "Reef") && !std::strcmp(out.net.password, "test-wlan-pw") && out.wlan_password);
    CHECK(out.mqtt.enabled && !std::strcmp(out.mqtt.host, "broker.local") && out.mqtt.tls == lgal::mqttcfg::Tls::Custom);
    CHECK(!std::strcmp(out.mqtt.username, "doser") && !std::strcmp(out.mqtt.password, "test-mqtt-pw") && out.mqtt_password);
    CHECK(!std::strcmp(out.mqtt.base_topic, "aq/doser") && out.mqtt.control && out.mqtt.discovery);
    CHECK(out.mqtt_ca == d.mqtt_ca);
    bool pumps_ok = true;
    for (int i = 0; i < 5; ++i) {
        const auto &a = d.pumps[i], &b = out.pumps[i];
        pumps_ok = pumps_ok && !std::strcmp(a.name, b.name) && a.mode == b.mode && a.speed_tier == b.speed_tier &&
                   a.retract_mrev == b.retract_mrev && a.daily_limit_ul == b.daily_limit_ul &&
                   a.capacity_ul == b.capacity_ul && a.warn_days == b.warn_days && a.low_days == b.low_days &&
                   a.recal_months == b.recal_months && a.calibrated_at == b.calibrated_at && a.ul_per_rev == b.ul_per_rev;
    }
    CHECK(pumps_ok);
    CHECK(out.schedules[0].kind == sched::Kind::Spread && out.schedules[0].count == 12 && out.schedules[0].amount_ul == 60000);
    CHECK(out.schedules[0].start_min == 480 && out.schedules[0].end_min == 1200);
    CHECK(out.schedules[2].kind == sched::Kind::Times && out.schedules[2].time_count == 2 && out.schedules[2].times[1].ul == 2500);
    CHECK(out.schedules[1].kind == sched::Kind::None);
    CHECK(out.locks.count == 1 && out.locks.rules[0].b == 1 && out.locks.rules[0].gap_min == 5);
    CHECK(out.dosing.tier_rpm[2] == 450 && out.dosing.limit_mode == dose::LimitMode::Rolling24h && out.scheduler.grid_min == 10);
    CHECK(out.pumps[1].warn_days == 14 && out.pumps[1].low_days == 5 && out.pumps[0].warn_days == 0);
    CHECK(out.dosing.warn_days == 10 && out.dosing.low_days == 4);
    CHECK(out.pumps[0].recal_months == 3 && out.pumps[1].recal_months == 6 && out.pumps[2].recal_months == 0);
    CHECK(out.hw[1].driver.run_ma == 700 && out.hw[1].driver.hold_ma == 100 && out.hw[1].driver.invert &&
          out.hw[1].driver.microsteps == 32 && out.hw[0].driver.run_ma == 600);
    CHECK(out.history_keep_days == 30 && out.fitted == 0x0F);
    CHECK(doc.find("\"fitted\":[1,2,3,4]") != std::string::npos);
    // a second write gives the same document
    out.parts = bk::kAllParts;
    CHECK(doc_of(out) == doc);
    // files from before the retention setting: history missing = unchanged
    std::string old = doc;
    replace(&old, ",\"history\":{\"keep_days\":30}", "");
    CHECK(old.find("keep_days") == std::string::npos);
    static bk::Data out2;
    CHECK(parse_str(old, base, &out2, &err, &r) && out2.history_keep_days == 0);
    // files from before the minimum of 30 days: a shorter retention is raised to 30
    old = doc;
    replace(&old, "\"keep_days\":30", "\"keep_days\":7");
    CHECK(parse_str(old, base, &out2, &err, &r) && out2.history_keep_days == 30);
    // files from before the channel population: unchanged (0)
    old = doc;
    replace(&old, ",\"fitted\":[1,2,3,4]", "");
    CHECK(parse_str(old, base, &out2, &err, &r) && out2.fitted == 0);
    // files from before the container thresholds: defaults stay
    old = doc;
    for (const char* t : {",\"warn_days\":10,\"low_days\":4", ",\"warn_days\":14,\"low_days\":5"})
        replace(&old, t, "");
    const std::string zero = ",\"warn_days\":0,\"low_days\":0";
    for (size_t at; (at = old.find(zero)) != std::string::npos;) old.erase(at, zero.size());
    CHECK(old.find("warn_days") == std::string::npos && old.find("low_days") == std::string::npos);
    static bk::Data out3;
    CHECK(parse_str(old, base, &out3, &err, &r) && out3.pumps[1].warn_days == base.pumps[1].warn_days &&
          out3.dosing.warn_days == base.dosing.warn_days && out3.dosing.low_days == base.dosing.low_days);
    // files from before the calibration reminder: setting unchanged
    old = doc;
    for (const char* t : {",\"recal_months\":3", ",\"recal_months\":6", ",\"recal_months\":0"})
        for (size_t at; (at = old.find(t)) != std::string::npos;) old.erase(at, std::strlen(t));
    CHECK(old.find("recal_months") == std::string::npos);
    static bk::Data out4;
    CHECK(parse_str(old, base, &out4, &err, &r) && out4.pumps[1].recal_months == base.pumps[1].recal_months &&
          out4.pumps[2].recal_months == base.pumps[2].recal_months);
    std::string bad = doc;
    replace(&bad, "\"recal_months\":6", "\"recal_months\":25");
    static bk::Data out5;
    CHECK(!parse_str(bad, base, &out5, &err, &r));
}

static void test_parts_and_secrets() {
    std::printf("Parts and secrets\n");
    static bk::Data d, base, out;
    sample(&d);
    d.wlan_password = false;
    d.parts = bk::kSystem | bk::kNetwork;
    std::string doc = doc_of(d);
    CHECK(doc.find("test-wlan-pw") == std::string::npos && doc.find("\"auth\"") == std::string::npos);
    CHECK(doc.find("\"pumps\"") == std::string::npos && doc.find("\"engineering\"") == std::string::npos);
    lgal::JsonReader r;
    bk::Error err;
    // same network: the stored password stays
    std::strcpy(base.net.ssid, "Reef");
    std::strcpy(base.net.password, "stored-pw-123");
    std::strcpy(base.pumps[1].name, "untouched");
    CHECK(parse_str(doc, base, &out, &err, &r));
    CHECK(out.parts == (bk::kSystem | bk::kNetwork) && !out.wlan_password);
    CHECK(!std::strcmp(out.net.password, "stored-pw-123") && !std::strcmp(out.pumps[1].name, "untouched"));
    // other network without a password: the stored one does not belong to it
    std::strcpy(base.net.ssid, "OldNet");
    CHECK(parse_str(doc, base, &out, &err, &r));
    CHECK(!std::strcmp(out.net.ssid, "Reef") && out.net.password[0] == 0);

    // MQTT without password: kept for the same broker and user only
    sample(&d);
    d.mqtt_password = false;
    d.parts = bk::kMqtt;
    doc = doc_of(d);
    CHECK(doc.find("test-mqtt-pw") == std::string::npos && doc.find("\"ca_pem\":\"-----BEGIN") != std::string::npos);
    base = bk::Data{};
    std::strcpy(base.mqtt.host, "broker.local");
    std::strcpy(base.mqtt.username, "doser");
    std::strcpy(base.mqtt.password, "stored-mqtt");
    CHECK(parse_str(doc, base, &out, &err, &r));
    CHECK(out.parts == bk::kMqtt && !out.mqtt_password && !std::strcmp(out.mqtt.password, "stored-mqtt"));
    std::strcpy(base.mqtt.username, "other");
    CHECK(parse_str(doc, base, &out, &err, &r));
    CHECK(!std::strcmp(out.mqtt.username, "doser") && out.mqtt.password[0] == 0);
    // a document without certificate removes it
    d.mqtt_ca.clear();
    d.mqtt.tls = lgal::mqttcfg::Tls::Bundle;
    base.mqtt_ca = "x";
    CHECK(parse_str(doc_of(d), base, &out, &err, &r) && out.mqtt_ca.empty());

    uint8_t m = 0;
    CHECK(bk::parse_parts("system,pumps,mqtt,auth", &m) && m == (bk::kSystem | bk::kPumps | bk::kMqtt | bk::kAuth));
    CHECK(bk::parse_parts("system,pumps,auth", &m) && m == (bk::kSystem | bk::kPumps | bk::kAuth));
    CHECK(bk::parse_parts("", &m) && m == 0);
    CHECK(!bk::parse_parts("system,", &m) && !bk::parse_parts("sys", &m) && !bk::parse_parts("pumps,foo", &m));
    CHECK(!std::strcmp(bk::part_str(bk::kEngineering), "engineering"));
}

static void expect_error(const char* from, const char* to, const char* code, const char* field) {
    static bk::Data d, base, out;
    sample(&d);
    std::string doc = doc_of(d);
    replace(&doc, from, to);
    lgal::JsonReader r;
    bk::Error err;
    const bool ok = parse_str(doc, base, &out, &err, &r);
    CHECK(!ok);
    if (ok) return;
    const bool match = err.code && !std::strcmp(err.code, code) && (!field || !std::strcmp(err.field, field));
    if (!match) std::printf("  got %s / %s for %s\n", err.code ? err.code : "-", err.field, to);
    CHECK(match);
}

// Backups from before the device name: the name stays as it is
static void test_without_names() {
    static bk::Data d, base, out;
    sample(&d);
    std::string doc = doc_of(d);
    replace(&doc, ",\"name\":\"Riffbecken\",\"own_hostname\":\"riff-1\"", "");
    CHECK(doc.find("Riffbecken") == std::string::npos);
    lgal::JsonReader r;
    bk::Error err;
    CHECK(parse_str(doc, base, &out, &err, &r));
    CHECK(!out.names);
}

static void test_errors() {
    std::printf("Validation errors\n");
    expect_error("\"format\":\"lgal-doser-backup\"", "\"format\":\"other\"", "invalid_format", "format");
    expect_error("\"version\":1", "\"version\":2", "unsupported_version", "version");
    expect_error("\"version\":1", "\"version\":0", "invalid_format", "version");
    expect_error("\"brightness\":10", "\"brightness\":101", "invalid_param", "system.led_night.brightness");
    expect_error("\"start\":\"22:30\"", "\"start\":\"25:00\"", "invalid_param", "system.led_night.start");
    expect_error("\"language\":\"de\"", "\"language\":\"\"", "invalid_param", "system.language");
    expect_error("\"own_hostname\":\"riff-1\"", "\"own_hostname\":\"Riff_1\"", "invalid_param", "system.own_hostname");
    expect_error("\"name\":\"Riffbecken\"", "\"name\":\"Riff\\tbecken\"", "invalid_param", "system.name");
    expect_error("\"name\":\"Riffbecken\"", "\"name\":\"   \"", "invalid_param", "system.name");
    expect_error("\"gateway\":\"192.168.1.1\"", "\"gateway\":\"10.0.0.1\"", "invalid_param", nullptr);
    expect_error("\"wlan_password\":\"test-wlan-pw\"", "\"wlan_password\":\"short\"", "invalid_param", "wlan.password");
    expect_error("\"tier\":2", "\"tier\":3", "invalid_param", "pumps[0].tier");
    expect_error("\"mode\":\"disabled\"", "\"mode\":\"sleeping\"", "invalid_param", "pumps[3].mode");
    expect_error("\"retract_mrev\":-1", "\"retract_mrev\":-2", "invalid_param", "pumps[0].retract_mrev");
    expect_error("\"pump\":2", "\"pump\":1", "invalid_param", "pumps[1].pump");
    expect_error("\"count\":12", "\"count\":0", "invalid_param", nullptr);
    expect_error("\"warn_days\":14", "\"warn_days\":61", "invalid_param", "pumps[1].warn_days");
    // a calibration value no calibration gives (1/4 to 4 times the nominal value, 0 = none)
    expect_error("\"ul_per_rev\":342.25", "\"ul_per_rev\":1081", "invalid_param", "pumps[0].ul_per_rev");
    expect_error("\"ul_per_rev\":342.25", "\"ul_per_rev\":67.4", "invalid_param", "pumps[0].ul_per_rev");
    expect_error("\"ul_per_rev\":342.25", "\"ul_per_rev\":-1", "invalid_param", "pumps[0].ul_per_rev");
    expect_error("\"warn_days\":10", "\"warn_days\":61", "invalid_param", "engineering.dosing.warn_days");
    expect_error("\"warn_days\":10", "\"warn_days\":3", "invalid_param", "engineering.dosing.low_days");
    expect_error("\"tier_rpm\":[100,200,450]", "\"tier_rpm\":[100,200,601]", "invalid_param", "engineering.dosing.tier_rpm");
    expect_error("\"grid_min\":10", "\"grid_min\":7", "invalid_param", nullptr);
    expect_error("\"run_ma\":700", "\"run_ma\":1600", "invalid_param", "engineering.hardware.pumps[1].run_ma");
    expect_error("\"hold_ma\":100", "\"hold_ma\":800", "invalid_param", "engineering.hardware.pumps[1].hold_ma");
    expect_error("\"microsteps\":32", "\"microsteps\":12", "invalid_param", "engineering.hardware.pumps[1].microsteps");
    expect_error("\"keep_days\":30", "\"keep_days\":91", "invalid_param", "engineering.history.keep_days");
    expect_error("\"keep_days\":30", "\"keep_days\":0", "invalid_param", "engineering.history.keep_days");
    expect_error("\"fitted\":[1,2,3,4]", "\"fitted\":[1,6]", "invalid_param", "engineering.hardware.fitted");
    expect_error("\"fitted\":[1,2,3,4]", "\"fitted\":[]", "invalid_param", "engineering.hardware.fitted");
    expect_error("\"host\":\"broker.local\"", "\"host\":\"bro ker\"", "invalid_param", "mqtt.host");
    expect_error("\"base_topic\":\"aq/doser\"", "\"base_topic\":\"aq/#\"", "invalid_param", "mqtt.base_topic");
    expect_error("MIIBtest\\n-----END CERTIFICATE-----", "MIIBtest", "invalid_certificate", "mqtt.ca_pem");
    expect_error("\"ca_pem\":\"-----BEGIN CERTIFICATE-----\\nMIIBtest\\n-----END CERTIFICATE-----\\n\"", "\"ca_pem\":\"\"",
                 "ca_missing", "mqtt.tls");
}

static sched::PumpSchedule single(uint16_t minute, uint32_t ul) {
    sched::PumpSchedule s;
    s.kind = sched::Kind::Times;
    s.time_count = 1;
    s.times[0] = {minute, 0, ul};
    return s;
}

// The state after the restore is checked as a whole before anything changes
static void test_fits() {
    std::printf("State after the restore\n");
    static bk::Data base, d;
    bk::Error err;
    sched::Validation v;
    sched::Conflict cf[4];
    const auto fits = [&](uint8_t parts) {
        err = {};
        v = {};
        return bk::fits(base, d, parts, kToday, &err, &v, cf, 4);
    };
    const uint8_t both = bk::kPumps | bk::kEngineering;
    base = {};
    sample(&d);
    CHECK(fits(bk::kAllParts));

    // the plans on the device do not fit the grid of the backup, but it brings its own
    base.schedules[0] = single(8 * 60 + 5, 1000);
    d = {};
    d.schedules[0] = single(8 * 60 + 15, 1000);
    d.scheduler.grid_min = 15;
    CHECK(fits(both));
    CHECK(fits(bk::kPumps));  // 08:15 on the grid of 5 min
    CHECK(!fits(bk::kEngineering) && !err.code && v.pump == 0 && v.entry == 0 && !std::strcmp(v.error, "off_grid"));
    CHECK(!bk::fits(base, d, bk::kEngineering, -1, &err, &v, cf, 4));  // without a valid clock as well
    // a backup that does not fit itself
    d.schedules[0] = single(8 * 60 + 5, 1000);
    CHECK(!fits(both) && !std::strcmp(v.error, "off_grid"));
    // the other parts do not depend on it
    CHECK(fits(bk::kSystem | bk::kNetwork | bk::kMqtt | bk::kAuth));

    // slower pumps: 100 ml take 9 min instead of 2, too long for the next dose of the device
    base = {};
    base.schedules[1] = single(8 * 60, 100000);
    base.schedules[2] = single(8 * 60 + 10, 1000);
    base.locks.count = 1;
    base.locks.rules[0] = {1, 2, 5};
    d = {};
    CHECK(fits(bk::kEngineering));
    for (auto& rpm : d.dosing.tier_rpm) rpm = 40;
    CHECK(!fits(bk::kEngineering) && v.conflicts == 1 && !std::strcmp(v.error, "conflict"));
    CHECK(cf[0].first.pump == 1 && cf[0].second.pump == 2 && !std::strcmp(cf[0].code, "collision_lock"));
    CHECK(fits(both));  // the plans are replaced as well (none in the backup)

    // drivers with a slow ramp: the first dose is not over when the next one starts
    base = {};
    base.scheduler.grid_min = 1;
    base.schedules[0] = single(8 * 60, 10000);
    base.schedules[0].time_count = 2;
    base.schedules[0].times[1] = {8 * 60 + 1, 0, 10000};
    d = base;
    d.hw[0].accel = 100;
    CHECK(fits(bk::kPumps));  // the drivers stay as they are
    CHECK(!fits(bk::kEngineering) && v.conflicts == 1 && !std::strcmp(cf[0].code, "overlap"));
    CHECK(!fits(both) && v.conflicts == 1);

    // daily limit, smallest dose
    base = {};
    d = {};
    d.schedules[3] = single(12 * 60, 5000);
    d.pumps[3].daily_limit_ul = 4000;
    CHECK(!fits(bk::kPumps) && v.pump == 3 && !std::strcmp(v.error, "exceeds_daily_limit"));
    d.pumps[3].daily_limit_ul = 5000;
    CHECK(fits(bk::kPumps));
    base.dosing.min_dose_ul = 6000;
    CHECK(!fits(bk::kPumps) && v.pump == 3 && !std::strcmp(v.error, "dose_too_small"));
    CHECK(fits(both));

    // alarm threshold of the service values above the warning threshold of a pump
    d.pumps[2].warn_days = 3;
    CHECK(!fits(both) && err.code && !std::strcmp(err.code, "invalid_param") && !std::strcmp(err.field, "pumps[2].low_days"));
    d.dosing.low_days = 3;
    CHECK(fits(both));
}

int main() {
    test_round_trip();
    test_parts_and_secrets();
    test_errors();
    test_without_names();
    test_fits();
    std::printf("%d checks, %d failures\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
