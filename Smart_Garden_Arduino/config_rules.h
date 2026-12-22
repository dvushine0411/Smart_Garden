// =============================================================================
//  config_rules.h — Bảng khóa cấu hình, giá trị mặc định, validate & clamp
//  (thuần C++, dùng chung cho Shared Attributes, RPC, Serial CLI và NVS)
// =============================================================================
#pragma once
#include "types.h"

enum class KeyKind : uint8_t { BOOL, INT, FLOAT };

struct ConfigKeyInfo {
  ConfigKey   key;
  const char* name;        // tên dùng trên ThingsBoard & Serial CLI
  KeyKind     kind;
  float       minVal;
  float       maxVal;
  float       defVal;
  bool        cloudShared; // có kéo về từ Shared Attributes hay không
};

namespace cfgrules {

const ConfigKeyInfo& info(ConfigKey k);
const ConfigKeyInfo* findByName(const char* name);   // nullptr nếu không có

void  setDefaults(SystemConfig& c);
float get(const SystemConfig& c, ConfigKey k);
// Gán 1 khóa đã clamp (không kiểm tra ràng buộc chéo)
void  setRaw(SystemConfig& c, ConfigKey k, float v);
float clampValue(ConfigKey k, float v);

// Ràng buộc chéo: soil_low < soil_high - 5. "preferHigh" = khóa vừa đặt là soil_high
void  enforceSoilPair(SystemConfig& c, bool preferHigh);
// Clamp toàn bộ (dùng khi nạp NVS có thể hỏng)
void  sanitize(SystemConfig& c);

// Áp dụng patch. Trả về false nếu patch không hợp lệ (vd. hiệu chuẩn đất sai) — khi đó không đổi gì.
bool  applyPatch(SystemConfig& c, const ConfigPatch& p, ErrCode* err);

void  patchClear(ConfigPatch& p);
void  patchSet(ConfigPatch& p, ConfigKey k, float v);
bool  patchHas(const ConfigPatch& p, ConfigKey k);

// Danh sách khóa shared, cách nhau bởi dấu phẩy (cho attributes/request)
size_t sharedKeysCsv(char* buf, size_t len);

// So sánh có dung sai (float)
bool  sameValue(ConfigKey k, float a, float b);

// Quy đổi ADC đất -> % (hỗ trợ cả dry > wet và dry < wet)
int32_t soilRawToPct(int32_t raw, int32_t dry, int32_t wet);
int32_t soilPctToRaw(int32_t pct, int32_t dry, int32_t wet);

// Ngưỡng bật bơm khi trời nóng: điểm giữa (soil_low + soil_high)/2 — tạo vùng trễ, tránh dao động quanh soil_high
int32_t hotSoilThreshold(const SystemConfig& c);

}  // namespace cfgrules
