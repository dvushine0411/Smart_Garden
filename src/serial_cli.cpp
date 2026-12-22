#include "serial_cli.h"
#include "app_state.h"
#include "config_rules.h"
#include "card_list.h"
#include "cloud_protocol.h"
#include "sensor_manager.h"
#include "actuator_manager.h"
#include "rfid_manager.h"
#include <stdarg.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <ctype.h>
#include <math.h>

namespace cli {

namespace {

char lineBuf[128];
size_t lineLen = 0;
bool overflow = false;

// In 1 dòng nguyên tử
void out(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void out(const char* fmt, ...) {
  char buf[200];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
  va_end(ap);
  if (n < 0) return;
  size_t len = (size_t)n > sizeof(buf) - 2 ? sizeof(buf) - 2 : (size_t)n;
  buf[len++] = '\n';
  Serial.write((const uint8_t*)buf, len);
}

bool eq(const char* a, const char* b) { return a && b && strcasecmp(a, b) == 0; }

char* nextTok(char*& p) {
  while (*p == ' ' || *p == '\t') p++;
  if (!*p) return nullptr;
  char* s = p;
  while (*p && *p != ' ' && *p != '\t') p++;
  if (*p) *p++ = '\0';
  return s;
}

char* rest(char* p) {
  while (*p == ' ' || *p == '\t') p++;
  return p;
}

bool parseFloat(const char* s, float& v) {
  if (!s || !*s) return false;
  char* end;
  v = strtof(s, &end);
  return *end == '\0' && !isnan(v);
}

void send(ControlCommand& c) {
  c.source = CmdSource::SERIAL_CLI;
  if (!sendCommand(c, 50)) out("[CLI] LOI: hang doi lenh day, thu lai");
}

void sendSimple(CmdType t, int32_t arg = 0, const char* text = nullptr) {
  ControlCommand c;
  cloudproto::makeCommand(c, t, CmdSource::SERIAL_CLI);
  c.arg = arg;
  if (text) strncpy(c.text, text, UID_STR_LEN - 1);
  send(c);
}

void sendConfig(ConfigKey k, float v) {
  ControlCommand c;
  cloudproto::makeCommand(c, CmdType::SET_CONFIG, CmdSource::SERIAL_CLI);
  cfgrules::patchSet(c.patch, k, v);
  send(c);
}

void printConfig(const SystemConfig& cfg) {
  for (int i = 0; i < CONFIG_KEY_COUNT; i++) {
    const ConfigKeyInfo& ki = cfgrules::info((ConfigKey)i);
    const float v = cfgrules::get(cfg, ki.key);
    if (ki.kind == KeyKind::FLOAT) out("  %-28s = %.1f   [%.0f..%.0f]", ki.name, v, ki.minVal, ki.maxVal);
    else if (ki.kind == KeyKind::BOOL) out("  %-28s = %s", ki.name, v != 0 ? "true" : "false");
    else out("  %-28s = %ld   [%.0f..%.0f]", ki.name, (long)v, ki.minVal, ki.maxVal);
  }
}

void printStatus() {
  SharedData d;
  snapshot(d);
  const SystemState& s = d.st;
  out("================ TRANG THAI (uptime %lu s) ================", (unsigned long)(millis() / 1000));
  out("Che do      : %s%s", modeName(ControlEngine::mode(d)), s.simActive ? "   [DANG GIA LAP CAM BIEN]" : "");
  if (isnan(s.temperature)) out("DHT         : %s", s.faultDht ? "LOI (kiem tra day DATA/nguon)" : "chua co so lieu");
  else out("DHT         : %.1f C, %.1f %%%s", s.temperature, s.humidity, s.faultDht ? " (LOI)" : "");
  out("Dat         : %ld %% (raw %ld, kho=%ld uot=%ld)%s", (long)s.soilPct, (long)s.soilRaw, (long)d.cfg.soilAdcDry,
      (long)d.cfg.soilAdcWet, s.faultSoil ? "  LOI CAM BIEN" : (s.soilValid ? "" : "  (chua co so lieu)"));
  out("Gas MQ-2    : raw %ld / nguong %ld -> %s%s", (long)s.gasRaw, (long)d.cfg.gasThreshold,
      s.gasDetected ? "PHAT HIEN" : "binh thuong", s.gasWarmup ? " (dang lam nong)" : "");
  out("Lua         : %s", s.flameDetected ? "PHAT HIEN" : "khong");
  out("Bom         : %s (%s)%s  relay=%s%s", s.pumpOn ? "BAT" : "TAT", pumpReasonName(s.pumpReason),
      s.faultLock ? " FAULT_LOCK" : "", actuators::pumpIsOn() ? "ON" : "OFF",
      actuators::pumpHardTripped() ? " (CHOT CHAN CUNG)" : "");
  out("Cong        : %s (%s) servo=%d deg", gateStateName(s.gate), gateReasonName(s.gateReason), actuators::servoAngle());
  out("Bao dong    : %s%s", s.emergency ? "DANG BAO DONG" : "khong", s.alarmMuted ? " (tat tieng)" : "");
  out("RFID        : %s (ver 0x%02X), the cuoi: %s %s, %d the dang ky", rfid::ready() ? "san sang" : "KHONG THAY",
      rfid::version(), s.lastUid[0] ? s.lastUid : "-", s.lastUid[0] ? (s.lastUidValid ? "(hop le)" : "(tu choi)") : "",
      d.cards.count);
  out("Ket noi     : WiFi=%s MQTT=%s RSSI=%ld", s.wifiConnected ? "OK" : "--", s.mqttConnected ? "OK" : "--", (long)s.rssi);
  out("Nguong      : soil %ld..%ld %%, nong>=%.1f C (tuoi som khi dat<%ld%%), gas>=%ld", (long)d.cfg.soilLow,
      (long)d.cfg.soilHigh, d.cfg.tempHigh, (long)cfgrules::hotSoilThreshold(d.cfg), (long)d.cfg.gasThreshold);
  out("He thong    : heap %lu B (min %lu B), stack con: safety=%u env=%u cloud=%u", (unsigned long)ESP.getFreeHeap(),
      (unsigned long)ESP.getMinFreeHeap(), g_safetyTask ? (unsigned)uxTaskGetStackHighWaterMark(g_safetyTask) : 0,
      g_envTask ? (unsigned)uxTaskGetStackHighWaterMark(g_envTask) : 0,
      g_cloudTask ? (unsigned)uxTaskGetStackHighWaterMark(g_cloudTask) : 0);
}

void handleSim(char* p) {
#if ENABLE_SIM_COMMANDS
  char* what = nextTok(p);
  char* val = nextTok(p);
  sensors::SimState s = sensors::simGet();
  const bool off = eq(val, "off");
  float f = 0;
  if (!what) {
    out("[SIM] soil=%ld temp=%.1f hum=%.1f flame=%d gas=%ld dht_fail=%d", (long)s.soilPct, s.temp, s.hum, s.flame,
        (long)s.gasRaw, s.dhtFail);
    return;
  }
  if (eq(what, "off")) { sensors::simClear(); out("[SIM] Da tat toan bo gia lap"); return; }
  if (eq(what, "card")) {
    char norm[UID_STR_LEN];
    char* uid = val ? val : (char*)"";
    // ghép lại phần còn lại (UID có dấu cách)
    char full[64];
    snprintf(full, sizeof(full), "%s %s", uid, rest(p));
    if (!cards::normalizeUid(full, norm, sizeof(norm))) { out("[SIM] UID khong hop le"); return; }
    sendSimple(CmdType::RFID_SCAN, 0, norm);
    return;
  }
  if (!val) { out("[SIM] Thieu gia tri. Vd: sim soil 25 | sim soil off"); return; }
  if (eq(what, "dht")) {
    s.dhtFail = eq(val, "fail");
  } else if (!off && !parseFloat(val, f)) {
    out("[SIM] Gia tri khong hop le: %s", val);
    return;
  } else if (eq(what, "soil")) {
    s.soilPct = off ? -1 : (int32_t)constrain(f, 0.0f, 100.0f);
  } else if (eq(what, "temp")) {
    s.temp = off ? NAN : f;
  } else if (eq(what, "hum")) {
    s.hum = off ? NAN : f;
  } else if (eq(what, "flame")) {
    s.flame = off ? -1 : (f != 0 ? 1 : 0);
  } else if (eq(what, "gas")) {
    s.gasRaw = off ? -1 : (int32_t)constrain(f, 0.0f, 4095.0f);
  } else {
    out("[SIM] Khong ro '%s'. Dung: soil|temp|hum|flame|gas|dht|card|off", what);
    return;
  }
  sensors::simSet(s);
  out("[SIM] OK %s = %s", what, val);
#else
  (void)p;
  out("[CLI] Lenh sim bi tat (ENABLE_SIM_COMMANDS=0)");
#endif
}

void handleCard(char* p) {
  char* sub = nextTok(p);
  if (eq(sub, "add")) {
    char* uid = rest(p);
    char norm[UID_STR_LEN];
    if (!cards::normalizeUid(uid, norm, sizeof(norm))) { out("[CLI] UID khong hop le. Vd: card add A3 4F 12 9B"); return; }
    sendSimple(CmdType::CARD_ADD, 0, norm);
  } else if (eq(sub, "add-last")) {
    sendSimple(CmdType::CARD_ADD_LAST);
  } else if (eq(sub, "rm") || eq(sub, "remove")) {
    char* uid = rest(p);
    char norm[UID_STR_LEN];
    if (!cards::normalizeUid(uid, norm, sizeof(norm))) { out("[CLI] UID khong hop le"); return; }
    sendSimple(CmdType::CARD_REMOVE, 0, norm);
  } else if (eq(sub, "list")) {
    SharedData d;
    snapshot(d);
    out("[CLI] %d/%d the:", d.cards.count, RFID_MAX_CARDS);
    for (int i = 0; i < d.cards.count; i++) out("  %d. %s", i + 1, d.cards.uids[i]);
  } else if (eq(sub, "clear")) {
    sendSimple(CmdType::CARD_CLEAR);
  } else {
    out("[CLI] Dung: card add <UID> | card add-last | card rm <UID> | card list | card clear");
  }
}

}  // namespace

void printHelp() {
  out("---------------- LENH SERIAL ----------------");
  out("status | config | help");
  out("auto on|off            pump on|off          gate open|close|pulse");
  out("calib dry|wet          (de cam bien ngoai khong khi / nhung nuoc roi go)");
  out("card add <UID> | card add-last | card rm <UID> | card list | card clear");
  out("set <khoa> <gia_tri>   (vd: set soil_low 35; go 'config' de xem danh sach khoa)");
  out("alarm mute [giay] | alarm unmute | fault clear | reset-config | reboot");
#if ENABLE_SIM_COMMANDS
  out("sim soil <%%>|temp <C>|hum <%%>|flame 0/1|gas <raw>|dht fail/ok|card <UID>|<x> off|off");
#endif
}

void handleLine(char* line) {
  char* p = line;
  char* cmd = nextTok(p);
  if (!cmd) return;
  char* a1;

  if (eq(cmd, "help") || eq(cmd, "?")) { printHelp(); return; }
  if (eq(cmd, "status") || eq(cmd, "s")) { printStatus(); return; }
  if (eq(cmd, "config")) { SharedData d; snapshot(d); out("[CLI] Cau hinh hien tai:"); printConfig(d.cfg); return; }

  if (eq(cmd, "auto")) {
    a1 = nextTok(p);
    if (eq(a1, "on")) sendConfig(ConfigKey::AUTO_MODE, 1);
    else if (eq(a1, "off")) sendConfig(ConfigKey::AUTO_MODE, 0);
    else out("[CLI] Dung: auto on|off");
    return;
  }
  if (eq(cmd, "pump")) {
    a1 = nextTok(p);
    if (eq(a1, "on")) sendSimple(CmdType::SET_PUMP, 1);
    else if (eq(a1, "off")) sendSimple(CmdType::SET_PUMP, 0);
    else out("[CLI] Dung: pump on|off");
    return;
  }
  if (eq(cmd, "gate")) {
    a1 = nextTok(p);
    if (eq(a1, "open")) sendSimple(CmdType::SET_GATE, (int32_t)GateAction::OPEN);
    else if (eq(a1, "close")) sendSimple(CmdType::SET_GATE, (int32_t)GateAction::CLOSE);
    else if (eq(a1, "pulse")) sendSimple(CmdType::SET_GATE, (int32_t)GateAction::PULSE);
    else out("[CLI] Dung: gate open|close|pulse");
    return;
  }
  if (eq(cmd, "calib")) {
    a1 = nextTok(p);
    const bool dry = eq(a1, "dry");
    if (!dry && !eq(a1, "wet")) { out("[CLI] Dung: calib dry|wet"); return; }
    int32_t raw;
    if (!sensors::readSoilRawNow(raw)) {
      out("[CLI] LOI: ADC dat bat thuong (raw=%ld) - kiem tra day cam bien", (long)raw);
      return;
    }
    out("[CLI] Do duoc raw=%ld -> luu soil_adc_%s", (long)raw, dry ? "dry" : "wet");
    sendConfig(dry ? ConfigKey::SOIL_ADC_DRY : ConfigKey::SOIL_ADC_WET, (float)raw);
    return;
  }
  if (eq(cmd, "card")) { handleCard(p); return; }
  if (eq(cmd, "set")) {
    char* key = nextTok(p);
    char* val = nextTok(p);
    const ConfigKeyInfo* ki = cfgrules::findByName(key);
    if (!ki || !val) { out("[CLI] Dung: set <khoa> <gia_tri>. Go 'config' de xem khoa hop le"); return; }
    float v;
    if (ki->kind == KeyKind::BOOL && (eq(val, "true") || eq(val, "on"))) v = 1;
    else if (ki->kind == KeyKind::BOOL && (eq(val, "false") || eq(val, "off"))) v = 0;
    else if (!parseFloat(val, v)) { out("[CLI] Gia tri khong hop le: %s", val); return; }
    if (v < ki->minVal || v > ki->maxVal) out("[CLI] Canh bao: %s ngoai [%.0f..%.0f] -> se bi gioi han", ki->name, ki->minVal, ki->maxVal);
    sendConfig(ki->key, v);
    return;
  }
  if (eq(cmd, "alarm")) {
    a1 = nextTok(p);
    if (eq(a1, "mute")) {
      char* s = nextTok(p);
      float secs = DEFAULT_SILENCE_S;
      if (s && !parseFloat(s, secs)) { out("[CLI] So giay khong hop le"); return; }
      sendSimple(CmdType::SILENCE_ALARM, (int32_t)secs);
    } else if (eq(a1, "unmute")) {
      sendSimple(CmdType::SILENCE_ALARM, 0);
    } else {
      out("[CLI] Dung: alarm mute [giay] | alarm unmute");
    }
    return;
  }
  if (eq(cmd, "reset-config")) { sendSimple(CmdType::RESET_CONFIG); return; }
  if (eq(cmd, "fault")) {
    a1 = nextTok(p);
    if (eq(a1, "clear")) sendSimple(CmdType::CLEAR_FAULT);
    else out("[CLI] Dung: fault clear");
    return;
  }
  if (eq(cmd, "reboot")) {
    out("[CLI] Khoi dong lai...");
    Serial.flush();
    ESP.restart();
    return;
  }
  if (eq(cmd, "sim")) { handleSim(p); return; }
  out("[CLI] Lenh khong ro: '%s' (go 'help')", cmd);
}

void poll(uint32_t) {
  while (Serial.available() > 0) {
    const int ch = Serial.read();
    if (ch < 0) break;
    if (ch == '\r' || ch == '\n') {
      if (overflow) {
        out("[CLI] Dong lenh qua dai - bo qua");
      } else if (lineLen > 0) {
        lineBuf[lineLen] = '\0';
        out("> %s", lineBuf);
        handleLine(lineBuf);
      }
      lineLen = 0;
      overflow = false;
    } else if (ch == 8 || ch == 127) {
      if (lineLen) lineLen--;
    } else if (lineLen < sizeof(lineBuf) - 1) {
      lineBuf[lineLen++] = (char)ch;
    } else {
      overflow = true;
    }
  }
}

void printResult(const CommandResult& r) {
  if (!r.ok) {
    out("[CLI] LOI: %s", errName(r.err));
    return;
  }
  switch (r.type) {
    case CmdType::SET_CONFIG: out("[CLI] OK da cap nhat cau hinh (che do %s)", r.autoMode ? "AUTO" : "MANUAL"); break;
    case CmdType::SET_PUMP: out("[CLI] OK bom = %s", r.pumpOn ? "BAT" : "TAT"); break;
    case CmdType::SET_GATE: out("[CLI] OK cong = %s", r.gateOpen ? "MO" : "DONG"); break;
    case CmdType::SILENCE_ALARM: out("[CLI] OK tat tieng %ld s", (long)r.value1); break;
    case CmdType::CARD_ADD:
    case CmdType::CARD_ADD_LAST: out("[CLI] OK them the %s (tong %ld)", r.text, (long)r.value1); break;
    case CmdType::CARD_REMOVE: out("[CLI] OK xoa the %s (con %ld)", r.text, (long)r.value1); break;
    case CmdType::CARD_CLEAR: out("[CLI] OK da xoa toan bo the"); break;
    case CmdType::RFID_SCAN: out("[CLI] Quet the %s", r.text); break;
    case CmdType::RESET_CONFIG: out("[CLI] OK da khoi phuc mac dinh"); break;
    case CmdType::CLEAR_FAULT: out("[CLI] OK da xoa FAULT_LOCK"); break;
    default: break;
  }
}

}  // namespace cli
