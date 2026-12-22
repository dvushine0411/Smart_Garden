#include "app_state.h"
#include <stdarg.h>

SharedData        g_data;
SemaphoreHandle_t g_stateMutex = nullptr;
QueueHandle_t     g_controlQueue = nullptr;
QueueHandle_t     g_resultQueue = nullptr;
TaskHandle_t      g_safetyTask = nullptr;
TaskHandle_t      g_envTask = nullptr;
TaskHandle_t      g_cloudTask = nullptr;
ControlEngine     g_engine;

bool sendCommand(const ControlCommand& c, uint32_t waitMs) {
  if (!g_controlQueue) return false;
  return xQueueSend(g_controlQueue, &c, pdMS_TO_TICKS(waitMs)) == pdTRUE;
}

void notifyCloud() {
  if (g_cloudTask) xTaskNotifyGive(g_cloudTask);
}

void snapshot(SharedData& out) {
  StateLock lock;
  out = g_data;
}

void logf(const char* tag, const char* fmt, ...) {
  char buf[224];
  int n = snprintf(buf, sizeof(buf), "[%7lu][%s] ", (unsigned long)millis(), tag);
  if (n < 0) return;
  va_list ap;
  va_start(ap, fmt);
  int m = vsnprintf(buf + n, sizeof(buf) - (size_t)n - 2, fmt, ap);
  va_end(ap);
  if (m < 0) return;
  size_t len = (size_t)n + (size_t)m;
  if (len > sizeof(buf) - 2) len = sizeof(buf) - 2;
  buf[len++] = '\n';
  Serial.write((const uint8_t*)buf, len);   // 1 lần ghi = 1 dòng nguyên vẹn
}
