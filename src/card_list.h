// =============================================================================
//  card_list.h — Chuẩn hóa UID & quản lý whitelist thẻ RFID (thuần C++)
// =============================================================================
#pragma once
#include "types.h"

namespace cards {

// Chuẩn hóa "a34f129b", "A3:4F:12:9B", "A3-4F-12-9B" -> "A3 4F 12 9B".
// Chấp nhận 4..10 byte. Trả false nếu không hợp lệ.
bool normalizeUid(const char* in, char* out, size_t outLen);
void uidBytesToString(const uint8_t* bytes, uint8_t len, char* out, size_t outLen);

void clear(CardList& l);
int  find(const CardList& l, const char* normUid);       // -1 nếu không có
bool contains(const CardList& l, const char* normUid);
// Trả: NONE (đã thêm hoặc đã có sẵn), CARDS_FULL, BAD_UID
ErrCode add(CardList& l, const char* uid, bool* added = nullptr);
ErrCode remove(CardList& l, const char* uid);
void loadDefaults(CardList& l);
// Kiểm tra / sửa dữ liệu nạp từ NVS
void sanitize(CardList& l);

}  // namespace cards
