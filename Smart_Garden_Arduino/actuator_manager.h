// =============================================================================
//  actuator_manager.h — Relay bơm, Servo MG90S cổng, Active Buzzer (non-blocking)
//  Quy ước 1 Task ghi / 1 thiết bị:
//    - Relay bơm: Task_Env (ngay sau control_engine)  [+ chốt chặn cứng ở Task_Safety]
//    - Servo + Buzzer: Task_Safety (mỗi 50 ms)
// =============================================================================
#pragma once
#include "types.h"

namespace actuators {

// Gọi ĐẦU TIÊN trong setup(): ghi mức TẮT trước khi bật OUTPUT để relay không nháy lúc khởi động
void beginEarly();
void begin();

void setPump(bool on, uint32_t now);
bool pumpIsOn();
bool pumpHardTripped();
// Chốt chặn cuối: bơm bật liên tục quá PUMP_HARD_LIMIT_MS -> cưỡng bức tắt (kể cả khi Task_Env treo)
void pumpHardLimitCheck(uint32_t now);

void updateGate(GateState target, uint32_t now);
int  servoAngle();

void updateBuzzer(uint32_t now, bool siren, uint32_t beepSeq, BuzzerPattern pattern);

}  // namespace actuators
