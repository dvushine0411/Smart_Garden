// =============================================================================
//  display_manager.h — (Tùy chọn, ENABLE_OLED=1) OLED 0.96" SSD1306 I2C
//  Gọi từ Task_Env. Khi ENABLE_OLED=0 các hàm rỗng (không tốn tài nguyên).
// =============================================================================
#pragma once
#include <stdint.h>

namespace display {

void begin();
void update(uint32_t now);   // tự giới hạn 1 lần / giây

}  // namespace display
