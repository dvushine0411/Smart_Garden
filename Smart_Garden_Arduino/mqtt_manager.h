// =============================================================================
//  mqtt_manager.h — Wi-Fi + ThingsBoard MQTT (Telemetry, Shared Attributes, Two-way RPC)
//  Chạy trong Task_Cloud_MQTT (Core 0, ưu tiên thấp). Mất mạng không ảnh hưởng logic local.
// =============================================================================
#pragma once
#include "types.h"

namespace cloud {

void taskFn(void* arg);
bool configured();   // secrets.h đã được điền chưa

}  // namespace cloud
