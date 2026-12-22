// =============================================================================
//  serial_cli.h — Giao diện lệnh qua Serial (115200) để test/hiệu chuẩn nhanh
//  Chạy trong Task_Env (đọc không chặn). Lệnh đổi trạng thái đi qua controlQueue.
// =============================================================================
#pragma once
#include "types.h"

namespace cli {

void poll(uint32_t now);
void printResult(const CommandResult& r);
void printHelp();
// Xử lý 1 dòng lệnh (dùng nội bộ & cho kiểm thử)
void handleLine(char* line);

}  // namespace cli
