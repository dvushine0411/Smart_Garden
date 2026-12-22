// =============================================================================
//  storage_manager.h — Lưu/nạp cấu hình, whitelist UID, shadow Cloud (Preferences/NVS)
//  Mỗi blob có header {magic, version, size, crc32} -> dữ liệu hỏng tự về mặc định.
//  CHỈ gọi từ setup() và Task_Env (Preferences không thread-safe).
// =============================================================================
#pragma once
#include "types.h"

namespace storage {

bool begin();
// Nạp toàn bộ; trường nào thiếu/hỏng thì dùng mặc định
void loadAll(SystemConfig& cfg, CardList& cards, ConfigShadow& shadow);
bool saveConfig(const SystemConfig& cfg);
bool saveCards(const CardList& cards);
bool saveShadow(const ConfigShadow& shadow);

uint32_t crc32(const uint8_t* data, size_t len);

}  // namespace storage
