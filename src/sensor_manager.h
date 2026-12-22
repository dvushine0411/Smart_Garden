// =============================================================================
//  sensor_manager.h — DHT11/DHT22, độ ẩm đất (ADC1 median), MQ-2, cảm biến lửa
// =============================================================================
#pragma once
#include "types.h"

// Kết quả cho Task_Safety (mỗi 50 ms)
struct SafetyReading {
  bool    flame;
  bool    gas;
  int32_t gasRaw;    // -1 nếu không dùng analog
  bool    warmup;
};

// Kết quả cho Task_Env
struct EnvReading {
  bool    dhtUpdated;    // có kết quả DHT mới (thành công hoặc chuyển sang lỗi)
  float   temperature;   // NAN nếu lỗi
  float   humidity;
  bool    faultDht;
  bool    soilUpdated;
  int32_t soilRaw;
  bool    soilOk;        // lần đọc này hợp lệ
  bool    faultSoil;     // lỗi sau N lần liên tiếp
  int32_t soilPctOverride;  // >=0 nếu đang giả lập (sim soil)
};

namespace sensors {

void begin();

// Task_Safety: đọc lửa/gas có debounce 3 mẫu + hysteresis + thời gian làm nóng MQ-2
void pollSafety(uint32_t now, int32_t gasThreshold, SafetyReading& out);

// Task_Env: đọc DHT mỗi 2,5 s, đất mỗi 2 s (tự kiểm tra đến hạn)
void pollEnv(uint32_t now, EnvReading& out);

// Đọc ngay ADC đất (median 15 mẫu) — dùng cho "calib dry/wet". Trả false nếu bất thường.
bool readSoilRawNow(int32_t& raw);

// ---- Giả lập qua Serial CLI (lệnh "sim ...") ----
struct SimState {
  int32_t soilPct;    // -1 = tắt
  float   temp;       // NAN = tắt
  float   hum;        // NAN = tắt
  int8_t  flame;      // -1 = tắt
  int32_t gasRaw;     // -1 = tắt
  bool    dhtFail;
};
void simSet(const SimState& s);
SimState simGet();
bool simActive();
void simClear();

}  // namespace sensors
