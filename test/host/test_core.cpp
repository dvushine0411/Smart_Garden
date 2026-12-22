// =============================================================================
//  test_core.cpp — Unit test cho phần lõi thuần C++:
//    config_rules, card_list, control_engine (FSM), cloud_protocol (JSON ThingsBoard)
//  Build & chạy:  make -C test/host unit
// =============================================================================
#include "config_rules.h"
#include "card_list.h"
#include "control_engine.h"
#include "cloud_protocol.h"
#include <ArduinoJson.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <functional>

// ---------------------------------------------------------------- mini framework
static int g_checks = 0, g_fails = 0;
static const char* g_test = "";
#define CHECK(cond)                                                                 \
  do {                                                                              \
    g_checks++;                                                                     \
    if (!(cond)) {                                                                  \
      g_fails++;                                                                    \
      printf("  FAIL [%s] %s:%d: %s\n", g_test, __FILE__, __LINE__, #cond);        \
    }                                                                               \
  } while (0)
#define CHECK_EQ(a, b) CHECK((a) == (b))
#define CHECK_STR(a, b) CHECK(std::string(a) == std::string(b))

struct TestCase { const char* name; std::function<void()> fn; };
static std::vector<TestCase>& registry() { static std::vector<TestCase> r; return r; }
struct Reg { Reg(const char* n, std::function<void()> f) { registry().push_back({n, f}); } };
#define TEST(name) static void name(); static Reg reg_##name(#name, name); static void name()

// ---------------------------------------------------------------- helpers
static std::vector<std::string> g_logs;
static void captureLog(const char* m) { g_logs.push_back(m); }

struct Fx {
  SharedData d;
  ControlEngine e;
  uint32_t now = 1000;
  Fx() {
    memset(&d, 0, sizeof(d));
    cfgrules::setDefaults(d.cfg);
    cards::loadDefaults(d.cards);
    ControlEngine::initState(d.st);
    d.st.soilValid = true;
    d.st.soilPct = 50;
    d.st.temperature = 28;
    d.st.humidity = 60;
    e.setLogger(captureLog);
  }
  void tick(uint32_t ms = 0) { now += ms; e.update(d, now); }
  // chạy từng bước 100 ms trong "ms" mili giây
  void run(uint32_t ms) { for (uint32_t t = 0; t < ms; t += 100) tick(100); }
  CommandResult cmd(CmdType t, int32_t arg = 0, const char* text = nullptr, CmdSource src = CmdSource::SERIAL_CLI) {
    ControlCommand c;
    cloudproto::makeCommand(c, t, src);
    c.arg = arg;
    if (text) strncpy(c.text, text, UID_STR_LEN - 1);
    return e.handle(d, c, now);
  }
  CommandResult setCfg(ConfigKey k, float v, bool shared = false) {
    ControlCommand c;
    cloudproto::makeCommand(c, CmdType::SET_CONFIG, shared ? CmdSource::CLOUD : CmdSource::SERIAL_CLI);
    cfgrules::patchSet(c.patch, k, v);
    c.patch.fromSharedAttr = shared;
    return e.handle(d, c, now);
  }
};

static JsonDocument parse(const char* s) {
  JsonDocument doc;
  deserializeJson(doc, s);
  return doc;
}

static cloudproto::RpcDecision rpc(const char* json) {
  cloudproto::RpcDecision d;
  cloudproto::decodeRpc(json, strlen(json), 7, d);
  return d;
}

// =============================================================================
// config_rules
// =============================================================================
TEST(config_defaults_match_architecture) {
  SystemConfig c;
  cfgrules::setDefaults(c);
  CHECK(c.autoMode);
  CHECK_EQ(c.soilLow, 40);
  CHECK_EQ(c.soilHigh, 65);
  CHECK(std::fabs(c.tempHigh - 35.0f) < 0.01f);
  CHECK_EQ(c.gasThreshold, 1800);
  CHECK_EQ(c.gateAutoCloseMs, 4000);
  CHECK_EQ(c.maxPumpRunMs, 15000);
  CHECK_EQ(c.pumpCooldownMs, 10000);
  CHECK(!c.safetyPumpOnFire);
  CHECK(c.autoOpenGateOnEmergency);
  CHECK_EQ(c.manualPumpTimeoutMs, 30000);
  CHECK_EQ(c.soilAdcDry, 3200);
  CHECK_EQ(c.soilAdcWet, 1400);
}

TEST(config_clamp_ranges) {
  CHECK(cfgrules::clampValue(ConfigKey::SOIL_LOW, 95) == 90);
  CHECK(cfgrules::clampValue(ConfigKey::SOIL_HIGH, 5) == 10);
  CHECK(cfgrules::clampValue(ConfigKey::TEMP_HIGH, 70) == 60);
  CHECK(cfgrules::clampValue(ConfigKey::TEMP_HIGH, 10) == 15);
  CHECK(std::fabs(cfgrules::clampValue(ConfigKey::TEMP_HIGH, 33.27f) - 33.3f) < 0.001f);
  CHECK(cfgrules::clampValue(ConfigKey::GAS_THRESHOLD, 100) == 200);
  CHECK(cfgrules::clampValue(ConfigKey::GAS_THRESHOLD, 5000) == 4000);
  CHECK(cfgrules::clampValue(ConfigKey::GATE_AUTO_CLOSE_MS, 10) == 1000);
  CHECK(cfgrules::clampValue(ConfigKey::MAX_PUMP_RUN_MS, 999999) == 60000);
  CHECK(cfgrules::clampValue(ConfigKey::PUMP_COOLDOWN_MS, 0) == 1000);
  CHECK(cfgrules::clampValue(ConfigKey::AUTO_MODE, 0.7f) == 1);
  CHECK(cfgrules::clampValue(ConfigKey::AUTO_MODE, 0.2f) == 0);
  CHECK(cfgrules::clampValue(ConfigKey::SOIL_LOW, 33.6f) == 34);
}

TEST(config_soil_pair_invariant) {
  SystemConfig c;
  ConfigPatch p;
  // soil_low lên 70 khi soil_high=65 -> soil_high tự dịch lên 76
  cfgrules::setDefaults(c);
  cfgrules::patchClear(p);
  cfgrules::patchSet(p, ConfigKey::SOIL_LOW, 70);
  CHECK(cfgrules::applyPatch(c, p, nullptr));
  CHECK_EQ(c.soilLow, 70);
  CHECK_EQ(c.soilHigh, 76);
  // soil_high xuống 30 khi soil_low=40 -> soil_low = 24
  cfgrules::setDefaults(c);
  cfgrules::patchClear(p);
  cfgrules::patchSet(p, ConfigKey::SOIL_HIGH, 30);
  CHECK(cfgrules::applyPatch(c, p, nullptr));
  CHECK_EQ(c.soilHigh, 30);
  CHECK_EQ(c.soilLow, 24);
  // cả 2 cùng lúc mà sai -> ưu tiên soil_high
  cfgrules::setDefaults(c);
  cfgrules::patchClear(p);
  cfgrules::patchSet(p, ConfigKey::SOIL_LOW, 50);
  cfgrules::patchSet(p, ConfigKey::SOIL_HIGH, 55);
  CHECK(cfgrules::applyPatch(c, p, nullptr));
  CHECK_EQ(c.soilHigh, 55);
  CHECK_EQ(c.soilLow, 49);
  // biên
  cfgrules::setDefaults(c);
  cfgrules::patchClear(p);
  cfgrules::patchSet(p, ConfigKey::SOIL_LOW, 90);
  CHECK(cfgrules::applyPatch(c, p, nullptr));
  CHECK_EQ(c.soilHigh, 96);
  cfgrules::patchClear(p);
  cfgrules::patchSet(p, ConfigKey::SOIL_HIGH, 10);
  CHECK(cfgrules::applyPatch(c, p, nullptr));
  CHECK_EQ(c.soilLow, 4);
  CHECK(c.soilLow < c.soilHigh - 5);
  // hợp lệ sẵn -> không đổi
  cfgrules::setDefaults(c);
  cfgrules::patchClear(p);
  cfgrules::patchSet(p, ConfigKey::SOIL_LOW, 30);
  cfgrules::patchSet(p, ConfigKey::SOIL_HIGH, 70);
  CHECK(cfgrules::applyPatch(c, p, nullptr));
  CHECK_EQ(c.soilLow, 30);
  CHECK_EQ(c.soilHigh, 70);
}

TEST(config_bad_patch_is_atomic) {
  SystemConfig c, orig;
  cfgrules::setDefaults(c);
  orig = c;
  ConfigPatch p;
  cfgrules::patchClear(p);
  cfgrules::patchSet(p, ConfigKey::SOIL_LOW, 20);
  cfgrules::patchSet(p, ConfigKey::SOIL_ADC_DRY, 2000);
  cfgrules::patchSet(p, ConfigKey::SOIL_ADC_WET, 1900);   // chênh 100 < 200 -> sai
  ErrCode e;
  CHECK(!cfgrules::applyPatch(c, p, &e));
  CHECK(e == ErrCode::BAD_CALIB);
  CHECK_EQ(c.soilLow, orig.soilLow);   // không áp dụng gì
  cfgrules::patchClear(p);
  cfgrules::patchSet(p, ConfigKey::TEMP_HIGH, NAN);
  CHECK(!cfgrules::applyPatch(c, p, &e));
  CHECK(e == ErrCode::BAD_PARAM);
}

TEST(config_sanitize_corrupted) {
  SystemConfig c;
  memset(&c, 0, sizeof(c));
  c.soilLow = 200;
  c.soilHigh = -5;
  c.tempHigh = NAN;
  c.soilAdcDry = 1000;
  c.soilAdcWet = 1000;
  cfgrules::sanitize(c);
  CHECK(c.soilLow >= 0 && c.soilLow <= 90);
  CHECK(c.soilHigh >= 10 && c.soilHigh <= 100);
  CHECK(c.soilLow < c.soilHigh - 5);
  CHECK(!std::isnan(c.tempHigh));
  CHECK(c.gateAutoCloseMs >= 1000);
  CHECK(std::abs(c.soilAdcDry - c.soilAdcWet) >= SOIL_CALIB_MIN_DIFF);
}

TEST(config_shared_keys_and_names) {
  char csv[400];
  cfgrules::sharedKeysCsv(csv, sizeof(csv));
  std::string s(csv);
  for (const char* k : {"auto_mode", "soil_low", "soil_high", "temp_high", "gas_threshold", "gate_auto_close_ms",
                        "max_pump_run_ms", "pump_cooldown_ms", "safety_pump_on_fire", "auto_open_gate_on_emergency",
                        "manual_pump_timeout_ms", "telemetry_interval_ms"})
    CHECK(s.find(k) != std::string::npos);
  CHECK(s.find("soil_adc") == std::string::npos);
  CHECK(cfgrules::findByName("soil_low") != nullptr);
  CHECK(cfgrules::findByName("nope") == nullptr);
  CHECK(cfgrules::findByName(nullptr) == nullptr);
}

TEST(soil_mapping) {
  CHECK_EQ(cfgrules::soilRawToPct(3200, 3200, 1400), 0);
  CHECK_EQ(cfgrules::soilRawToPct(1400, 3200, 1400), 100);
  CHECK_EQ(cfgrules::soilRawToPct(2300, 3200, 1400), 50);
  CHECK_EQ(cfgrules::soilRawToPct(4095, 3200, 1400), 0);
  CHECK_EQ(cfgrules::soilRawToPct(500, 3200, 1400), 100);
  CHECK_EQ(cfgrules::soilRawToPct(2000, 1000, 3000), 50);   // hiệu chuẩn chiều ngược
  CHECK_EQ(cfgrules::soilRawToPct(2000, 1000, 1000), 0);    // chia 0
  for (int pct = 0; pct <= 100; pct++) {
    CHECK_EQ(cfgrules::soilRawToPct(cfgrules::soilPctToRaw(pct, 3200, 1400), 3200, 1400), pct);
    CHECK_EQ(cfgrules::soilRawToPct(cfgrules::soilPctToRaw(pct, 1300, 3300), 1300, 3300), pct);
  }
  SystemConfig c;
  cfgrules::setDefaults(c);
  CHECK_EQ(cfgrules::hotSoilThreshold(c), 52);
}

// =============================================================================
// card_list
// =============================================================================
TEST(uid_normalize) {
  char out[UID_STR_LEN];
  const char* ok[] = {"a34f129b", "A3:4F:12:9B", "A3-4F-12-9B", "  a3 4f 12 9b  ", "\"A3 4F 12 9B\""};
  for (const char* s : ok) {
    CHECK(cards::normalizeUid(s, out, sizeof(out)));
    CHECK_STR(out, "A3 4F 12 9B");
  }
  CHECK(cards::normalizeUid("04 A2 2B 1A 5C 3E 80", out, sizeof(out)));
  CHECK_STR(out, "04 A2 2B 1A 5C 3E 80");
  CHECK(cards::normalizeUid("00112233445566778899", out, sizeof(out)));
  CHECK_STR(out, "00 11 22 33 44 55 66 77 88 99");
  CHECK(!cards::normalizeUid("A3 4F 12", out, sizeof(out)));          // 3 byte
  CHECK(!cards::normalizeUid("A3 4F 12 9", out, sizeof(out)));        // lẻ
  CHECK(!cards::normalizeUid("XY 4F 12 9B", out, sizeof(out)));       // không phải hex
  CHECK(!cards::normalizeUid("0011223344556677889900", out, sizeof(out)));   // 11 byte
  CHECK(!cards::normalizeUid("", out, sizeof(out)));
  CHECK(!cards::normalizeUid(nullptr, out, sizeof(out)));
}

TEST(card_list_ops) {
  CardList l;
  cards::clear(l);
  bool added;
  CHECK(cards::add(l, "a34f129b", &added) == ErrCode::NONE);
  CHECK(added);
  CHECK(cards::add(l, "A3 4F 12 9B", &added) == ErrCode::NONE);
  CHECK(!added);   // trùng
  CHECK_EQ(l.count, 1);
  CHECK(cards::add(l, "zz") == ErrCode::BAD_UID);
  char uid[16];
  for (int i = 1; i < RFID_MAX_CARDS; i++) {
    snprintf(uid, sizeof(uid), "0000%04X", i);
    CHECK(cards::add(l, uid) == ErrCode::NONE);
  }
  CHECK_EQ(l.count, RFID_MAX_CARDS);
  CHECK(cards::add(l, "DEADBEEF") == ErrCode::CARDS_FULL);
  CHECK(cards::remove(l, "00 00 00 05") == ErrCode::NONE);
  CHECK_EQ(l.count, RFID_MAX_CARDS - 1);
  CHECK(!cards::contains(l, "00 00 00 05"));
  CHECK(cards::contains(l, "00 00 00 06"));
  CHECK_STR(l.uids[0], "A3 4F 12 9B");
  CHECK(cards::remove(l, "00 00 00 05") == ErrCode::NOT_FOUND);
  CHECK(cards::remove(l, "bad") == ErrCode::BAD_UID);
  // dữ liệu NVS hỏng
  l.count = 200;
  strcpy(l.uids[1], "garbage!!");
  cards::sanitize(l);
  CHECK(l.count <= RFID_MAX_CARDS);
  CHECK(!cards::contains(l, "garbage!!"));
  cards::loadDefaults(l);
  CHECK_EQ(l.count, 1);
  CHECK(cards::contains(l, "A3 4F 12 9B"));
}

// =============================================================================
// control_engine — AUTO
// =============================================================================
TEST(auto_soil_hysteresis_and_cooldown) {
  Fx f;
  f.tick();
  CHECK(!f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::IDLE);
  f.d.st.soilPct = 35;   // < soil_low 40
  f.tick(100);
  CHECK(f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::AUTO_SOIL);
  f.d.st.soilPct = 50;   // giữa low/high -> vẫn bơm (hysteresis)
  f.tick(1000);
  CHECK(f.d.st.pumpOn);
  f.d.st.soilPct = 65;   // >= soil_high -> tắt
  f.tick(1000);
  CHECK(!f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::IDLE);
  f.d.st.soilPct = 30;   // khô lại ngay -> đang cooldown 10 s
  f.tick(1000);
  CHECK(!f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::COOLDOWN);
  f.run(8800);
  CHECK(!f.d.st.pumpOn);
  f.run(400);
  CHECK(f.d.st.pumpOn);
}

TEST(auto_max_run_then_cooldown) {
  Fx f;
  f.d.st.soilPct = 30;
  f.tick();
  CHECK(f.d.st.pumpOn);
  f.d.st.soilPct = 36;   // tăng 6% -> không bị coi là chạy khô
  f.run(15000);
  CHECK(!f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::COOLDOWN);
  CHECK_EQ(f.d.st.dryRunCycles, 0);
  f.run(10000);
  CHECK(f.d.st.pumpOn);
}

TEST(auto_dry_run_fault_lock) {
  Fx f;
  f.d.st.soilPct = 20;   // cảm biến kẹt / hết nước: độ ẩm không tăng
  f.tick();
  for (int cycle = 1; cycle <= DRY_RUN_MAX_CYCLES; cycle++) {
    CHECK(f.d.st.pumpOn);
    f.run(15000);
    CHECK(!f.d.st.pumpOn);
    if (cycle < DRY_RUN_MAX_CYCLES) {
      CHECK(f.d.st.pumpReason == PumpReason::COOLDOWN);
      f.run(10100);
    }
  }
  CHECK(f.d.st.faultLock);
  CHECK(f.d.st.pumpReason == PumpReason::FAULT_LOCK);
  f.run(60000);
  CHECK(!f.d.st.pumpOn);   // khóa cho tới khi người dùng xác nhận
  // bật lại AUTO = xác nhận đã kiểm tra -> mở khóa
  f.setCfg(ConfigKey::AUTO_MODE, 1);
  CHECK(!f.d.st.faultLock);
  CHECK(f.d.st.pumpOn);
}

TEST(auto_dry_run_counter_resets_when_watering_ends) {
  Fx f;
  f.d.st.soilPct = 39;
  f.tick();
  f.run(15000);   // chu kỳ 1: không tăng -> đếm 1
  CHECK_EQ(f.d.st.dryRunCycles, 1);
  f.d.st.soilPct = 41;   // đất đã đủ ẩm (> soil_low) -> phiên tưới kết thúc
  f.run(11000);
  CHECK(!f.d.st.pumpOn);
  CHECK_EQ(f.d.st.dryRunCycles, 0);
}

TEST(clear_fault_command) {
  Fx f;
  f.d.st.faultLock = true;
  f.d.st.soilPct = 30;
  f.tick();
  CHECK(!f.d.st.pumpOn);
  auto r = f.cmd(CmdType::CLEAR_FAULT);
  CHECK(r.ok);
  CHECK(f.d.st.pumpOn);
}

TEST(auto_temp_trigger_no_chatter) {
  Fx f;
  f.d.st.temperature = 36;   // >= temp_high 35
  f.d.st.soilPct = 55;       // > ngưỡng giữa 52 -> chưa tưới
  f.tick();
  CHECK(!f.d.st.pumpOn);
  f.d.st.soilPct = 51;
  f.tick(100);
  CHECK(f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::AUTO_TEMP);
  f.d.st.temperature = 30;   // hết nóng giữa chừng -> vẫn tưới tới soil_high
  f.d.st.soilPct = 60;
  f.tick(1000);
  CHECK(f.d.st.pumpOn);
  f.d.st.soilPct = 65;
  f.tick(1000);
  CHECK(!f.d.st.pumpOn);
  // Nóng lại, đất 64% (ngay dưới soil_high) -> KHÔNG bật lại (thiết kế cũ sẽ dao động)
  f.d.st.temperature = 40;
  f.d.st.soilPct = 64;
  f.run(30000);
  CHECK(!f.d.st.pumpOn);
}

TEST(auto_ignores_temp_when_dht_fault) {
  Fx f;
  f.d.st.temperature = 45;
  f.d.st.faultDht = true;
  f.d.st.soilPct = 45;
  f.tick();
  CHECK(!f.d.st.pumpOn);
  f.d.st.temperature = NAN;
  f.d.st.faultDht = false;
  f.tick(100);
  CHECK(!f.d.st.pumpOn);
}

TEST(auto_soil_fault_blocks_pump) {
  Fx f;
  f.d.st.soilPct = 20;
  f.tick();
  CHECK(f.d.st.pumpOn);
  f.d.st.faultSoil = true;   // cảm biến hỏng giữa chừng -> dừng ngay
  f.tick(100);
  CHECK(!f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::FAULT_LOCK);
  f.d.st.faultSoil = false;
  f.run(10100);
  CHECK(f.d.st.pumpOn);
}

TEST(auto_waits_for_first_soil_reading) {
  Fx f;
  f.d.st.soilValid = false;
  f.d.st.soilPct = 0;
  f.tick();
  CHECK(!f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::IDLE);
}

// =============================================================================
// control_engine — MANUAL
// =============================================================================
TEST(manual_mode_pump_and_timeout) {
  Fx f;
  f.setCfg(ConfigKey::AUTO_MODE, 0);
  f.d.st.soilPct = 10;   // dù đất khô, chế độ MANUAL không tự tưới
  f.run(1000);
  CHECK(!f.d.st.pumpOn);
  auto r = f.cmd(CmdType::SET_PUMP, 1);
  CHECK(r.ok && r.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::MANUAL);
  f.run(29000);
  CHECK(f.d.st.pumpOn);
  f.run(1100);   // manual_pump_timeout_ms = 30 s
  CHECK(!f.d.st.pumpOn);
  r = f.cmd(CmdType::SET_PUMP, 1);
  CHECK(r.pumpOn);
  r = f.cmd(CmdType::SET_PUMP, 0);
  CHECK(!r.pumpOn);
}

TEST(manual_override_in_auto_mode) {
  Fx f;
  f.d.st.soilPct = 80;   // đất ướt
  f.tick();
  auto r = f.cmd(CmdType::SET_PUMP, 1);
  CHECK(r.pumpOn);
  f.run(5000);
  CHECK(f.d.st.pumpOn);   // override thắng AUTO
  CHECK(f.d.st.pumpReason == PumpReason::MANUAL);
  f.run(25100);
  CHECK(!f.d.st.pumpOn);  // hết 30 s -> AUTO quyết (đất ướt -> tắt)
  CHECK(!f.d.st.manualPumpActive);
  // chuyển lại AUTO hủy override
  f.cmd(CmdType::SET_PUMP, 1);
  CHECK(f.d.st.pumpOn);
  f.setCfg(ConfigKey::AUTO_MODE, 1);
  CHECK(!f.d.st.pumpOn);
}

TEST(manual_off_during_auto_watering_respects_cooldown) {
  Fx f;
  f.d.st.soilPct = 30;
  f.tick();
  CHECK(f.d.st.pumpOn);
  auto r = f.cmd(CmdType::SET_PUMP, 0);
  CHECK(!r.pumpOn);
  f.run(9000);
  CHECK(!f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::COOLDOWN);
  f.run(1200);
  CHECK(f.d.st.pumpOn);   // vẫn khô -> AUTO tưới lại sau cooldown
}

TEST(manual_pump_ignores_fault_lock_but_auto_does_not) {
  Fx f;
  f.d.st.faultSoil = true;
  f.d.st.soilPct = 10;
  f.tick();
  CHECK(!f.d.st.pumpOn);
  CHECK(f.cmd(CmdType::SET_PUMP, 1).pumpOn);
}

// =============================================================================
// control_engine — EMERGENCY
// =============================================================================
TEST(emergency_flame_basic) {
  Fx f;
  f.d.st.soilPct = 20;
  f.tick();
  CHECK(f.d.st.pumpOn);
  f.d.st.flameDetected = true;
  f.tick(50);
  CHECK(f.d.st.emergency);
  CHECK(ControlEngine::mode(f.d) == SystemMode::EMERGENCY);
  CHECK(f.d.st.sirenOn);
  CHECK(f.d.st.gate == GateState::OPEN);
  CHECK(f.d.st.gateReason == GateReason::EMERGENCY);
  CHECK(!f.d.st.pumpOn);   // safety_pump_on_fire mặc định false -> không bơm, dừng tưới AUTO
  auto r = f.cmd(CmdType::SET_PUMP, 1);
  CHECK(!r.ok && r.err == ErrCode::EMERGENCY_ACTIVE);
  CHECK(!f.d.st.pumpOn);
  r = f.cmd(CmdType::SET_GATE, (int)GateAction::CLOSE);
  CHECK(!r.ok && r.err == ErrCode::EMERGENCY_ACTIVE);
  CHECK(f.d.st.gate == GateState::OPEN);
  r = f.cmd(CmdType::SET_GATE, (int)GateAction::OPEN);
  CHECK(r.ok && r.gateOpen);
}

TEST(emergency_fire_pump_with_limit) {
  Fx f;
  f.setCfg(ConfigKey::SAFETY_PUMP_ON_FIRE, 1);
  f.d.st.soilPct = 90;
  f.d.st.flameDetected = true;
  f.tick(50);
  CHECK(f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::FIRE_SAFETY);
  f.run(15000);   // max_pump_run_ms vẫn áp dụng
  CHECK(!f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::COOLDOWN);
  f.run(10100);
  CHECK(f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::FIRE_SAFETY);
  // hết lửa: còn bơm tới khi thoát khẩn cấp (3 s) rồi tắt
  f.d.st.flameDetected = false;
  f.run(2900);
  CHECK(f.d.st.emergency);
  f.run(200);
  CHECK(!f.d.st.emergency);
  CHECK(!f.d.st.pumpOn);
}

TEST(emergency_fire_pump_ignores_irrigation_cooldown) {
  Fx f;
  f.setCfg(ConfigKey::SAFETY_PUMP_ON_FIRE, 1);
  f.d.st.soilPct = 30;
  f.tick();
  CHECK(f.d.st.pumpOn);
  f.d.st.soilPct = 70;   // tưới xong -> bắt đầu cooldown 10 s
  f.tick(1000);
  CHECK(!f.d.st.pumpOn);
  f.d.st.flameDetected = true;   // cháy ngay trong lúc cooldown -> phải bơm NGAY
  f.tick(100);
  CHECK(f.d.st.pumpOn);
  CHECK(f.d.st.pumpReason == PumpReason::FIRE_SAFETY);
}

TEST(emergency_gas_never_pumps) {
  Fx f;
  f.setCfg(ConfigKey::SAFETY_PUMP_ON_FIRE, 1);
  f.d.st.gasDetected = true;
  f.d.st.soilPct = 20;
  f.tick(50);
  CHECK(f.d.st.emergency);
  CHECK(!f.d.st.pumpOn);
  CHECK(f.d.st.gate == GateState::OPEN);
}

TEST(emergency_exit_hysteresis_and_gate_close) {
  Fx f;
  f.d.st.gasDetected = true;
  f.tick(50);
  CHECK(f.d.st.emergency);
  f.d.st.gasDetected = false;
  f.run(2000);
  CHECK(f.d.st.emergency);
  f.d.st.gasDetected = true;   // chập chờn -> reset bộ đếm 3 s
  f.tick(50);
  f.d.st.gasDetected = false;
  f.run(2500);
  CHECK(f.d.st.emergency);
  f.run(600);
  CHECK(!f.d.st.emergency);
  CHECK(!f.d.st.sirenOn);
  CHECK(f.d.st.gate == GateState::OPEN);   // cổng tự đóng sau gate_auto_close_ms (thoát lúc T0+3000)
  f.run(3800);                             // T0+6900
  CHECK(f.d.st.gate == GateState::OPEN);
  f.run(200);                              // T0+7100
  CHECK(f.d.st.gate == GateState::CLOSED);
  CHECK(f.d.st.gateReason == GateReason::IDLE);
}

TEST(emergency_silence_alarm) {
  Fx f;
  f.d.st.flameDetected = true;
  f.tick(50);
  CHECK(f.d.st.sirenOn);
  auto r = f.cmd(CmdType::SILENCE_ALARM, 60);
  CHECK(r.ok);
  CHECK(!f.d.st.sirenOn);
  CHECK(f.d.st.emergency);   // vẫn giám sát
  CHECK(f.d.st.alarmMuted);
  f.run(59000);
  CHECK(!f.d.st.sirenOn);
  f.run(1100);
  CHECK(f.d.st.sirenOn);   // hết 60 s -> kêu lại
  f.cmd(CmdType::SILENCE_ALARM, 5000);   // giới hạn 3600 s
  CHECK_EQ((int)(f.d.st.muteUntilMs - f.now), 3600 * 1000);
  f.cmd(CmdType::SILENCE_ALARM, 0);      // bật lại tiếng ngay
  CHECK(f.d.st.sirenOn);
}

TEST(emergency_without_auto_open_gate) {
  Fx f;
  f.setCfg(ConfigKey::AUTO_OPEN_GATE_ON_EMERGENCY, 0);
  f.d.st.flameDetected = true;
  f.tick(50);
  CHECK(f.d.st.emergency);
  CHECK(f.d.st.gate == GateState::CLOSED);
  auto r = f.cmd(CmdType::SET_GATE, (int)GateAction::OPEN);   // vẫn điều khiển tay được
  CHECK(r.ok && r.gateOpen);
  r = f.cmd(CmdType::SET_GATE, (int)GateAction::CLOSE);
  CHECK(r.ok && !r.gateOpen);
}

TEST(emergency_cancels_manual_pump) {
  Fx f;
  f.cmd(CmdType::SET_PUMP, 1);
  CHECK(f.d.st.pumpOn);
  f.d.st.flameDetected = true;
  f.tick(50);
  CHECK(!f.d.st.pumpOn);
  CHECK(!f.d.st.manualPumpActive);
  f.d.st.flameDetected = false;
  f.run(3100);
  CHECK(!f.d.st.emergency);
  CHECK(!f.d.st.pumpOn);   // không tự bật lại lệnh tay cũ
}

// =============================================================================
// control_engine — GATE / RFID
// =============================================================================
TEST(rfid_allow_opens_and_autocloses) {
  Fx f;
  f.tick();
  const uint32_t seq0 = f.d.st.beepSeq;
  auto r = f.cmd(CmdType::RFID_SCAN, 0, "a3 4f 12 9b", CmdSource::LOCAL);
  CHECK(r.ok);
  CHECK(f.d.st.gate == GateState::OPEN);
  CHECK(f.d.st.gateReason == GateReason::RFID_ALLOW);
  CHECK(f.d.st.lastUidValid);
  CHECK_STR(f.d.st.lastUid, "A3 4F 12 9B");
  CHECK_EQ(f.d.st.beepSeq, seq0 + 1);
  CHECK(f.d.st.beepPattern == BuzzerPattern::BEEP_1);
  f.run(3000);
  f.cmd(CmdType::RFID_SCAN, 0, "A3 4F 12 9B", CmdSource::LOCAL);   // quẹt lại -> gia hạn
  f.run(3500);
  CHECK(f.d.st.gate == GateState::OPEN);
  f.run(600);
  CHECK(f.d.st.gate == GateState::CLOSED);
  CHECK(f.d.st.gateReason == GateReason::IDLE);
}

TEST(rfid_deny) {
  Fx f;
  f.tick();
  const uint32_t seq0 = f.d.st.beepSeq;
  f.cmd(CmdType::RFID_SCAN, 0, "11 22 33 44", CmdSource::LOCAL);
  CHECK(f.d.st.gate == GateState::CLOSED);
  CHECK(f.d.st.gateReason == GateReason::RFID_DENY);
  CHECK(!f.d.st.lastUidValid);
  CHECK(f.d.st.beepPattern == BuzzerPattern::BEEP_3);
  CHECK_EQ(f.d.st.beepSeq, seq0 + 1);
  CHECK(f.d.st.telemetryDirty);
  f.run(4100);
  CHECK(f.d.st.gateReason == GateReason::IDLE);
  // học thẻ vừa quẹt
  auto r = f.cmd(CmdType::CARD_ADD_LAST);
  CHECK(r.ok);
  CHECK_STR(r.text, "11 22 33 44");
  CHECK(f.d.st.lastUidValid);
  CHECK(f.d.persistMask & PERSIST_CARDS);
  f.cmd(CmdType::RFID_SCAN, 0, "11223344", CmdSource::LOCAL);
  CHECK(f.d.st.gate == GateState::OPEN);
}

TEST(rfid_access_events) {
  Fx f;
  f.tick();
  const AccessLog& al = f.d.access;
  f.cmd(CmdType::RFID_SCAN, 0, "A3 4F 12 9B", CmdSource::LOCAL);
  f.cmd(CmdType::RFID_SCAN, 0, "A3 4F 12 9B", CmdSource::LOCAL);   // cùng thẻ 2 lần -> 2 sự kiện
  f.cmd(CmdType::RFID_SCAN, 0, "11223344", CmdSource::LOCAL);
  f.cmd(CmdType::RFID_SCAN, 0, "zz", CmdSource::LOCAL);            // UID hỏng -> không ghi
  CHECK_EQ(al.count, 3);
  CHECK(al.items[0].allowed && al.items[1].allowed && !al.items[2].allowed);
  CHECK_STR(al.items[2].uid, "11 22 33 44");
  // Đầy hàng đợi: giữ các lần gần nhất
  char uid[16];
  for (int i = 0; i < ACCESS_EVENT_QUEUE; i++) {
    snprintf(uid, sizeof(uid), "AA BB CC %02X", i);
    f.cmd(CmdType::RFID_SCAN, 0, uid, CmdSource::LOCAL);
  }
  CHECK_EQ(al.count, ACCESS_EVENT_QUEUE);
  CHECK_STR(al.items[al.head].uid, "AA BB CC 00");
  CHECK_STR(al.items[(al.head + al.count - 1) % ACCESS_EVENT_QUEUE].uid, uid);
  // JSON, kể cả khi millis() tràn
  AccessEvent e = al.items[al.head];
  e.atMs = 0xFFFFFFFFu - 99;
  char buf[128];
  CHECK(cloudproto::buildAccessEvent(e, 100, buf, sizeof(buf)) > 0);
  CHECK_STR(buf, R"({"access_event":{"uid":"AA BB CC 00","ok":false,"age_ms":200}})");
}

TEST(rfid_keeps_manual_held_gate) {
  Fx f;
  f.cmd(CmdType::SET_GATE, (int)GateAction::OPEN);
  f.cmd(CmdType::RFID_SCAN, 0, "A3 4F 12 9B", CmdSource::LOCAL);
  f.run(20000);
  CHECK(f.d.st.gate == GateState::OPEN);   // OPEN giữ nguyên, không bị đổi thành tự đóng
}

TEST(gate_manual_actions) {
  Fx f;
  auto r = f.cmd(CmdType::SET_GATE, (int)GateAction::PULSE);
  CHECK(r.ok && r.gateOpen);
  f.run(4100);
  CHECK(f.d.st.gate == GateState::CLOSED);
  r = f.cmd(CmdType::SET_GATE, (int)GateAction::OPEN);
  f.run(60000);
  CHECK(f.d.st.gate == GateState::OPEN);
  r = f.cmd(CmdType::SET_GATE, (int)GateAction::CLOSE);
  CHECK(r.ok && !r.gateOpen);
  CHECK(f.d.st.gateReason == GateReason::MANUAL);
  r = f.cmd(CmdType::SET_GATE, 99);
  CHECK(!r.ok && r.err == ErrCode::BAD_PARAM);
}

TEST(card_commands) {
  Fx f;
  auto r = f.cmd(CmdType::CARD_ADD, 0, "de ad be ef");
  CHECK(r.ok);
  CHECK_EQ(r.value1, 2);
  r = f.cmd(CmdType::CARD_ADD, 0, "xx");
  CHECK(!r.ok && r.err == ErrCode::BAD_UID);
  r = f.cmd(CmdType::CARD_REMOVE, 0, "DE AD BE EF");
  CHECK(r.ok);
  CHECK_EQ(r.value1, 1);
  r = f.cmd(CmdType::CARD_REMOVE, 0, "DE AD BE EF");
  CHECK(!r.ok && r.err == ErrCode::NOT_FOUND);
  r = f.cmd(CmdType::CARD_ADD_LAST);
  CHECK(!r.ok && r.err == ErrCode::NO_LAST_UID);
  r = f.cmd(CmdType::CARD_CLEAR);
  CHECK(r.ok);
  CHECK_EQ(f.d.cards.count, 0);
}

// =============================================================================
// control_engine — CONFIG / SHADOW / TELEMETRY
// =============================================================================
TEST(config_shadow_and_persist) {
  Fx f;
  const uint32_t seq = f.d.configSeq;
  f.setCfg(ConfigKey::SOIL_LOW, 30, /*shared=*/true);
  CHECK_EQ(f.d.cfg.soilLow, 30);
  CHECK(f.d.shadow.validMask & (1u << (int)ConfigKey::SOIL_LOW));
  CHECK(f.d.shadow.values[(int)ConfigKey::SOIL_LOW] == 30);
  CHECK(f.d.persistMask & PERSIST_CONFIG);
  CHECK(f.d.persistMask & PERSIST_SHADOW);
  CHECK_EQ(f.d.configSeq, seq + 1);
  f.d.persistMask = 0;
  f.setCfg(ConfigKey::SOIL_LOW, 35, /*shared=*/false);   // đổi local: KHÔNG chạm shadow
  CHECK_EQ(f.d.cfg.soilLow, 35);
  CHECK(f.d.shadow.values[(int)ConfigKey::SOIL_LOW] == 30);
  CHECK(f.d.persistMask == PERSIST_CONFIG);
  f.d.persistMask = 0;
  f.setCfg(ConfigKey::SOIL_LOW, 35);   // không đổi -> không ghi NVS
  CHECK(f.d.persistMask == 0);
  CHECK_EQ(f.d.configSeq, seq + 2);
}

TEST(shared_auto_mode_same_value_keeps_override) {
  Fx f;
  f.cmd(CmdType::SET_PUMP, 1);
  CHECK(f.d.st.manualPumpActive);
  f.setCfg(ConfigKey::AUTO_MODE, 1, /*shared=*/true);    // attribute đồng bộ, giá trị không đổi
  CHECK(f.d.st.manualPumpActive);
  f.setCfg(ConfigKey::AUTO_MODE, 1, /*shared=*/false);   // lệnh setAutoMode rõ ràng
  CHECK(!f.d.st.manualPumpActive);
}

TEST(reset_config) {
  Fx f;
  f.setCfg(ConfigKey::SOIL_LOW, 20, true);
  f.setCfg(ConfigKey::GAS_THRESHOLD, 900);
  auto r = f.cmd(CmdType::RESET_CONFIG);
  CHECK(r.ok);
  CHECK_EQ(f.d.cfg.soilLow, 40);
  CHECK_EQ(f.d.cfg.gasThreshold, 1800);
  CHECK_EQ(f.d.shadow.validMask, 0);
  CHECK(f.d.persistMask & PERSIST_CONFIG);
}

TEST(telemetry_dirty_only_on_change) {
  Fx f;
  f.tick();
  f.d.st.telemetryDirty = false;
  f.run(5000);
  CHECK(!f.d.st.telemetryDirty);   // không có gì đổi
  f.d.st.soilPct = 20;
  f.tick(100);
  CHECK(f.d.st.telemetryDirty);    // bơm bật
}

TEST(millis_overflow_safe) {
  Fx f;
  f.now = 0xFFFFFFFFu - 5000;   // 5 s trước khi millis() tràn
  f.d.st.soilPct = 30;
  f.tick();
  CHECK(f.d.st.pumpOn);
  f.d.st.soilPct = 36;
  f.run(14000);   // vượt qua mốc tràn
  CHECK(f.d.st.pumpOn);
  f.run(1100);
  CHECK(!f.d.st.pumpOn);   // vẫn tắt đúng 15 s
  f.cmd(CmdType::SET_GATE, (int)GateAction::PULSE);
  f.now = 0xFFFFFFFFu - 1000;
  f.cmd(CmdType::SET_GATE, (int)GateAction::PULSE);
  f.run(3900);
  CHECK(f.d.st.gate == GateState::OPEN);
  f.run(200);
  CHECK(f.d.st.gate == GateState::CLOSED);
}

// =============================================================================
// cloud_protocol
// =============================================================================
TEST(telemetry_contract) {
  Fx f;
  f.d.st.temperature = 29.47f;
  f.d.st.humidity = 68.0f;
  f.d.st.soilPct = 42;
  f.d.st.soilRaw = 2450;
  f.d.st.gasRaw = 620;
  f.d.st.rssi = -58;
  strcpy(f.d.st.lastUid, "A3 4F 12 9B");
  f.d.st.lastUidValid = true;
  char buf[MQTT_MAX_PAYLOAD];
  size_t n = cloudproto::buildTelemetry(f.d, 128, buf, sizeof(buf));
  CHECK(n > 0);
  JsonDocument d = parse(buf);
  for (const char* k : {"temperature", "humidity", "soil_moisture", "soil_raw", "gas_raw", "gas_detected",
                        "flame_detected", "pump_state", "pump_reason", "gate_state", "gate_reason", "auto_mode",
                        "emergency", "alarm_active", "last_uid", "last_uid_valid", "sensor_fault_dht",
                        "sensor_fault_soil", "uptime_s", "rssi"})
    CHECK(!d[k].isNull());
  CHECK(std::fabs(d["temperature"].as<double>() - 29.5) < 1e-9);
  CHECK_EQ(d["soil_moisture"].as<int>(), 42);
  CHECK_STR(d["pump_reason"].as<const char*>(), "IDLE");
  CHECK_STR(d["gate_state"].as<const char*>(), "CLOSED");
  CHECK_STR(d["mode"].as<const char*>(), "AUTO");
  CHECK(d["auto_mode"].is<bool>());
  CHECK(d["sim_active"].isNull());
  // NaN không bao giờ xuất hiện trong JSON
  f.d.st.temperature = NAN;
  f.d.st.humidity = NAN;
  f.d.st.lastUid[0] = 0;
  f.d.st.gasRaw = -1;
  n = cloudproto::buildTelemetry(f.d, 1, buf, sizeof(buf));
  CHECK(std::string(buf).find("NaN") == std::string::npos);
  d = parse(buf);
  CHECK(d["temperature"].isNull());
  CHECK(d["last_uid"].isNull());
  CHECK(d["gas_raw"].isNull());
  // buffer quá nhỏ -> trả 0 (không cắt cụt JSON)
  CHECK_EQ(cloudproto::buildTelemetry(f.d, 1, buf, 50), (size_t)0);
}

TEST(payload_sizes_fit_mqtt_buffer) {
  Fx f;
  cards::clear(f.d.cards);
  char uid[32];
  for (int i = 0; i < RFID_MAX_CARDS; i++) {
    snprintf(uid, sizeof(uid), "%02X112233445566778899", i);
    cards::add(f.d.cards, uid);
  }
  strcpy(f.d.st.lastUid, "00 11 22 33 44 55 66 77 88 99");
  f.d.st.temperature = -40.5f;
  f.d.st.humidity = 100;
  f.d.st.simActive = true;
  char buf[MQTT_MAX_PAYLOAD];
  size_t worst = 0;
  for (auto g : {cloudproto::RpcGetter::SYSTEM_STATE, cloudproto::RpcGetter::LIST_CARDS, cloudproto::RpcGetter::CONFIG}) {
    size_t n = cloudproto::buildGetterResponse(g, f.d, 4000000000u, buf, sizeof(buf));
    CHECK(n > 0);
    worst = std::max(worst, n);
  }
  cloudproto::DeviceInfo info{"1.1.0", "esp32doit-devkit-v1", "24:6F:28:AB:CD:EF", "192.168.100.200", 4000000000u, -100};
  size_t n = cloudproto::buildClientAttributes(f.d, info, buf, sizeof(buf));
  CHECK(n > 0);
  worst = std::max(worst, n);
  n = cloudproto::buildTelemetry(f.d, 4000000000u, buf, sizeof(buf));
  CHECK(n > 0);
  worst = std::max(worst, n);
  printf("  (payload lon nhat = %zu / %d byte)\n", worst, MQTT_MAX_PAYLOAD);
  CHECK(worst < (size_t)MQTT_MAX_PAYLOAD);
}

TEST(rpc_decode_bool_variants) {
  for (const char* j : {R"({"method":"setPump","params":true})", R"({"method":"setPump","params":"true"})",
                        R"({"method":"setPump","params":1})", R"({"method":"setPump","params":{"value":true}})",
                        R"({"method":"setPump","params":"ON"})"}) {
    auto d = rpc(j);
    CHECK(d.kind == cloudproto::RpcKind::COMMAND);
    CHECK(d.cmd.type == CmdType::SET_PUMP);
    CHECK_EQ(d.cmd.arg, 1);
    CHECK_EQ(d.cmd.rpcId, 7);
    CHECK(d.cmd.source == CmdSource::CLOUD);
  }
  auto d = rpc(R"({"method":"setPump","params":false})");
  CHECK_EQ(d.cmd.arg, 0);
  d = rpc(R"({"method":"setPump","params":"maybe"})");
  CHECK(d.kind == cloudproto::RpcKind::ERROR);
  CHECK(d.err == ErrCode::BAD_PARAM);
  d = rpc(R"({"method":"setAutoMode","params":false})");
  CHECK(d.kind == cloudproto::RpcKind::COMMAND);
  CHECK(d.cmd.type == CmdType::SET_CONFIG);
  CHECK(d.cmd.method == RpcMethod::SET_AUTO_MODE);
  CHECK(cfgrules::patchHas(d.cmd.patch, ConfigKey::AUTO_MODE));
  CHECK(d.cmd.patch.values[(int)ConfigKey::AUTO_MODE] == 0);
  CHECK(!d.cmd.patch.fromSharedAttr);
}

TEST(rpc_decode_gate) {
  struct { const char* j; GateAction a; } cases[] = {
      {R"({"method":"setGate","params":"OPEN"})", GateAction::OPEN},
      {R"({"method":"setGate","params":"close"})", GateAction::CLOSE},
      {R"({"method":"setGate","params":"PULSE"})", GateAction::PULSE},
      {R"({"method":"setGate","params":true})", GateAction::PULSE},
      {R"({"method":"setGate","params":false})", GateAction::CLOSE},
      {R"({"method":"setGate","params":{"value":"OPEN"}})", GateAction::OPEN},
  };
  for (auto& c : cases) {
    auto d = rpc(c.j);
    CHECK(d.kind == cloudproto::RpcKind::COMMAND);
    CHECK(d.cmd.type == CmdType::SET_GATE);
    CHECK(d.cmd.arg == (int)c.a);
  }
  CHECK(rpc(R"({"method":"setGate","params":"SIDEWAYS"})").kind == cloudproto::RpcKind::ERROR);
}

TEST(rpc_decode_misc) {
  auto d = rpc(R"({"method":"silenceAlarm","params":60})");
  CHECK(d.cmd.type == CmdType::SILENCE_ALARM && d.cmd.arg == 60);
  d = rpc(R"({"method":"silenceAlarm","params":true})");
  CHECK(d.cmd.arg == DEFAULT_SILENCE_S);
  d = rpc(R"({"method":"silenceAlarm","params":false})");
  CHECK(d.cmd.arg == 0);
  d = rpc(R"({"method":"silenceAlarm","params":{}})");
  CHECK(d.cmd.arg == DEFAULT_SILENCE_S);
  d = rpc(R"({"method":"silenceAlarm"})");
  CHECK(d.kind == cloudproto::RpcKind::COMMAND && d.cmd.arg == DEFAULT_SILENCE_S);
  d = rpc(R"({"method":"addCard","params":"de:ad:be:ef"})");
  CHECK(d.cmd.type == CmdType::CARD_ADD);
  CHECK_STR(d.cmd.text, "DE AD BE EF");
  d = rpc(R"({"method":"removeCard","params":{"uid":"A3 4F 12 9B"}})");
  CHECK(d.cmd.type == CmdType::CARD_REMOVE);
  d = rpc(R"({"method":"addCard","params":"hello"})");
  CHECK(d.kind == cloudproto::RpcKind::ERROR && d.err == ErrCode::BAD_UID);
  d = rpc(R"({"method":"calibrateSoil","params":{"dry":3300,"wet":1400}})");
  CHECK(d.cmd.type == CmdType::SET_CONFIG && d.cmd.method == RpcMethod::CALIBRATE_SOIL);
  CHECK(d.cmd.patch.values[(int)ConfigKey::SOIL_ADC_DRY] == 3300);
  CHECK(d.cmd.patch.values[(int)ConfigKey::SOIL_ADC_WET] == 1400);
  d = rpc(R"({"method":"calibrateSoil","params":"{\"dry\":\"3000\",\"wet\":1500}"})");   // params dạng chuỗi JSON
  CHECK(d.kind == cloudproto::RpcKind::COMMAND);
  CHECK(d.cmd.patch.values[(int)ConfigKey::SOIL_ADC_DRY] == 3000);
  d = rpc(R"({"method":"calibrateSoil","params":{"dry":3300}})");
  CHECK(d.kind == cloudproto::RpcKind::ERROR);
  d = rpc(R"({"method":"setConfig","params":{"soil_low":33,"temp_high":"31.5","bogus":1,"safety_pump_on_fire":true}})");
  CHECK(d.kind == cloudproto::RpcKind::COMMAND);
  CHECK(cfgrules::patchHas(d.cmd.patch, ConfigKey::SOIL_LOW));
  CHECK(cfgrules::patchHas(d.cmd.patch, ConfigKey::TEMP_HIGH));
  CHECK(cfgrules::patchHas(d.cmd.patch, ConfigKey::SAFETY_PUMP_ON_FIRE));
  CHECK(std::fabs(d.cmd.patch.values[(int)ConfigKey::TEMP_HIGH] - 31.5f) < 0.01f);
  d = rpc(R"({"method":"setConfig","params":{"bogus":1}})");
  CHECK(d.kind == cloudproto::RpcKind::ERROR);
  d = rpc(R"({"method":"clearFault","params":{}})");
  CHECK(d.cmd.type == CmdType::CLEAR_FAULT);
  d = rpc(R"({"method":"doMagic","params":{}})");
  CHECK(d.kind == cloudproto::RpcKind::ERROR && d.err == ErrCode::UNKNOWN_METHOD);
  d = rpc("not json at all");
  CHECK(d.kind == cloudproto::RpcKind::ERROR);
  d = rpc(R"({"method":"getAutoMode","params":{}})");
  CHECK(d.kind == cloudproto::RpcKind::GETTER && d.getter == cloudproto::RpcGetter::AUTO_MODE);
  for (const char* m : {"getPumpState", "getGateState", "getSystemState", "listCards", "getConfig"}) {
    std::string j = std::string(R"({"method":")") + m + R"(","params":{}})";
    CHECK(rpc(j.c_str()).kind == cloudproto::RpcKind::GETTER);
  }
}

TEST(rpc_getter_responses) {
  Fx f;
  f.cmd(CmdType::SET_GATE, (int)GateAction::OPEN);
  char buf[MQTT_MAX_PAYLOAD];
  cloudproto::buildGetterResponse(cloudproto::RpcGetter::AUTO_MODE, f.d, 1, buf, sizeof(buf));
  CHECK_STR(buf, "true");
  cloudproto::buildGetterResponse(cloudproto::RpcGetter::PUMP_STATE, f.d, 1, buf, sizeof(buf));
  CHECK_STR(buf, "false");
  cloudproto::buildGetterResponse(cloudproto::RpcGetter::GATE_STATE, f.d, 1, buf, sizeof(buf));
  CHECK_STR(buf, "true");
  cloudproto::buildGetterResponse(cloudproto::RpcGetter::LIST_CARDS, f.d, 1, buf, sizeof(buf));
  CHECK_STR(buf, "[\"A3 4F 12 9B\"]");
  cloudproto::buildGetterResponse(cloudproto::RpcGetter::CONFIG, f.d, 1, buf, sizeof(buf));
  JsonDocument d = parse(buf);
  CHECK_EQ(d["soil_low"].as<int>(), 40);
  CHECK(d["auto_mode"].as<bool>());
  cloudproto::buildGetterResponse(cloudproto::RpcGetter::SYSTEM_STATE, f.d, 1, buf, sizeof(buf));
  d = parse(buf);
  CHECK_STR(d["gate_state"].as<const char*>(), "OPEN");
  CHECK(!d["fault_lock"].isNull());
}

TEST(rpc_command_responses) {
  char buf[MQTT_MAX_PAYLOAD];
  CommandResult r;
  memset(&r, 0, sizeof(r));
  r.ok = true;
  r.method = RpcMethod::SET_PUMP;
  r.pumpOn = true;
  cloudproto::buildCommandResponse(r, buf, sizeof(buf));
  CHECK_STR(buf, R"({"ok":true,"pump_state":true})");
  r.method = RpcMethod::SET_AUTO_MODE;
  r.autoMode = false;
  cloudproto::buildCommandResponse(r, buf, sizeof(buf));
  CHECK_STR(buf, R"({"ok":true,"auto_mode":false})");
  r.method = RpcMethod::SET_GATE;
  r.ok = false;
  r.err = ErrCode::EMERGENCY_ACTIVE;
  r.gateOpen = true;
  cloudproto::buildCommandResponse(r, buf, sizeof(buf));
  CHECK_STR(buf, R"({"ok":false,"error":"EMERGENCY_ACTIVE","gate_state":"OPEN"})");
  cloudproto::buildError(ErrCode::UNKNOWN_METHOD, buf, sizeof(buf));
  CHECK_STR(buf, R"({"ok":false,"error":"UNKNOWN_METHOD"})");
}

TEST(shared_attributes_decode_and_shadow) {
  ConfigShadow sh;
  memset(&sh, 0, sizeof(sh));
  ConfigPatch p;
  // Cập nhật đẩy (dạng phẳng)
  const char* push = R"({"soil_low":35,"auto_mode":false,"temp_high":"33.5","soil_adc_dry":100,"unknown":5})";
  CHECK(cloudproto::decodeSharedAttributes(push, strlen(push), false, sh, p));
  CHECK(p.fromSharedAttr);
  CHECK(cfgrules::patchHas(p, ConfigKey::SOIL_LOW));
  CHECK(cfgrules::patchHas(p, ConfigKey::AUTO_MODE));
  CHECK(p.values[(int)ConfigKey::AUTO_MODE] == 0);
  CHECK(cfgrules::patchHas(p, ConfigKey::TEMP_HIGH));
  CHECK(!cfgrules::patchHas(p, ConfigKey::SOIL_ADC_DRY));   // không phải shared key
  // Phản hồi đồng bộ: giá trị bằng shadow -> bỏ qua (giữ thay đổi local)
  sh.validMask = (1u << (int)ConfigKey::SOIL_LOW) | (1u << (int)ConfigKey::AUTO_MODE);
  sh.values[(int)ConfigKey::SOIL_LOW] = 35;
  sh.values[(int)ConfigKey::AUTO_MODE] = 1;
  const char* resp = R"({"shared":{"soil_low":35,"auto_mode":false,"gas_threshold":1500}})";
  CHECK(cloudproto::decodeSharedAttributes(resp, strlen(resp), true, sh, p));
  CHECK(!cfgrules::patchHas(p, ConfigKey::SOIL_LOW));        // không đổi trên Cloud
  CHECK(cfgrules::patchHas(p, ConfigKey::AUTO_MODE));        // Cloud đổi khi thiết bị offline
  CHECK(cfgrules::patchHas(p, ConfigKey::GAS_THRESHOLD));    // chưa từng thấy
  // Phản hồi rỗng
  const char* empty = R"({"client":{},"shared":{}})";
  CHECK(!cloudproto::decodeSharedAttributes(empty, strlen(empty), true, sh, p));
  const char* empty2 = "{}";
  CHECK(!cloudproto::decodeSharedAttributes(empty2, strlen(empty2), true, sh, p));
  // Kiểu sai bị bỏ qua, JSON hỏng không crash
  const char* bad = R"({"soil_low":"abc","auto_mode":"maybe","deleted":["x"]})";
  CHECK(!cloudproto::decodeSharedAttributes(bad, strlen(bad), false, sh, p));
  const char* broken = R"({"soil_low":)";
  CHECK(!cloudproto::decodeSharedAttributes(broken, strlen(broken), false, sh, p));
}

TEST(attribute_request_payload) {
  char buf[512];
  size_t n = cloudproto::buildAttributeRequest(buf, sizeof(buf));
  CHECK(n > 0);
  JsonDocument d = parse(buf);
  std::string keys = d["sharedKeys"].as<const char*>();
  CHECK(keys.find("auto_mode,soil_low,soil_high,temp_high,gas_threshold") == 0);
  CHECK(keys.find(' ') == std::string::npos);
}

TEST(engine_log_messages) {
  g_logs.clear();
  Fx f;
  f.d.st.soilPct = 10;
  f.tick();
  CHECK(!g_logs.empty());
  CHECK(g_logs.back().find("BOM BAT") != std::string::npos);
}

// =============================================================================
int main() {
  for (auto& t : registry()) {
    g_test = t.name;
    const int before = g_fails;
    t.fn();
    printf("%s %s\n", g_fails == before ? "[PASS]" : "[FAIL]", t.name);
  }
  printf("\n==> %zu test, %d check, %d loi\n", registry().size(), g_checks, g_fails);
  return g_fails ? 1 : 0;
}
