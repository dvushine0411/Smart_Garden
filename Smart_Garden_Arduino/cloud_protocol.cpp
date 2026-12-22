#include "cloud_protocol.h"
#include "config_rules.h"
#include "card_list.h"
#include "control_engine.h"
#include <ArduinoJson.h>
#include <math.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>

namespace cloudproto {

namespace {

double round1(float v) { return round((double)v * 10.0) / 10.0; }

size_t finish(JsonDocument& doc, char* buf, size_t len) {
  if (doc.overflowed()) return 0;
  const size_t need = measureJson(doc);
  if (need + 1 > len) return 0;
  return serializeJson(doc, buf, len);
}

bool strEqI(const char* a, const char* b) { return a && b && strcasecmp(a, b) == 0; }

// Bóc lớp {"value": x} / {"state": x} / {"enabled": x} mà một số widget ThingsBoard gửi kèm
JsonVariantConst unwrap(JsonVariantConst v) {
  if (v.is<JsonObjectConst>()) {
    JsonObjectConst o = v.as<JsonObjectConst>();
    for (const char* k : {"value", "state", "enabled", "params"})
      if (!o[k].isNull()) return o[k];
  }
  return v;
}

bool parseBool(JsonVariantConst v, bool& out) {
  v = unwrap(v);
  if (v.is<bool>()) { out = v.as<bool>(); return true; }
  if (v.is<int>() || v.is<float>()) { out = v.as<float>() != 0.0f; return true; }
  if (v.is<const char*>()) {
    const char* s = v.as<const char*>();
    if (strEqI(s, "true") || strEqI(s, "on") || strEqI(s, "1") || strEqI(s, "open")) { out = true; return true; }
    if (strEqI(s, "false") || strEqI(s, "off") || strEqI(s, "0") || strEqI(s, "close")) { out = false; return true; }
  }
  return false;
}

bool parseNumber(JsonVariantConst v, float& out) {
  v = unwrap(v);
  if (v.is<bool>()) { out = v.as<bool>() ? 1.0f : 0.0f; return true; }
  if (v.is<int>() || v.is<float>() || v.is<double>() || v.is<long>()) { out = v.as<float>(); return !isnan(out); }
  if (v.is<const char*>()) {
    const char* s = v.as<const char*>();
    if (!s || !*s) return false;
    if (strEqI(s, "true")) { out = 1; return true; }
    if (strEqI(s, "false")) { out = 0; return true; }
    char* end = nullptr;
    out = strtof(s, &end);
    while (end && *end == ' ') end++;
    return end && *end == '\0' && !isnan(out);
  }
  return false;
}

bool parseKeyValue(ConfigKey k, JsonVariantConst v, float& out) {
  if (cfgrules::info(k).kind == KeyKind::BOOL) {
    bool b;
    if (!parseBool(v, b)) return false;
    out = b ? 1.0f : 0.0f;
    return true;
  }
  return parseNumber(v, out);
}

void addSensorTelemetry(JsonDocument& doc, const SharedData& d, uint32_t uptimeS) {
  const SystemState& s = d.st;
  if (!isnan(s.temperature)) doc["temperature"] = round1(s.temperature);
  if (!isnan(s.humidity)) doc["humidity"] = round1(s.humidity);
  if (s.soilValid) doc["soil_moisture"] = s.soilPct;
  doc["soil_raw"] = s.soilRaw;
  if (s.gasRaw >= 0) doc["gas_raw"] = s.gasRaw;
  doc["gas_detected"] = s.gasDetected;
  doc["flame_detected"] = s.flameDetected;
  doc["pump_state"] = s.pumpOn;
  doc["pump_reason"] = pumpReasonName(s.pumpReason);
  doc["gate_state"] = gateStateName(s.gate);
  doc["gate_reason"] = gateReasonName(s.gateReason);
  doc["auto_mode"] = d.cfg.autoMode;
  doc["mode"] = modeName(ControlEngine::mode(d));
  doc["emergency"] = s.emergency;
  doc["alarm_active"] = s.emergency;
  doc["alarm_muted"] = s.alarmMuted;
  if (s.lastUid[0]) {
    doc["last_uid"] = s.lastUid;
    doc["last_uid_valid"] = s.lastUidValid;
  }
  doc["sensor_fault_dht"] = s.faultDht;
  doc["sensor_fault_soil"] = s.faultSoil;
  doc["gas_warmup"] = s.gasWarmup;
  doc["rfid_ready"] = s.rfidReady;
  if (s.simActive) doc["sim_active"] = true;
  doc["uptime_s"] = uptimeS;
  doc["rssi"] = s.rssi;
}

}  // namespace

void makeCommand(ControlCommand& c, CmdType t, CmdSource s) {
  memset(&c, 0, sizeof(c));
  c.type = t;
  c.source = s;
  c.method = RpcMethod::NONE;
  c.rpcId = -1;
}

size_t buildTelemetry(const SharedData& d, uint32_t uptimeS, char* buf, size_t len) {
  JsonDocument doc;
  addSensorTelemetry(doc, d, uptimeS);
  return finish(doc, buf, len);
}

size_t buildAccessEvent(const AccessEvent& e, uint32_t now, char* buf, size_t len) {
  JsonDocument doc;
  JsonObject o = doc["access_event"].to<JsonObject>();
  o["uid"] = e.uid;
  o["ok"] = e.allowed;
  o["age_ms"] = now - e.atMs;   // chip không có giờ thực; trừ không dấu nên an toàn khi millis() tràn
  return finish(doc, buf, len);
}

size_t buildClientAttributes(const SharedData& d, const DeviceInfo& info, char* buf, size_t len) {
  JsonDocument doc;
  doc["fw_version"] = info.fwVersion;
  doc["board"] = info.board;
  doc["mac"] = info.mac;
  doc["ip"] = info.ip;
  doc["free_heap"] = info.freeHeap;
  doc["cards_count"] = d.cards.count;
  // Cấu hình ĐANG CHẠY (có thể khác Shared Attributes nếu vừa đổi qua CLI/RPC) — tiền tố "active_"
  char key[48];
  for (int i = 0; i < CONFIG_KEY_COUNT; i++) {
    const ConfigKeyInfo& ki = cfgrules::info((ConfigKey)i);
    snprintf(key, sizeof(key), "active_%s", ki.name);
    const float v = cfgrules::get(d.cfg, ki.key);
    if (ki.kind == KeyKind::BOOL) doc[key] = v != 0.0f;
    else if (ki.kind == KeyKind::INT) doc[key] = (long)v;
    else doc[key] = round1(v);
  }
  return finish(doc, buf, len);
}

size_t buildAttributeRequest(char* buf, size_t len) {
  char csv[320];
  cfgrules::sharedKeysCsv(csv, sizeof(csv));
  JsonDocument doc;
  doc["sharedKeys"] = csv;
  return finish(doc, buf, len);
}

size_t buildError(ErrCode e, char* buf, size_t len) {
  JsonDocument doc;
  doc["ok"] = false;
  doc["error"] = errName(e);
  return finish(doc, buf, len);
}

// -----------------------------------------------------------------------------
// RPC
// -----------------------------------------------------------------------------
bool decodeRpc(const char* payload, size_t len, int32_t rpcId, RpcDecision& out) {
  memset(&out, 0, sizeof(out));
  out.kind = RpcKind::ERROR;
  out.err = ErrCode::BAD_PARAM;
  makeCommand(out.cmd, CmdType::WAKE, CmdSource::CLOUD);
  out.cmd.rpcId = rpcId;

  JsonDocument doc;
  if (deserializeJson(doc, payload, len)) return false;
  const char* method = doc["method"] | "";
  JsonVariantConst params = doc["params"];

  // Một số widget gửi params dạng chuỗi JSON: "{\"dry\":3300}" hoặc "true"
  JsonDocument inner;
  if (params.is<const char*>()) {
    const char* s = params.as<const char*>();
    while (*s == ' ') s++;
    if (*s == '{' || *s == '[') {
      if (!deserializeJson(inner, s)) params = inner.as<JsonVariantConst>();
    }
  }

  auto command = [&](CmdType t, RpcMethod m) {
    out.kind = RpcKind::COMMAND;
    out.err = ErrCode::NONE;
    out.cmd.type = t;
    out.cmd.method = m;
  };
  auto getter = [&](RpcGetter g) {
    out.kind = RpcKind::GETTER;
    out.err = ErrCode::NONE;
    out.getter = g;
  };

  if (!strcmp(method, "getAutoMode")) { getter(RpcGetter::AUTO_MODE); return true; }
  if (!strcmp(method, "getPumpState")) { getter(RpcGetter::PUMP_STATE); return true; }
  if (!strcmp(method, "getGateState")) { getter(RpcGetter::GATE_STATE); return true; }
  if (!strcmp(method, "getSystemState")) { getter(RpcGetter::SYSTEM_STATE); return true; }
  if (!strcmp(method, "listCards")) { getter(RpcGetter::LIST_CARDS); return true; }
  if (!strcmp(method, "getConfig")) { getter(RpcGetter::CONFIG); return true; }

  if (!strcmp(method, "setAutoMode")) {
    bool b;
    if (!parseBool(params, b)) return false;
    command(CmdType::SET_CONFIG, RpcMethod::SET_AUTO_MODE);
    cfgrules::patchSet(out.cmd.patch, ConfigKey::AUTO_MODE, b ? 1.0f : 0.0f);
    return true;
  }
  if (!strcmp(method, "setPump")) {
    bool b;
    if (!parseBool(params, b)) return false;
    command(CmdType::SET_PUMP, RpcMethod::SET_PUMP);
    out.cmd.arg = b ? 1 : 0;
    return true;
  }
  if (!strcmp(method, "setGate")) {
    JsonVariantConst p = unwrap(params);
    GateAction a;
    if (p.is<const char*>() && strEqI(p.as<const char*>(), "PULSE")) a = GateAction::PULSE;
    else if (p.is<const char*>() && strEqI(p.as<const char*>(), "OPEN")) a = GateAction::OPEN;
    else if (p.is<const char*>() && strEqI(p.as<const char*>(), "CLOSE")) a = GateAction::CLOSE;
    else {
      bool b;
      if (!parseBool(p, b)) return false;
      a = b ? GateAction::PULSE : GateAction::CLOSE;   // true = mở rồi tự đóng
    }
    command(CmdType::SET_GATE, RpcMethod::SET_GATE);
    out.cmd.arg = (int32_t)a;
    return true;
  }
  if (!strcmp(method, "silenceAlarm")) {
    JsonVariantConst p = unwrap(params);
    int32_t secs = DEFAULT_SILENCE_S;
    if (p.is<bool>()) secs = p.as<bool>() ? DEFAULT_SILENCE_S : 0;
    else if (!p.isNull() && !p.is<JsonObjectConst>()) {
      float f;
      if (!parseNumber(p, f) || f < 0) return false;
      secs = (int32_t)f;
    }
    command(CmdType::SILENCE_ALARM, RpcMethod::SILENCE_ALARM);
    out.cmd.arg = secs;
    return true;
  }
  if (!strcmp(method, "addCard") || !strcmp(method, "removeCard")) {
    JsonVariantConst p = params;
    if (p.is<JsonObjectConst>() && !p["uid"].isNull()) p = p["uid"];
    p = unwrap(p);
    if (!p.is<const char*>()) return false;
    char norm[UID_STR_LEN];
    if (!cards::normalizeUid(p.as<const char*>(), norm, sizeof(norm))) { out.err = ErrCode::BAD_UID; return false; }
    const bool add = !strcmp(method, "addCard");
    command(add ? CmdType::CARD_ADD : CmdType::CARD_REMOVE, add ? RpcMethod::ADD_CARD : RpcMethod::REMOVE_CARD);
    strncpy(out.cmd.text, norm, UID_STR_LEN - 1);
    return true;
  }
  if (!strcmp(method, "calibrateSoil")) {
    if (!params.is<JsonObjectConst>()) return false;
    float dry, wet;
    if (!parseNumber(params["dry"], dry) || !parseNumber(params["wet"], wet)) return false;
    command(CmdType::SET_CONFIG, RpcMethod::CALIBRATE_SOIL);
    cfgrules::patchSet(out.cmd.patch, ConfigKey::SOIL_ADC_DRY, dry);
    cfgrules::patchSet(out.cmd.patch, ConfigKey::SOIL_ADC_WET, wet);
    return true;
  }
  if (!strcmp(method, "setConfig")) {
    if (!params.is<JsonObjectConst>()) return false;
    command(CmdType::SET_CONFIG, RpcMethod::SET_CONFIG);
    for (JsonPairConst kv : params.as<JsonObjectConst>()) {
      const ConfigKeyInfo* ki = cfgrules::findByName(kv.key().c_str());
      float v;
      if (ki && parseKeyValue(ki->key, kv.value(), v)) cfgrules::patchSet(out.cmd.patch, ki->key, v);
    }
    if (out.cmd.patch.mask == 0) { out.kind = RpcKind::ERROR; out.err = ErrCode::BAD_PARAM; return false; }
    return true;
  }
  if (!strcmp(method, "clearFault")) { command(CmdType::CLEAR_FAULT, RpcMethod::CLEAR_FAULT); return true; }

  out.kind = RpcKind::ERROR;
  out.err = ErrCode::UNKNOWN_METHOD;
  return false;
}

size_t buildGetterResponse(RpcGetter g, const SharedData& d, uint32_t uptimeS, char* buf, size_t len) {
  JsonDocument doc;
  switch (g) {
    case RpcGetter::AUTO_MODE: doc.set(d.cfg.autoMode); break;
    case RpcGetter::PUMP_STATE: doc.set(d.st.pumpOn); break;
    case RpcGetter::GATE_STATE: doc.set(d.st.gate == GateState::OPEN); break;
    case RpcGetter::LIST_CARDS: {
      JsonArray a = doc.to<JsonArray>();
      for (int i = 0; i < d.cards.count; i++) a.add(d.cards.uids[i]);
      break;
    }
    case RpcGetter::CONFIG: {
      for (int i = 0; i < CONFIG_KEY_COUNT; i++) {
        const ConfigKeyInfo& ki = cfgrules::info((ConfigKey)i);
        const float v = cfgrules::get(d.cfg, ki.key);
        if (ki.kind == KeyKind::BOOL) doc[ki.name] = v != 0.0f;
        else if (ki.kind == KeyKind::INT) doc[ki.name] = (long)v;
        else doc[ki.name] = round1(v);
      }
      break;
    }
    case RpcGetter::SYSTEM_STATE: {
      addSensorTelemetry(doc, d, uptimeS);
      doc["fault_lock"] = d.st.faultLock;
      doc["manual_pump"] = d.st.manualPumpActive;
      doc["cards_count"] = d.cards.count;
      doc["wifi"] = d.st.wifiConnected;
      doc["soil_low"] = d.cfg.soilLow;
      doc["soil_high"] = d.cfg.soilHigh;
      doc["temp_high"] = round1(d.cfg.tempHigh);
      doc["gas_threshold"] = d.cfg.gasThreshold;
      break;
    }
  }
  return finish(doc, buf, len);
}

size_t buildCommandResponse(const CommandResult& r, char* buf, size_t len) {
  JsonDocument doc;
  doc["ok"] = r.ok;
  if (!r.ok) doc["error"] = errName(r.err);
  switch (r.method) {
    case RpcMethod::SET_AUTO_MODE: doc["auto_mode"] = r.autoMode; break;
    case RpcMethod::SET_PUMP: doc["pump_state"] = r.pumpOn; break;
    case RpcMethod::SET_GATE: doc["gate_state"] = r.gateOpen ? "OPEN" : "CLOSED"; break;
    case RpcMethod::SILENCE_ALARM: doc["silenced_s"] = r.value1; break;
    case RpcMethod::ADD_CARD:
    case RpcMethod::REMOVE_CARD:
      if (r.text[0]) doc["uid"] = r.text;
      if (r.ok) doc["count"] = r.value1;
      break;
    case RpcMethod::CALIBRATE_SOIL:
      doc["dry"] = r.value1;
      doc["wet"] = r.value2;
      break;
    case RpcMethod::SET_CONFIG: doc["auto_mode"] = r.autoMode; break;
    default: break;
  }
  return finish(doc, buf, len);
}

// -----------------------------------------------------------------------------
// Shared Attributes
// -----------------------------------------------------------------------------
bool decodeSharedAttributes(const char* payload, size_t len, bool isResponse, const ConfigShadow& shadow,
                            ConfigPatch& out) {
  cfgrules::patchClear(out);
  out.fromSharedAttr = true;
  JsonDocument doc;
  if (deserializeJson(doc, payload, len)) return false;
  JsonObjectConst obj;
  if (isResponse) {
    obj = doc["shared"].as<JsonObjectConst>();
  } else {
    obj = doc.as<JsonObjectConst>();
    // Một số phiên bản bọc trong {"shared": {...}}
    if (!doc["shared"].isNull()) obj = doc["shared"].as<JsonObjectConst>();
  }
  if (obj.isNull()) return false;

  for (int i = 0; i < CONFIG_KEY_COUNT; i++) {
    const ConfigKeyInfo& ki = cfgrules::info((ConfigKey)i);
    if (!ki.cloudShared) continue;
    JsonVariantConst v = obj[ki.name];
    if (v.isNull()) continue;
    float f;
    if (!parseKeyValue(ki.key, v, f)) continue;
    // Đồng bộ khi kết nối lại: giá trị Cloud KHÔNG đổi so với lần trước -> giữ thay đổi local
    if (isResponse && (shadow.validMask & (1u << i)) && cfgrules::sameValue(ki.key, shadow.values[i], f)) continue;
    cfgrules::patchSet(out, ki.key, f);
  }
  return out.mask != 0;
}

}  // namespace cloudproto
