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
bool hardTripped = false;
uint32_t pumpOnSince = 0;

Servo servo;
bool servoAttached = false;
int curAngle = SERVO_ANGLE_CLOSED;
uint32_t lastMoveMs = 0;

// ---- Còi: mỗi mẫu là dãy thời lượng [bật, tắt, bật, tắt...] (ms) ----
const uint16_t PAT_BEEP1[] = {120};
const uint16_t PAT_BEEP2[] = {80, 80, 80};
const uint16_t PAT_BEEP3[] = {100, 100, 100, 100, 100};
const uint16_t PAT_SIREN[] = {350, 150};   // lặp vô hạn khi khẩn cấp

const uint16_t* curPat = nullptr;
uint8_t curLen = 0;
uint8_t step = 0;
uint32_t stepStart = 0;
bool loopPat = false;
uint32_t lastSeq = 0;
bool buzLevelOn = false;

void buzzerWrite(bool on) {
  if (on == buzLevelOn) return;
  buzLevelOn = on;
  digitalWrite(PIN_BUZZER, on ? BUZ_ON : BUZ_OFF);
}

void startPattern(const uint16_t* p, uint8_t len, bool loop, uint32_t now) {
  curPat = p;
  curLen = len;
  step = 0;
  stepStart = now;
  loopPat = loop;
  buzzerWrite(true);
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
  // ESP32Servo dùng LEDC; còi dùng digitalWrite (không tone()) nên không tranh timer
  ESP32PWM::allocateTimer(0);
  attachServo();
  servo.write(SERVO_ANGLE_CLOSED);
  curAngle = SERVO_ANGLE_CLOSED;
  lastMoveMs = millis();
}

void setPump(bool on, uint32_t now) {
  bool changed = false;
  portENTER_CRITICAL(&pumpMux);
  if (!on) hardTripped = false;                 // lệnh TẮT xóa chốt
  if (on && hardTripped) on = false;            // đã bị chốt chặn cứng: chờ lệnh TẮT rồi BẬT lại
  if (on != pumpOn) {
    pumpOn = on;
    if (on) pumpOnSince = now;
    changed = true;
  }
  portEXIT_CRITICAL(&pumpMux);
  if (changed) digitalWrite(PIN_PUMP_RELAY, on ? RELAY_ON : RELAY_OFF);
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
  portENTER_CRITICAL(&pumpMux);
  if (pumpOn && (now - pumpOnSince) >= PUMP_HARD_LIMIT_MS) {
    pumpOn = false;
    hardTripped = true;
    trip = true;
  }
  portEXIT_CRITICAL(&pumpMux);
  if (trip) {
    digitalWrite(PIN_PUMP_RELAY, RELAY_OFF);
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
  // Còi khẩn cấp ưu tiên cao nhất
  if (siren) {
    if (curPat != PAT_SIREN) startPattern(PAT_SIREN, 2, true, now);
    lastSeq = beepSeq;   // bỏ qua bíp ngắn khi đang hú
  } else {
    if (curPat == PAT_SIREN) { curPat = nullptr; buzzerWrite(false); }
    if (beepSeq != lastSeq) {
      lastSeq = beepSeq;
      switch (pattern) {
        case BuzzerPattern::BEEP_1: startPattern(PAT_BEEP1, 1, false, now); break;
        case BuzzerPattern::BEEP_2: startPattern(PAT_BEEP2, 3, false, now); break;
        case BuzzerPattern::BEEP_3: startPattern(PAT_BEEP3, 5, false, now); break;
        default: break;
      }
    }
  }
  if (!curPat) { buzzerWrite(false); return; }
  // Tiến các bước theo thời gian (không chặn)
  while ((now - stepStart) >= curPat[step]) {
    stepStart += curPat[step];
    step++;
    if (step >= curLen) {
      if (loopPat) step = 0;
      else { curPat = nullptr; buzzerWrite(false); return; }
    }
    buzzerWrite((step % 2) == 0);
  }
}

}  // namespace actuators
