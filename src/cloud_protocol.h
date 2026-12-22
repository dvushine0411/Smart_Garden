// =============================================================================
//  cloud_protocol.h — Hợp đồng dữ liệu ThingsBoard (JSON) — thuần C++ + ArduinoJson v7
//  Tách khỏi mqtt_manager để kiểm thử được trên máy tính.
// =============================================================================
#pragma once
#include "types.h"

namespace cloudproto {

struct DeviceInfo {
  const char* fwVersion;
  const char* board;
  char        mac[18];
  char        ip[16];
  uint32_t    freeHeap;
  int32_t     rssi;
};

enum class RpcKind : uint8_t { GETTER, COMMAND, ERROR };
enum class RpcGetter : uint8_t { AUTO_MODE, PUMP_STATE, GATE_STATE, SYSTEM_STATE, LIST_CARDS, CONFIG };

struct RpcDecision {
  RpcKind        kind;
  RpcGetter      getter;
  ErrCode        err;
  ControlCommand cmd;
};

// Khởi tạo một lệnh rỗng
void makeCommand(ControlCommand& c, CmdType t, CmdSource s);

// ---- Telemetry / Attributes (trả về số byte, 0 nếu buffer không đủ) ----
size_t buildTelemetry(const SharedData& d, uint32_t uptimeS, char* buf, size_t len);
// 1 lần quẹt thẻ: {"access_event":{"uid":"..","ok":true,"age_ms":120}}; age_ms = đã xảy ra bao lâu trước khi gửi
size_t buildAccessEvent(const AccessEvent& e, uint32_t now, char* buf, size_t len);
size_t buildClientAttributes(const SharedData& d, const DeviceInfo& info, char* buf, size_t len);
size_t buildAttributeRequest(char* buf, size_t len);

// ---- RPC ----
bool   decodeRpc(const char* payload, size_t len, int32_t rpcId, RpcDecision& out);
size_t buildGetterResponse(RpcGetter g, const SharedData& d, uint32_t uptimeS, char* buf, size_t len);
size_t buildCommandResponse(const CommandResult& r, char* buf, size_t len);
size_t buildError(ErrCode e, char* buf, size_t len);

// ---- Shared Attributes ----
// isResponse=true: phản hồi của attributes/request ({"shared":{...}}) — chỉ áp dụng khóa có giá trị KHÁC shadow
// isResponse=false: cập nhật đẩy từ Cloud ({key:value}) — luôn áp dụng
// Trả true nếu patch có ít nhất 1 khóa.
bool decodeSharedAttributes(const char* payload, size_t len, bool isResponse, const ConfigShadow& shadow,
                            ConfigPatch& out);

}  // namespace cloudproto
