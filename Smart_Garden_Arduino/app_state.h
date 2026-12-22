// =============================================================================
//  app_state.h — Dữ liệu dùng chung giữa các Task + công cụ đồng bộ & log
// =============================================================================
#pragma once
#include <Arduino.h>
#include "types.h"
#include "control_engine.h"

extern SharedData        g_data;          // bảo vệ bởi g_stateMutex
extern SemaphoreHandle_t g_stateMutex;
extern QueueHandle_t     g_controlQueue;  // ControlCommand -> control_engine (Task_Env)
extern QueueHandle_t     g_resultQueue;   // CommandResult (RPC) -> Task_Cloud_MQTT
extern TaskHandle_t      g_safetyTask;
extern TaskHandle_t      g_envTask;
extern TaskHandle_t      g_cloudTask;
extern ControlEngine     g_engine;

// Khóa RAII: KHÔNG giữ khóa khi vTaskDelay / đọc DHT / gửi-nhận mạng / ghi NVS
class StateLock {
 public:
  StateLock() { xSemaphoreTake(g_stateMutex, portMAX_DELAY); }
  ~StateLock() { xSemaphoreGive(g_stateMutex); }
  StateLock(const StateLock&) = delete;
  StateLock& operator=(const StateLock&) = delete;
};

// Gửi lệnh vào controlQueue (không chặn lâu). Trả false nếu Queue đầy.
bool sendCommand(const ControlCommand& c, uint32_t waitMs = 0);
// Đánh thức Task_Cloud_MQTT để đẩy telemetry ngay
void notifyCloud();
// Chụp nhanh toàn bộ dữ liệu dùng chung (dưới mutex)
void snapshot(SharedData& out);

// Log 1 dòng nguyên tử (không bị trộn giữa các Task)
void logf(const char* tag, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
