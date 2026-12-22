// Host shim: Task Watchdog — được hiện thực thật trong sim (task treo -> in @hw WDT_TIMEOUT và thoát mã 42)
#pragma once
#include <Arduino.h>
typedef int esp_err_t;
esp_err_t esp_task_wdt_init(uint32_t timeout_s, bool panic);
esp_err_t esp_task_wdt_add(TaskHandle_t t);
esp_err_t esp_task_wdt_reset();
