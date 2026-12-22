// =============================================================================
//  control_engine.h — Máy trạng thái (FSM) & phân xử ưu tiên
//  EMERGENCY > MANUAL > AUTO. Mọi thay đổi trạng thái đều đi qua đây.
//  Thuần C++: KHÔNG gọi phần cứng, KHÔNG khóa mutex (người gọi phải giữ stateMutex).
// =============================================================================
#pragma once
#include "types.h"

class ControlEngine {
 public:
  using LogFn = void (*)(const char* msg);

  void setLogger(LogFn fn) { logFn_ = fn; }

  // Khởi tạo trạng thái ban đầu (bơm tắt, cổng đóng...)
  static void initState(SystemState& st);

  // Xử lý 1 lệnh từ Queue, sau đó chạy update() ngay để kết quả phản ánh trạng thái mới
  CommandResult handle(SharedData& d, const ControlCommand& cmd, uint32_t now);

  // Chạy FSM theo dữ liệu cảm biến hiện có trong d.st
  void update(SharedData& d, uint32_t now);

  static SystemMode mode(const SharedData& d);

 private:
  struct Sig {
    bool pumpOn; PumpReason pumpReason; GateState gate; GateReason gateReason;
    bool emergency, sirenOn, muted, autoMode, faultLock, faultDht, faultSoil, flame, gas;
    uint32_t scans;
  };
  static Sig sig(const SharedData& d);
  static bool sigEqual(const Sig& a, const Sig& b);

  void updateEmergency(SharedData& d, uint32_t now);
  void decidePump(SharedData& d, uint32_t now);
  void updateGate(SharedData& d, uint32_t now);
  void updateSiren(SharedData& d, uint32_t now);
  void applyPump(SharedData& d, bool on, PumpReason r, uint32_t now);
  void openGate(SharedData& d, GateReason r, bool timed, uint32_t now);
  void closeGate(SharedData& d, GateReason r);
  void beep(SharedData& d, BuzzerPattern p);
  static void markPersist(SharedData& d, uint8_t bits, uint32_t now);
  void handleRfid(SharedData& d, const char* uid, uint32_t now, CommandResult& r);
  void log(const char* fmt, ...);

  LogFn logFn_ = nullptr;
};
