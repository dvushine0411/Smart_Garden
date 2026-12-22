#include "actuator_manager.h"
#include "app_state.h"
#include <ESP32Servo.h>

namespace actuators {

namespace {

constexpr uint8_t RELAY_ON = RELAY_ACTIVE_LOW ? LOW : HIGH;
constexpr uint8_t RELAY_OFF = RELAY_ACTIVE_LOW ? HIGH : LOW;
constexpr uint8_t BUZ_ON = BUZZER_ACTIVE_LOW ? LOW : HIGH;
constexpr uint8_t BUZ_OFF = BUZZER_ACTIVE_LOW ? HIGH : LOW;

portMUX_TYPE pumpMux = portMUX_INITIALIZER_UNLOCKED;
bool pumpOn = false;
bool pumpRelayPhysicalOn = false;
uint32_t pumpPulseSince = 0;
bool hardTripped = false;
uint32_t pumpOnSince = 0;

Servo servo;
bool servoAttached = false;
int curAngle = SERVO_ANGLE_CLOSED;
uint32_t lastMoveMs = 0;

// ---- Còi: mở cửa kêu 3 nốt "ting ting ting" cao dần rồi tắt; khẩn cấp kêu liền 3s rồi tắt ----
const uint16_t PAT_OPEN_DUR[]  = {110, 70, 110, 70, 110};
const uint16_t PAT_OPEN_FREQ[] = {2000, 0, 2500, 0, 3000};

const uint16_t* curDur = nullptr;
const uint16_t* curFreq = nullptr;
uint8_t curLen = 0;
uint8_t step = 0;
uint32_t stepStart = 0;
uint32_t lastSeq = 0;
bool prevSiren = false;
bool alarmBeeping = false;
uint32_t alarmStartMs = 0;
bool buzLevelOn = false;
uint16_t buzCurFreq = 0;

void buzzerWrite(bool on, uint16_t freq = 2500) {
  if (on == buzLevelOn && (!on || freq == buzCurFreq)) return;
  buzLevelOn = on;
  buzCurFreq = on ? freq : 0;
#if PASSIVE_BUZZER && defined(ESP32)
  if (on) {
    tone(PIN_BUZZER, freq);
  } else {
    noTone(PIN_BUZZER);
    digitalWrite(PIN_BUZZER, BUZ_OFF);
  }
#else
  digitalWrite(PIN_BUZZER, on ? BUZ_ON : BUZ_OFF);
#endif
}

void startMelody(const uint16_t* dur, const uint16_t* freq, uint8_t len, uint32_t now) {
  curDur = dur;
  curFreq = freq;
  curLen = len;
  step = 0;
  stepStart = now;
  buzzerWrite(freq[0] > 0, freq[0]);
}

void attachServo() {
  if (servoAttached) return;
  servo.setPeriodHertz(50);
  servo.attach(PIN_SERVO, SERVO_MIN_US, SERVO_MAX_US);
  servoAttached = true;
}

}  // namespace

void beginEarly() {
  digitalWrite(PIN_PUMP_RELAY, RELAY_OFF);   // chốt mức TẮT trước
  pinMode(PIN_PUMP_RELAY, OUTPUT);
  digitalWrite(PIN_PUMP_RELAY, RELAY_OFF);
  digitalWrite(PIN_BUZZER, BUZ_OFF);
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, BUZ_OFF);
}

void begin() {
  // Dùng timer 1 cho Servo để tránh trùng timer 0 của tone() trên ESP32
  ESP32PWM::allocateTimer(1);
  attachServo();
  servo.write(SERVO_ANGLE_CLOSED);
  curAngle = SERVO_ANGLE_CLOSED;
  lastMoveMs = millis();
}

void setPump(bool on, uint32_t now) {
  bool relayChange = false;
  bool relayTarget = false;
  portENTER_CRITICAL(&pumpMux);
  if (!on) hardTripped = false;                 // lệnh TẮT xóa chốt
  if (on && hardTripped) on = false;            // đã bị chốt chặn cứng: chờ lệnh TẮT rồi BẬT lại
  if (on != pumpOn) {
    pumpOn = on;
    if (on) {
      pumpOnSince = now;
      pumpPulseSince = now;
      pumpRelayPhysicalOn = true;
    } else {
      pumpRelayPhysicalOn = false;
    }
    relayChange = true;
    relayTarget = pumpRelayPhysicalOn;
  }
  portEXIT_CRITICAL(&pumpMux);
  if (relayChange) digitalWrite(PIN_PUMP_RELAY, relayTarget ? RELAY_ON : RELAY_OFF);
}

bool pumpIsOn() {
  portENTER_CRITICAL(&pumpMux);
  bool v = pumpOn;
  portEXIT_CRITICAL(&pumpMux);
  return v;
}

bool pumpHardTripped() {
  portENTER_CRITICAL(&pumpMux);
  bool v = hardTripped;
  portEXIT_CRITICAL(&pumpMux);
  return v;
}

void pumpHardLimitCheck(uint32_t now) {
  bool trip = false;
  bool relayChange = false;
  bool relayTarget = false;
  portENTER_CRITICAL(&pumpMux);
  if (pumpOn && (now - pumpOnSince) >= PUMP_HARD_LIMIT_MS) {
    pumpOn = false;
    pumpRelayPhysicalOn = false;
    hardTripped = true;
    trip = true;
    relayChange = true;
    relayTarget = false;
  } else if (pumpOn) {
    // Chế độ bơm chậm: chạy PUMP_PULSE_ON_MS (1s), nghỉ PUMP_PULSE_OFF_MS (4s)
    const uint32_t dur = pumpRelayPhysicalOn ? PUMP_PULSE_ON_MS : PUMP_PULSE_OFF_MS;
    if ((now - pumpPulseSince) >= dur) {
      pumpRelayPhysicalOn = !pumpRelayPhysicalOn;
      pumpPulseSince = now;
      relayChange = true;
      relayTarget = pumpRelayPhysicalOn;
    }
  }
  portEXIT_CRITICAL(&pumpMux);
  if (relayChange) digitalWrite(PIN_PUMP_RELAY, relayTarget ? RELAY_ON : RELAY_OFF);
  if (trip) {
    logf("ACT", "CHOT CHAN CUNG: bom chay qua %lu ms -> cuong buc TAT", (unsigned long)PUMP_HARD_LIMIT_MS);
  }
}

// Servo quay từng bước SERVO_STEP_DEG mỗi 50 ms: giảm dòng đỉnh MG90S -> tránh sụt áp reset ESP32
void updateGate(GateState target, uint32_t now) {
  const int want = (target == GateState::OPEN) ? SERVO_ANGLE_OPEN : SERVO_ANGLE_CLOSED;
  if (curAngle != want) {
    attachServo();
    if (curAngle < want) curAngle = (curAngle + SERVO_STEP_DEG > want) ? want : curAngle + SERVO_STEP_DEG;
    else curAngle = (curAngle - SERVO_STEP_DEG < want) ? want : curAngle - SERVO_STEP_DEG;
    servo.write(curAngle);
    lastMoveMs = now;
  }
#if SERVO_DETACH_WHEN_IDLE
  else if (servoAttached && (now - lastMoveMs) >= SERVO_DETACH_IDLE_MS) {
    servo.detach();
    servoAttached = false;
  }
#endif
}

int servoAngle() { return curAngle; }

void updateBuzzer(uint32_t now, bool siren, uint32_t beepSeq, BuzzerPattern pattern) {
  // 1. Khẩn cấp (lửa/gas): kêu liền 1 lúc ALARM_BUZZER_DURATION_MS (3 giây) rồi tự tắt
  if (siren && !prevSiren) {
    alarmBeeping = true;
    alarmStartMs = now;
    curDur = nullptr;
    buzzerWrite(true, 2500);
  }
  prevSiren = siren;

  if (alarmBeeping) {
    lastSeq = beepSeq; // bỏ qua bíp cửa trong lúc đang báo khẩn cấp
    if ((now - alarmStartMs) >= ALARM_BUZZER_DURATION_MS) {
      alarmBeeping = false;
      buzzerWrite(false);
    }
    return;
  }

  // 2. Mở cửa bằng RFID: chỉ kêu 3 nốt "ting ting ting" rồi tắt luôn
  if (beepSeq != lastSeq) {
    lastSeq = beepSeq;
    if (pattern == BuzzerPattern::BEEP_1) {
      startMelody(PAT_OPEN_DUR, PAT_OPEN_FREQ, 5, now);
    }
  }

  if (!curDur) { buzzerWrite(false); return; }
  while ((now - stepStart) >= curDur[step]) {
    stepStart += curDur[step];
    step++;
    if (step >= curLen) {
      curDur = nullptr;
      curFreq = nullptr;
      buzzerWrite(false);
      return;
    }
    buzzerWrite(curFreq[step] > 0, curFreq[step]);
  }
}

}  // namespace actuators
