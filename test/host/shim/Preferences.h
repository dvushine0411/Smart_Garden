#pragma once
#include <Arduino.h>
#include <string>
// NVS giả lập: lưu vào file SIM_NVS_FILE (mặc định ./sim_nvs.bin) -> kiểm thử được "khởi động lại"
class Preferences {
 public:
  bool begin(const char* ns, bool readOnly = false);
  void end() {}
  size_t putBytes(const char* key, const void* value, size_t len);
  size_t getBytesLength(const char* key);
  size_t getBytes(const char* key, void* buf, size_t maxLen);
  bool clear();
 private:
  std::string ns_;
};
