// =============================================================================
//  types.h — Struct trạng thái, enum chế độ/ưu tiên, lệnh Queue
//  File này thuần C++ (không phụ thuộc Arduino) để dùng chung cho firmware
//  và bộ kiểm thử giả lập trên máy tính.
// =============================================================================
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "config.h"

// -----------------------------------------------------------------------------
// Enum trạng thái
// -----------------------------------------------------------------------------
enum class SystemMode : uint8_t { AUTO, MANUAL, EMERGENCY };

enum class PumpReason : uint8_t {
  IDLE, AUTO_SOIL, AUTO_TEMP, MANUAL, FIRE_SAFETY, COOLDOWN, FAULT_LOCK
};

enum class GateState : uint8_t { CLOSED, OPEN };

enum class GateReason : uint8_t { IDLE, RFID_ALLOW, RFID_DENY, MANUAL, EMERGENCY };

enum class GateAction : uint8_t { OPEN, CLOSE, PULSE };

enum class BuzzerPattern : uint8_t { NONE, BEEP_1, BEEP_3, BEEP_2 };

const char* modeName(SystemMode m);
const char* pumpReasonName(PumpReason r);
const char* gateStateName(GateState g);
const char* gateReasonName(GateReason r);

// -----------------------------------------------------------------------------
// Cấu hình (lưu NVS, chỉnh qua Shared Attributes / RPC / Serial CLI)
// -----------------------------------------------------------------------------
struct SystemConfig {
  bool     autoMode;
  int32_t  soilLow;            // %
  int32_t  soilHigh;           // %
  float    tempHigh;           // °C
  int32_t  gasThreshold;       // ADC raw (sau cầu chia áp)
  int32_t  gateAutoCloseMs;
  int32_t  maxPumpRunMs;
  int32_t  pumpCooldownMs;
  bool     safetyPumpOnFire;
  bool     autoOpenGateOnEmergency;
  int32_t  manualPumpTimeoutMs;
  int32_t  telemetryIntervalMs;
  int32_t  soilAdcDry;         // ADC khi khô (ngoài không khí)
  int32_t  soilAdcWet;         // ADC khi ướt (ngâm nước)
};

// Danh sách khóa cấu hình — thứ tự này dùng cho ConfigPatch/ConfigShadow
enum class ConfigKey : uint8_t {
  AUTO_MODE = 0,
  SOIL_LOW,
  SOIL_HIGH,
  TEMP_HIGH,
  GAS_THRESHOLD,
  GATE_AUTO_CLOSE_MS,
  MAX_PUMP_RUN_MS,
  PUMP_COOLDOWN_MS,
  SAFETY_PUMP_ON_FIRE,
  AUTO_OPEN_GATE_ON_EMERGENCY,
  MANUAL_PUMP_TIMEOUT_MS,
  TELEMETRY_INTERVAL_MS,
  SOIL_ADC_DRY,
  SOIL_ADC_WET,
  COUNT
};
static constexpr int CONFIG_KEY_COUNT = static_cast<int>(ConfigKey::COUNT);

// Bản vá cấu hình: chỉ các khóa có bit trong mask được áp dụng (nguyên tử, 1 lần ghi NVS)
struct ConfigPatch {
  uint16_t mask;
  float    values[CONFIG_KEY_COUNT];
  bool     fromSharedAttr;     // true = đến từ Shared Attributes -> cập nhật cả shadow
};

// "Bóng" của Shared Attributes trên Cloud lần cuối thiết bị thấy được.
// Dùng để KHÔNG ghi đè thay đổi local (CLI/RPC) bằng giá trị cũ trên Cloud khi kết nối lại.
struct ConfigShadow {
  uint16_t validMask;
  float    values[CONFIG_KEY_COUNT];
};

// -----------------------------------------------------------------------------
// Whitelist thẻ RFID
// -----------------------------------------------------------------------------
static constexpr size_t UID_STR_LEN = 30;   // UID 10 byte: "AA BB ... JJ" = 29 ký tự + '\0'

struct CardList {
  uint8_t count;
  char    uids[RFID_MAX_CARDS][UID_STR_LEN];
};

// -----------------------------------------------------------------------------
// Trạng thái hệ thống (bảo vệ bởi stateMutex)
// -----------------------------------------------------------------------------
struct SystemState {
  // --- Cảm biến ---
  float    temperature;       // NAN nếu chưa có / lỗi
  float    humidity;
  int32_t  soilPct;
  int32_t  soilRaw;
  int32_t  gasRaw;
  bool     gasDetected;
  bool     flameDetected;
  bool     gasWarmup;
  bool     faultDht;
  bool     faultSoil;
  bool     soilValid;         // đã có ít nhất 1 lần đọc đất hợp lệ
  bool     rfidReady;
  bool     simActive;         // đang có giá trị giả lập (lệnh sim) — báo lên Cloud để tránh nhầm

  // --- Bơm ---
  bool       pumpOn;
  PumpReason pumpReason;
  uint32_t   pumpStartMs;
  uint32_t   pumpStopMs;
  bool       pumpEverStopped;
  int32_t    soilAtPumpStart;
  uint8_t    dryRunCycles;
  bool       faultLock;
  bool       manualPumpActive;
  uint32_t   manualPumpStartMs;
  bool       fireRunLimited;    // bơm chữa cháy vừa chạm max_pump_run_ms -> đang nghỉ giữa 2 đợt

  // --- Cổng ---
  GateState  gate;
  GateReason gateReason;
  bool       gateTimed;
  uint32_t   gateCloseAtMs;
  bool       gateByEmergency;
  uint32_t   gateReasonHoldUntilMs;

  // --- Khẩn cấp / còi ---
  bool       emergency;
  uint32_t   lastHazardMs;
  bool       alarmMuted;
  uint32_t   muteUntilMs;
  bool       sirenOn;
  uint32_t   beepSeq;          // tăng mỗi lần yêu cầu bíp -> Task_Safety phát
  BuzzerPattern beepPattern;

  // --- RFID ---
  char       lastUid[UID_STR_LEN];
  bool       lastUidValid;
  uint32_t   rfidScanCount;

  // --- Kết nối ---
  bool       wifiConnected;
  bool       mqttConnected;
  int32_t    rssi;

  // --- Đồng bộ ---
  bool       telemetryDirty;
};

// Gói dữ liệu dùng chung giữa các Task (toàn bộ được bảo vệ bởi stateMutex)
enum PersistBits : uint8_t { PERSIST_CONFIG = 1, PERSIST_CARDS = 2, PERSIST_SHADOW = 4 };

// Mỗi lần quẹt thẻ = 1 sự kiện riêng, gửi lên Cloud để lưu lịch sử ra vào
struct AccessEvent {
  char     uid[UID_STR_LEN];
  bool     allowed;
  uint32_t atMs;
};
struct AccessLog {            // hàng đợi vòng, items[head] là sự kiện cũ nhất
  AccessEvent items[ACCESS_EVENT_QUEUE];
  uint8_t     head;
  uint8_t     count;
  uint32_t    seq;            // tổng số sự kiện từng ghi (để biết hàng đợi có đổi khi đang gửi)
};

struct SharedData {
  SystemConfig cfg;
  CardList     cards;
  ConfigShadow shadow;
  SystemState  st;
  AccessLog    access;
  uint8_t      persistMask;
  uint32_t     persistDueMs;
  uint32_t     configSeq;     // tăng mỗi khi cấu hình đổi -> Cloud gửi lại client attributes
};

// -----------------------------------------------------------------------------
// Lệnh điều khiển (Queue) & kết quả
// -----------------------------------------------------------------------------
enum class CmdType : uint8_t {
  SET_CONFIG,       // patch
  SET_PUMP,         // arg = 0/1
  SET_GATE,         // arg = GateAction
  SILENCE_ALARM,    // arg = giây (0 = bỏ tắt tiếng)
  CARD_ADD,         // text
  CARD_REMOVE,      // text
  CARD_CLEAR,
  CARD_ADD_LAST,
  RFID_SCAN,        // text = UID vừa quẹt
  RESET_CONFIG,
  CLEAR_FAULT,
  WAKE              // cảm biến an toàn vừa đổi trạng thái -> chạy engine ngay
};

enum class CmdSource : uint8_t { LOCAL, SERIAL_CLI, CLOUD };

// Phương thức RPC gốc (để tạo phản hồi đúng định dạng)
enum class RpcMethod : uint8_t {
  NONE, SET_AUTO_MODE, SET_PUMP, SET_GATE, SILENCE_ALARM, ADD_CARD, REMOVE_CARD,
  CALIBRATE_SOIL, SET_CONFIG, CLEAR_FAULT
};

enum class ErrCode : uint8_t {
  NONE, EMERGENCY_ACTIVE, BAD_PARAM, BAD_UID, CARDS_FULL, NOT_FOUND, NO_LAST_UID,
  BAD_CALIB, BUSY, UNKNOWN_METHOD
};
const char* errName(ErrCode e);

struct ControlCommand {
  CmdType     type;
  CmdSource   source;
  RpcMethod   method;
  int32_t     rpcId;          // -1 nếu không phải RPC
  int32_t     arg;
  char        text[UID_STR_LEN];
  ConfigPatch patch;
};

struct CommandResult {
  int32_t   rpcId;
  RpcMethod method;
  CmdSource source;
  CmdType   type;
  bool      ok;
  ErrCode   err;
  bool      autoMode;
  bool      pumpOn;
  bool      gateOpen;
  int32_t   value1;           // số thẻ / soil dry / ...
  int32_t   value2;           // soil wet / ...
  char      text[UID_STR_LEN];
};
