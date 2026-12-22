#include "config_rules.h"
#include <math.h>
#include <string.h>
#include <stdio.h>

namespace {

// Bảng khóa: tên, kiểu, min, max, mặc định, có thuộc Shared Attributes không
// Với soil_adc_dry=3500, soil_adc_wet=1500:
//   soil_low  = 35% <-> ADC = 2800 (bắt đầu bơm chậm)
//   soil_high = 65% <-> ADC = 2200 (đủ ẩm -> dừng bơm)
const ConfigKeyInfo KEYS[CONFIG_KEY_COUNT] = {
  {ConfigKey::AUTO_MODE,                   "auto_mode",                   KeyKind::BOOL,  0,     1,     1,     true},
  {ConfigKey::SOIL_LOW,                    "soil_low",                    KeyKind::INT,   0,     90,    35,    true},
  {ConfigKey::SOIL_HIGH,                   "soil_high",                   KeyKind::INT,   10,    100,   65,    true},
  {ConfigKey::TEMP_HIGH,                   "temp_high",                   KeyKind::FLOAT, 15.0f, 60.0f, 35.0f, true},
  {ConfigKey::GAS_THRESHOLD,               "gas_threshold",               KeyKind::INT,   200,   4000,  1800,  true},
  {ConfigKey::GATE_AUTO_CLOSE_MS,          "gate_auto_close_ms",          KeyKind::INT,   1000,  30000, 3000,  true},
  {ConfigKey::MAX_PUMP_RUN_MS,             "max_pump_run_ms",             KeyKind::INT,   2000,  60000, 60000, true},
  {ConfigKey::PUMP_COOLDOWN_MS,            "pump_cooldown_ms",            KeyKind::INT,   1000,  60000, 1000,  true},
  {ConfigKey::SAFETY_PUMP_ON_FIRE,         "safety_pump_on_fire",         KeyKind::BOOL,  0,     1,     0,     true},
  {ConfigKey::AUTO_OPEN_GATE_ON_EMERGENCY, "auto_open_gate_on_emergency", KeyKind::BOOL,  0,     1,     0,     true},
  {ConfigKey::MANUAL_PUMP_TIMEOUT_MS,      "manual_pump_timeout_ms",      KeyKind::INT,   2000,  120000,30000, true},
  {ConfigKey::TELEMETRY_INTERVAL_MS,       "telemetry_interval_ms",       KeyKind::INT,   2000,  60000, 3000,  true},
  {ConfigKey::SOIL_ADC_DRY,                "soil_adc_dry",                KeyKind::INT,   0,     4095,  3500,  false},
  {ConfigKey::SOIL_ADC_WET,                "soil_adc_wet",                KeyKind::INT,   0,     4095,  1500,  false},
};

constexpr int SOIL_MIN_GAP = 6;   // soil_low <= soil_high - 6  <=>  soil_low < soil_high - 5

int idx(ConfigKey k) { return static_cast<int>(k); }

}  // namespace

namespace cfgrules {

const ConfigKeyInfo& info(ConfigKey k) { return KEYS[idx(k)]; }

const ConfigKeyInfo* findByName(const char* name) {
  if (!name) return nullptr;
  for (const auto& ki : KEYS)
    if (strcmp(ki.name, name) == 0) return &ki;
  return nullptr;
}

float clampValue(ConfigKey k, float v) {
  const ConfigKeyInfo& ki = info(k);
  if (isnan(v)) return ki.defVal;
  if (v < ki.minVal) v = ki.minVal;
  if (v > ki.maxVal) v = ki.maxVal;
  if (ki.kind == KeyKind::BOOL) v = (v >= 0.5f) ? 1.0f : 0.0f;
  else if (ki.kind == KeyKind::INT) v = floorf(v + 0.5f);
  else v = roundf(v * 10.0f) / 10.0f;   // nhiệt độ: 1 chữ số thập phân
  return v;
}

float get(const SystemConfig& c, ConfigKey k) {
  switch (k) {
    case ConfigKey::AUTO_MODE:                   return c.autoMode ? 1.0f : 0.0f;
    case ConfigKey::SOIL_LOW:                    return (float)c.soilLow;
    case ConfigKey::SOIL_HIGH:                   return (float)c.soilHigh;
    case ConfigKey::TEMP_HIGH:                   return c.tempHigh;
    case ConfigKey::GAS_THRESHOLD:               return (float)c.gasThreshold;
    case ConfigKey::GATE_AUTO_CLOSE_MS:          return (float)c.gateAutoCloseMs;
    case ConfigKey::MAX_PUMP_RUN_MS:             return (float)c.maxPumpRunMs;
    case ConfigKey::PUMP_COOLDOWN_MS:            return (float)c.pumpCooldownMs;
    case ConfigKey::SAFETY_PUMP_ON_FIRE:         return c.safetyPumpOnFire ? 1.0f : 0.0f;
    case ConfigKey::AUTO_OPEN_GATE_ON_EMERGENCY: return c.autoOpenGateOnEmergency ? 1.0f : 0.0f;
    case ConfigKey::MANUAL_PUMP_TIMEOUT_MS:      return (float)c.manualPumpTimeoutMs;
    case ConfigKey::TELEMETRY_INTERVAL_MS:       return (float)c.telemetryIntervalMs;
    case ConfigKey::SOIL_ADC_DRY:                return (float)c.soilAdcDry;
    case ConfigKey::SOIL_ADC_WET:                return (float)c.soilAdcWet;
    default: return 0;
  }
}

void setRaw(SystemConfig& c, ConfigKey k, float v) {
  v = clampValue(k, v);
  const int32_t iv = (int32_t)v;
  switch (k) {
    case ConfigKey::AUTO_MODE:                   c.autoMode = iv != 0; break;
    case ConfigKey::SOIL_LOW:                    c.soilLow = iv; break;
    case ConfigKey::SOIL_HIGH:                   c.soilHigh = iv; break;
    case ConfigKey::TEMP_HIGH:                   c.tempHigh = v; break;
    case ConfigKey::GAS_THRESHOLD:               c.gasThreshold = iv; break;
    case ConfigKey::GATE_AUTO_CLOSE_MS:          c.gateAutoCloseMs = iv; break;
    case ConfigKey::MAX_PUMP_RUN_MS:             c.maxPumpRunMs = iv; break;
    case ConfigKey::PUMP_COOLDOWN_MS:            c.pumpCooldownMs = iv; break;
    case ConfigKey::SAFETY_PUMP_ON_FIRE:         c.safetyPumpOnFire = iv != 0; break;
    case ConfigKey::AUTO_OPEN_GATE_ON_EMERGENCY: c.autoOpenGateOnEmergency = iv != 0; break;
    case ConfigKey::MANUAL_PUMP_TIMEOUT_MS:      c.manualPumpTimeoutMs = iv; break;
    case ConfigKey::TELEMETRY_INTERVAL_MS:       c.telemetryIntervalMs = iv; break;
    case ConfigKey::SOIL_ADC_DRY:                c.soilAdcDry = iv; break;
    case ConfigKey::SOIL_ADC_WET:                c.soilAdcWet = iv; break;
    default: break;
  }
}

void setDefaults(SystemConfig& c) {
  memset(&c, 0, sizeof(c));
  for (const auto& ki : KEYS) setRaw(c, ki.key, ki.defVal);
}

// Luôn đảm bảo soil_low < soil_high - 5. Khóa vừa được đặt "thắng", khóa kia tự dịch.
void enforceSoilPair(SystemConfig& c, bool preferHigh) {
  if (c.soilLow <= c.soilHigh - SOIL_MIN_GAP) return;
  if (preferHigh) {
    c.soilLow = c.soilHigh - SOIL_MIN_GAP;          // soil_high >= 10 -> soil_low >= 4 (hợp lệ)
    if (c.soilLow < 0) c.soilLow = 0;
  } else {
    c.soilHigh = c.soilLow + SOIL_MIN_GAP;          // soil_low <= 90 -> soil_high <= 96 (hợp lệ)
    if (c.soilHigh > 100) { c.soilHigh = 100; c.soilLow = 100 - SOIL_MIN_GAP; }
  }
}

void sanitize(SystemConfig& c) {
  for (const auto& ki : KEYS) setRaw(c, ki.key, get(c, ki.key));
  enforceSoilPair(c, true);
  int32_t diff = c.soilAdcDry - c.soilAdcWet;
  if (diff < 0) diff = -diff;
  if (diff < SOIL_CALIB_MIN_DIFF) {   // hiệu chuẩn hỏng -> mặc định
    c.soilAdcDry = (int32_t)info(ConfigKey::SOIL_ADC_DRY).defVal;
    c.soilAdcWet = (int32_t)info(ConfigKey::SOIL_ADC_WET).defVal;
  }
}

void patchClear(ConfigPatch& p) { memset(&p, 0, sizeof(p)); }

void patchSet(ConfigPatch& p, ConfigKey k, float v) {
  p.mask |= (uint16_t)(1u << idx(k));
  p.values[idx(k)] = v;
}

bool patchHas(const ConfigPatch& p, ConfigKey k) { return (p.mask & (1u << idx(k))) != 0; }

bool applyPatch(SystemConfig& c, const ConfigPatch& p, ErrCode* err) {
  if (err) *err = ErrCode::NONE;
  SystemConfig n = c;
  for (int i = 0; i < CONFIG_KEY_COUNT; i++) {
    if (p.mask & (1u << i)) {
      if (isnan(p.values[i])) { if (err) *err = ErrCode::BAD_PARAM; return false; }
      setRaw(n, (ConfigKey)i, p.values[i]);
    }
  }
  // Ràng buộc chéo độ ẩm: nếu chỉ đổi soil_low thì dịch soil_high, ngược lại ưu tiên soil_high
  const bool hasLow = patchHas(p, ConfigKey::SOIL_LOW);
  const bool hasHigh = patchHas(p, ConfigKey::SOIL_HIGH);
  enforceSoilPair(n, !(hasLow && !hasHigh));

  if (patchHas(p, ConfigKey::SOIL_ADC_DRY) || patchHas(p, ConfigKey::SOIL_ADC_WET)) {
    int32_t diff = n.soilAdcDry - n.soilAdcWet;
    if (diff < 0) diff = -diff;
    if (diff < SOIL_CALIB_MIN_DIFF) { if (err) *err = ErrCode::BAD_CALIB; return false; }
  }
  c = n;
  return true;
}

size_t sharedKeysCsv(char* buf, size_t len) {
  size_t pos = 0;
  if (len == 0) return 0;
  buf[0] = '\0';
  for (const auto& ki : KEYS) {
    if (!ki.cloudShared) continue;
    int n = snprintf(buf + pos, len - pos, "%s%s", pos ? "," : "", ki.name);
    if (n < 0 || (size_t)n >= len - pos) break;
    pos += (size_t)n;
  }
  return pos;
}

bool sameValue(ConfigKey k, float a, float b) {
  return fabsf(clampValue(k, a) - clampValue(k, b)) < 0.05f;
}

int32_t soilRawToPct(int32_t raw, int32_t dry, int32_t wet) {
  if (dry == wet) return 0;
  // pct = (dry - raw) / (dry - wet) * 100 — đúng cho cả 2 chiều
  float pct = (float)(dry - raw) * 100.0f / (float)(dry - wet);
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return (int32_t)(pct + 0.5f);
}

int32_t soilPctToRaw(int32_t pct, int32_t dry, int32_t wet) {
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return dry - (int32_t)((float)(dry - wet) * (float)pct / 100.0f + (dry > wet ? 0.5f : -0.5f));
}

int32_t hotSoilThreshold(const SystemConfig& c) { return (c.soilLow + c.soilHigh) / 2; }

}  // namespace cfgrules
