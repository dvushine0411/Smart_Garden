// =============================================================================
//  rfid_manager.h — Đọc thẻ RC522 (SPI/VSPI). Kiểm tra whitelist nằm ở control_engine.
//  - Lọc quẹt lặp: cùng 1 thẻ để yên trên đầu đọc chỉ tính 1 lần (RFID_REPEAT_GUARD_MS)
//  - Tự phát hiện RC522 treo/rút dây và khởi tạo lại (RFID_HEALTH_CHECK_MS)
// =============================================================================
#pragma once
#include "types.h"

namespace rfid {

void begin();
// Gọi mỗi 50 ms từ Task_Safety. Trả true nếu có thẻ MỚI (uidOut = "A3 4F 12 9B")
bool poll(uint32_t now, char* uidOut, size_t len);
bool ready();
uint8_t version();

}  // namespace rfid
