#include "control_engine.h"
#include "config_rules.h"
#include "card_list.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// -----------------------------------------------------------------------------
// Tên enum (dùng cho telemetry/CLI)
// -----------------------------------------------------------------------------
const char* modeName(SystemMode m) {
  switch (m) {
    case SystemMode::AUTO: return "AUTO";
    case SystemMode::MANUAL: return "MANUAL";
    default: return "EMERGENCY";
  }
}
const char* pumpReasonName(PumpReason r) {
  static const char* const N[] = {"IDLE", "AUTO_SOIL", "AUTO_TEMP", "MANUAL", "FIRE_SAFETY", "COOLDOWN", "FAULT_LOCK"};
  return N[(int)r];
}
const char* gateStateName(GateState g) { return g == GateState::OPEN ? "OPEN" : "CLOSED"; }
const char* gateReasonName(GateReason r) {
  static const char* const N[] = {"IDLE", "RFID_ALLOW", "RFID_DENY", "MANUAL", "EMERGENCY"};
  return N[(int)r];
}
const char* errName(ErrCode e) {
  static const char* const N[] = {"NONE", "EMERGENCY_ACTIVE", "BAD_PARAM", "BAD_UID", "CARDS_FULL",
                                  "NOT_FOUND", "NO_LAST_UID", "BAD_CALIB", "BUSY", "UNKNOWN_METHOD"};
  return N[(int)e];
}

// So sánh thời gian an toàn khi millis() tràn (49,7 ngày)
static inline bool reached(uint32_t now, uint32_t deadline) { return (int32_t)(now - deadline) >= 0; }

// -----------------------------------------------------------------------------
void ControlEngine::initState(SystemState& st) {
  memset(&st, 0, sizeof(st));
  st.temperature = NAN;
  st.humidity = NAN;
  st.pumpReason = PumpReason::IDLE;
  st.gate = GateState::CLOSED;
  st.gateReason = GateReason::IDLE;
  st.beepPattern = BuzzerPattern::NONE;
  st.gasWarmup = ENABLE_GAS_SENSOR;
  st.rssi = 0;
  st.telemetryDirty = true;
}

SystemMode ControlEngine::mode(const SharedData& d) {
  if (d.st.emergency) return SystemMode::EMERGENCY;
  return d.cfg.autoMode ? SystemMode::AUTO : SystemMode::MANUAL;
}

void ControlEngine::log(const char* fmt, ...) {
  if (!logFn_) return;
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  logFn_(buf);
}

ControlEngine::Sig ControlEngine::sig(const SharedData& d) {
  const SystemState& s = d.st;
  return Sig{s.pumpOn, s.pumpReason, s.gate, s.gateReason, s.emergency, s.sirenOn, s.alarmMuted,
             d.cfg.autoMode, s.faultLock, s.faultDht, s.faultSoil, s.flameDetected, s.gasDetected,
             s.rfidScanCount};
}

bool ControlEngine::sigEqual(const Sig& a, const Sig& b) {
  return a.pumpOn == b.pumpOn && a.pumpReason == b.pumpReason && a.gate == b.gate &&
         a.gateReason == b.gateReason && a.emergency == b.emergency && a.sirenOn == b.sirenOn &&
         a.muted == b.muted && a.autoMode == b.autoMode && a.faultLock == b.faultLock &&
         a.faultDht == b.faultDht && a.faultSoil == b.faultSoil && a.flame == b.flame &&
         a.gas == b.gas && a.scans == b.scans;
}

void ControlEngine::markPersist(SharedData& d, uint8_t bits, uint32_t now) {
  d.persistMask |= bits;
  d.persistDueMs = now + PERSIST_DELAY_MS;
}

void ControlEngine::beep(SharedData& d, BuzzerPattern p) {
  d.st.beepPattern = p;
  d.st.beepSeq++;
}

// -----------------------------------------------------------------------------
// Bơm
// -----------------------------------------------------------------------------
void ControlEngine::applyPump(SharedData& d, bool on, PumpReason r, uint32_t now) {
  SystemState& st = d.st;
  if (on && !st.pumpOn) {
    st.pumpOn = true;
    st.pumpStartMs = now;
    st.soilAtPumpStart = st.soilPct;
    log("BOM BAT (%s), dat=%ld%%", pumpReasonName(r), (long)st.soilPct);
  } else if (!on && st.pumpOn) {
    st.pumpOn = false;
    st.pumpStopMs = now;
    st.pumpEverStopped = true;
    log("BOM TAT (%s) sau %lu ms, dat=%ld%%", pumpReasonName(r), (unsigned long)(now - st.pumpStartMs),
        (long)st.soilPct);
  }
  st.pumpReason = r;
}

void ControlEngine::decidePump(SharedData& d, uint32_t now) {
  SystemState& st = d.st;
  const SystemConfig& c = d.cfg;
  const uint32_t run = st.pumpOn ? (now - st.pumpStartMs) : 0;
  const bool cooldown = st.pumpEverStopped && (now - st.pumpStopMs) < (uint32_t)c.pumpCooldownMs;

  // ---- 1. EMERGENCY: chỉ bơm khi có LỬA và bật safety_pump_on_fire (gas KHÔNG bơm) ----
  if (st.emergency) {
    st.manualPumpActive = false;
    if (st.flameDetected && c.safetyPumpOnFire) {
      if (st.pumpOn) {
        if (run >= (uint32_t)c.maxPumpRunMs) {          // vẫn tôn trọng max_pump_run_ms
          st.fireRunLimited = true;
          applyPump(d, false, PumpReason::COOLDOWN, now);
        } else {
          st.pumpReason = PumpReason::FIRE_SAFETY;
        }
      } else if (st.fireRunLimited && cooldown) {
        // Chỉ nghỉ giữa 2 đợt chữa cháy; cooldown của lần TƯỚI trước đó KHÔNG làm chậm phản ứng cháy
        applyPump(d, false, PumpReason::COOLDOWN, now);
      } else {
        applyPump(d, true, PumpReason::FIRE_SAFETY, now);
      }
    } else {
      applyPump(d, false, PumpReason::IDLE, now);
    }
    return;
  }
  st.fireRunLimited = false;

  // ---- 2. MANUAL override: chạy đến khi người dùng tắt hoặc hết manual_pump_timeout_ms ----
  if (st.manualPumpActive) {
    if ((now - st.manualPumpStartMs) >= (uint32_t)c.manualPumpTimeoutMs) {
      st.manualPumpActive = false;
      log("Bom thu cong het thoi gian an toan %ld ms", (long)c.manualPumpTimeoutMs);
      applyPump(d, false, PumpReason::IDLE, now);
    } else {
      applyPump(d, true, PumpReason::MANUAL, now);
    }
    return;
  }

  // Chế độ MANUAL (auto_mode = false) và không có lệnh bật tay -> bơm tắt
  if (!c.autoMode) {
    applyPump(d, false, PumpReason::IDLE, now);
    return;
  }

  // ---- 3. AUTO ----
  if (st.pumpOn && st.pumpReason != PumpReason::AUTO_SOIL && st.pumpReason != PumpReason::AUTO_TEMP) {
    applyPump(d, false, PumpReason::IDLE, now);   // bơm đang chạy vì lý do khác -> dừng, để AUTO tự quyết sau cooldown
    return;
  }
  if (st.faultLock || st.faultSoil) {
    applyPump(d, false, PumpReason::FAULT_LOCK, now);   // không bao giờ tự tưới khi cảm biến đất lỗi
    return;
  }
  if (!st.soilValid) {
    applyPump(d, false, PumpReason::IDLE, now);   // chưa có số đo đất đầu tiên
    return;
  }

  const bool hot = !st.faultDht && !isnan(st.temperature) && st.temperature >= c.tempHigh;

  if (st.pumpOn) {
    // Hysteresis: đã bật thì chạy tới soil_high mới tắt
    if (st.soilPct >= c.soilHigh) {
      st.dryRunCycles = 0;
      applyPump(d, false, PumpReason::IDLE, now);
    } else if (run >= (uint32_t)c.maxPumpRunMs) {
      // Bảo vệ chạy khô: nếu độ ẩm gần như không tăng sau cả chu kỳ -> nghi hết nước / cảm biến tuột khỏi đất
      const int32_t rise = st.soilPct - st.soilAtPumpStart;
      if (DRY_RUN_MAX_CYCLES > 0 && rise < DRY_RUN_MIN_RISE_PCT) {
        st.dryRunCycles++;
        if (st.dryRunCycles >= DRY_RUN_MAX_CYCLES) {
          st.faultLock = true;
          log("FAULT_LOCK: %d chu ky bom ma do am khong tang -> kiem tra be nuoc/cam bien", (int)st.dryRunCycles);
          applyPump(d, false, PumpReason::FAULT_LOCK, now);
          return;
        }
      } else {
        st.dryRunCycles = 0;
      }
      applyPump(d, false, PumpReason::COOLDOWN, now);
    }
    return;
  }

  const bool wantSoil = st.soilPct < c.soilLow;
  // Trời nóng: tưới sớm hơn (ngưỡng giữa) nhưng vẫn có vùng trễ tới soil_high
  const bool wantTemp = hot && st.soilPct < cfgrules::hotSoilThreshold(c);
  if (wantSoil || wantTemp) {
    if (cooldown) applyPump(d, false, PumpReason::COOLDOWN, now);
    else applyPump(d, true, wantSoil ? PumpReason::AUTO_SOIL : PumpReason::AUTO_TEMP, now);
  } else {
    st.dryRunCycles = 0;
    applyPump(d, false, PumpReason::IDLE, now);
  }
}

// -----------------------------------------------------------------------------
// Khẩn cấp
// -----------------------------------------------------------------------------
void ControlEngine::updateEmergency(SharedData& d, uint32_t now) {
  SystemState& st = d.st;
  const bool hazard = st.flameDetected || st.gasDetected;
  if (hazard) {
    st.lastHazardMs = now;
    if (!st.emergency) {
      st.emergency = true;
      st.manualPumpActive = false;
      log("!!! KHAN CAP: %s%s", st.flameDetected ? "LUA " : "", st.gasDetected ? "GAS" : "");
    }
  } else if (st.emergency && (now - st.lastHazardMs) >= EMERGENCY_EXIT_HOLD_MS) {
    // Hysteresis thoát: an toàn liên tục >= 3 s
    st.emergency = false;
    log("Het khan cap (an toan lien tuc %d ms)", EMERGENCY_EXIT_HOLD_MS);
    if (st.pumpOn && st.pumpReason == PumpReason::FIRE_SAFETY) applyPump(d, false, PumpReason::IDLE, now);
  }
}

// -----------------------------------------------------------------------------
// Cổng
// -----------------------------------------------------------------------------
void ControlEngine::openGate(SharedData& d, GateReason r, bool timed, uint32_t now) {
  SystemState& st = d.st;
  if (st.gate != GateState::OPEN) log("CONG MO (%s%s)", gateReasonName(r), timed ? ", tu dong dong" : "");
  st.gate = GateState::OPEN;
  st.gateReason = r;
  st.gateTimed = timed;
  if (timed) st.gateCloseAtMs = now + (uint32_t)d.cfg.gateAutoCloseMs;
}

void ControlEngine::closeGate(SharedData& d, GateReason r) {
  SystemState& st = d.st;
  if (st.gate != GateState::CLOSED) log("CONG DONG (%s)", gateReasonName(r));
  st.gate = GateState::CLOSED;
  st.gateReason = r;
  st.gateTimed = false;
}

void ControlEngine::updateGate(SharedData& d, uint32_t now) {
  SystemState& st = d.st;
  if (st.emergency && d.cfg.autoOpenGateOnEmergency) {
    if (st.gate != GateState::OPEN || !st.gateByEmergency) {
      openGate(d, GateReason::EMERGENCY, false, now);
      st.gateByEmergency = true;
    }
    return;
  }
  if (st.gateByEmergency) {
    // Hết khẩn cấp (hoặc tắt auto_open_gate_on_emergency) -> tự đóng sau gate_auto_close_ms
    st.gateByEmergency = false;
    st.gateTimed = true;
    st.gateCloseAtMs = now + (uint32_t)d.cfg.gateAutoCloseMs;
  }
  if (st.gate == GateState::OPEN && st.gateTimed && reached(now, st.gateCloseAtMs)) {
    closeGate(d, GateReason::IDLE);
  }
  if (st.gate == GateState::CLOSED && st.gateReason == GateReason::RFID_DENY &&
      reached(now, st.gateReasonHoldUntilMs)) {
    st.gateReason = GateReason::IDLE;
  }
}

void ControlEngine::updateSiren(SharedData& d, uint32_t now) {
  SystemState& st = d.st;
  if (st.alarmMuted && reached(now, st.muteUntilMs)) {
    st.alarmMuted = false;
    log("Het thoi gian tat tieng coi");
  }
  st.sirenOn = st.emergency && !st.alarmMuted;
}

// -----------------------------------------------------------------------------
void ControlEngine::update(SharedData& d, uint32_t now) {
  const Sig before = sig(d);
  updateEmergency(d, now);
  decidePump(d, now);
  updateGate(d, now);
  updateSiren(d, now);
  if (!sigEqual(before, sig(d))) d.st.telemetryDirty = true;
}

// -----------------------------------------------------------------------------
// RFID
// -----------------------------------------------------------------------------
void ControlEngine::handleRfid(SharedData& d, const char* uid, uint32_t now, CommandResult& r) {
  SystemState& st = d.st;
  char norm[UID_STR_LEN];
  if (!cards::normalizeUid(uid, norm, sizeof(norm))) { r.ok = false; r.err = ErrCode::BAD_UID; return; }
  const bool allow = cards::contains(d.cards, norm);
  strncpy(st.lastUid, norm, UID_STR_LEN - 1);
  st.lastUid[UID_STR_LEN - 1] = '\0';
  st.lastUidValid = allow;
  st.rfidScanCount++;
  strncpy(r.text, norm, UID_STR_LEN - 1);

  // Ghi sự kiện ra vào; đầy thì bỏ sự kiện cũ nhất
  AccessLog& al = d.access;
  if (al.count == ACCESS_EVENT_QUEUE) { al.head = (al.head + 1) % ACCESS_EVENT_QUEUE; al.count--; }
  AccessEvent& ev = al.items[(al.head + al.count) % ACCESS_EVENT_QUEUE];
  strncpy(ev.uid, norm, UID_STR_LEN - 1);
  ev.uid[UID_STR_LEN - 1] = '\0';
  ev.allowed = allow;
  ev.atMs = now;
  al.count++;
  al.seq++;

  if (allow) {
    beep(d, BuzzerPattern::BEEP_1);
    log("RFID HOP LE: %s", norm);
    const bool heldByEmergency = st.emergency && d.cfg.autoOpenGateOnEmergency;
    const bool heldOpen = st.gate == GateState::OPEN && !st.gateTimed;   // đang mở giữ (OPEN thủ công)
    if (!heldByEmergency && !heldOpen) openGate(d, GateReason::RFID_ALLOW, true, now);
  } else {
    log("RFID TU CHOI: %s (the la) -> DONG CUA", norm);
    const bool heldByEmergency = st.emergency && d.cfg.autoOpenGateOnEmergency;
    if (!heldByEmergency && st.gate == GateState::OPEN) {
      closeGate(d, GateReason::RFID_DENY);
    } else if (st.gate == GateState::CLOSED) {
      st.gateReason = GateReason::RFID_DENY;
    }
      st.gateReasonHoldUntilMs = now + (uint32_t)d.cfg.gateAutoCloseMs;
    }
  }
}

// -----------------------------------------------------------------------------
CommandResult ControlEngine::handle(SharedData& d, const ControlCommand& c, uint32_t now) {
  CommandResult r;
  memset(&r, 0, sizeof(r));
  r.rpcId = c.rpcId;
  r.method = c.method;
  r.source = c.source;
  r.type = c.type;
  r.ok = true;
  r.err = ErrCode::NONE;

  const Sig before = sig(d);
  SystemState& st = d.st;

  switch (c.type) {
    case CmdType::SET_CONFIG: {
      const SystemConfig old = d.cfg;
      ErrCode e;
      if (!cfgrules::applyPatch(d.cfg, c.patch, &e)) { r.ok = false; r.err = e; break; }
      bool changed = false;
      for (int i = 0; i < CONFIG_KEY_COUNT; i++) {
        const ConfigKey k = (ConfigKey)i;
        if (!cfgrules::sameValue(k, cfgrules::get(old, k), cfgrules::get(d.cfg, k))) changed = true;
        if (c.patch.fromSharedAttr && (c.patch.mask & (1u << i))) {
          d.shadow.values[i] = cfgrules::clampValue(k, c.patch.values[i]);
          d.shadow.validMask |= (uint16_t)(1u << i);
        }
      }
      if (c.patch.fromSharedAttr) markPersist(d, PERSIST_SHADOW, now);
      if (changed) {
        markPersist(d, PERSIST_CONFIG, now);
        d.configSeq++;
        st.telemetryDirty = true;
        log("Cau hinh thay doi (nguon %d)", (int)c.source);
      }
      if (cfgrules::patchHas(c.patch, ConfigKey::AUTO_MODE) && (old.autoMode != d.cfg.autoMode || !c.patch.fromSharedAttr)) {
        st.manualPumpActive = false;          // chuyển chế độ -> hủy lệnh bơm tay
        if (d.cfg.autoMode) { st.faultLock = false; st.dryRunCycles = 0; }   // bật lại AUTO = xác nhận đã kiểm tra lỗi
        log("Che do: %s", d.cfg.autoMode ? "AUTO" : "MANUAL");
      }
      r.value1 = d.cfg.soilAdcDry;
      r.value2 = d.cfg.soilAdcWet;
      break;
    }

    case CmdType::SET_PUMP:
      if (st.emergency) { r.ok = false; r.err = ErrCode::EMERGENCY_ACTIVE; break; }
      if (c.arg) {
        st.manualPumpActive = true;
        st.manualPumpStartMs = now;
      } else {
        st.manualPumpActive = false;
        if (st.pumpOn) applyPump(d, false, PumpReason::MANUAL, now);
      }
      break;

    case CmdType::SET_GATE: {
      const GateAction a = (GateAction)c.arg;
      if (st.emergency && d.cfg.autoOpenGateOnEmergency) {
        if (a == GateAction::CLOSE) { r.ok = false; r.err = ErrCode::EMERGENCY_ACTIVE; }
        break;   // OPEN/PULSE: cổng đã mở do khẩn cấp
      }
      if (a == GateAction::OPEN) openGate(d, GateReason::MANUAL, false, now);
      else if (a == GateAction::PULSE) openGate(d, GateReason::MANUAL, true, now);
      else if (a == GateAction::CLOSE) closeGate(d, GateReason::MANUAL);
      else { r.ok = false; r.err = ErrCode::BAD_PARAM; }
      break;
    }

    case CmdType::SILENCE_ALARM:
      if (c.arg <= 0) {
        st.alarmMuted = false;
        log("Bat lai tieng coi");
      } else {
        const int32_t s = c.arg > 3600 ? 3600 : c.arg;
        st.alarmMuted = true;
        st.muteUntilMs = now + (uint32_t)s * 1000u;
        log("Tat tieng coi %ld s (van giam sat)", (long)s);
        r.value1 = s;
      }
      break;

    case CmdType::CARD_ADD:
    case CmdType::CARD_ADD_LAST: {
      const char* uid = c.text;
      if (c.type == CmdType::CARD_ADD_LAST) {
        if (st.lastUid[0] == '\0') { r.ok = false; r.err = ErrCode::NO_LAST_UID; break; }
        uid = st.lastUid;
      }
      bool added = false;
      cards::normalizeUid(uid, r.text, sizeof(r.text));
      ErrCode e = cards::add(d.cards, uid, &added);
      if (e != ErrCode::NONE) { r.ok = false; r.err = e; break; }
      if (added) {
        markPersist(d, PERSIST_CARDS, now);
        beep(d, BuzzerPattern::BEEP_2);
        log("Them the: %s", r.text);
        if (strcmp(r.text, st.lastUid) == 0 && !st.lastUidValid) { st.lastUidValid = true; st.telemetryDirty = true; }
      }
      r.value1 = d.cards.count;
      break;
    }

    case CmdType::CARD_REMOVE: {
      cards::normalizeUid(c.text, r.text, sizeof(r.text));
      ErrCode e = cards::remove(d.cards, c.text);
      if (e != ErrCode::NONE) { r.ok = false; r.err = e; break; }
      markPersist(d, PERSIST_CARDS, now);
      log("Xoa the: %s", r.text);
      r.value1 = d.cards.count;
      break;
    }

    case CmdType::CARD_CLEAR:
      cards::clear(d.cards);
      markPersist(d, PERSIST_CARDS, now);
      log("Da xoa toan bo whitelist");
      break;

    case CmdType::RFID_SCAN:
      handleRfid(d, c.text, now, r);
      break;

    case CmdType::RESET_CONFIG:
      cfgrules::setDefaults(d.cfg);
      memset(&d.shadow, 0, sizeof(d.shadow));
      st.manualPumpActive = false;
      st.faultLock = false;
      st.dryRunCycles = 0;
      markPersist(d, PERSIST_CONFIG | PERSIST_SHADOW, now);
      d.configSeq++;
      st.telemetryDirty = true;
      log("Da khoi phuc cau hinh mac dinh");
      break;

    case CmdType::CLEAR_FAULT:
      st.faultLock = false;
      st.dryRunCycles = 0;
      log("Da xoa FAULT_LOCK");
      break;

    case CmdType::WAKE:
      break;
  }

  update(d, now);
  if (!sigEqual(before, sig(d))) st.telemetryDirty = true;

  r.autoMode = d.cfg.autoMode;
  r.pumpOn = st.pumpOn;
  r.gateOpen = st.gate == GateState::OPEN;
  if (c.type == CmdType::CARD_CLEAR) r.value1 = d.cards.count;
  return r;
}
