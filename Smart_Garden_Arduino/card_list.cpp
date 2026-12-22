#include "card_list.h"
#include <string.h>
#include <stdio.h>
#include <ctype.h>

namespace cards {

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  c = (char)toupper((unsigned char)c);
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void uidBytesToString(const uint8_t* bytes, uint8_t len, char* out, size_t outLen) {
  if (!out || outLen == 0) return;
  out[0] = '\0';
  size_t pos = 0;
  for (uint8_t i = 0; i < len; i++) {
    int n = snprintf(out + pos, outLen - pos, i ? " %02X" : "%02X", bytes[i]);
    if (n < 0 || (size_t)n >= outLen - pos) break;
    pos += (size_t)n;
  }
}

bool normalizeUid(const char* in, char* out, size_t outLen) {
  if (!in || !out) return false;
  uint8_t bytes[10];
  int nibbles = 0;
  uint8_t cur = 0;
  for (const char* p = in; *p; ++p) {
    char c = *p;
    if (c == ' ' || c == ':' || c == '-' || c == '\t' || c == '"') continue;
    int v = hexVal(c);
    if (v < 0) return false;
    if (nibbles >= 20) return false;
    cur = (uint8_t)((cur << 4) | v);
    nibbles++;
    if ((nibbles & 1) == 0) { bytes[nibbles / 2 - 1] = cur; cur = 0; }
  }
  if ((nibbles & 1) != 0) return false;
  const int n = nibbles / 2;
  if (n < 4 || n > 10) return false;
  uidBytesToString(bytes, (uint8_t)n, out, outLen);
  return true;
}

void clear(CardList& l) { memset(&l, 0, sizeof(l)); }

int find(const CardList& l, const char* normUid) {
  for (int i = 0; i < l.count && i < RFID_MAX_CARDS; i++)
    if (strcmp(l.uids[i], normUid) == 0) return i;
  return -1;
}

bool contains(const CardList& l, const char* normUid) { return find(l, normUid) >= 0; }

ErrCode add(CardList& l, const char* uid, bool* added) {
  if (added) *added = false;
  char norm[UID_STR_LEN];
  if (!normalizeUid(uid, norm, sizeof(norm))) return ErrCode::BAD_UID;
  if (contains(l, norm)) return ErrCode::NONE;
  if (l.count >= RFID_MAX_CARDS) return ErrCode::CARDS_FULL;
  strncpy(l.uids[l.count], norm, UID_STR_LEN - 1);
  l.uids[l.count][UID_STR_LEN - 1] = '\0';
  l.count++;
  if (added) *added = true;
  return ErrCode::NONE;
}

ErrCode remove(CardList& l, const char* uid) {
  char norm[UID_STR_LEN];
  if (!normalizeUid(uid, norm, sizeof(norm))) return ErrCode::BAD_UID;
  int i = find(l, norm);
  if (i < 0) return ErrCode::NOT_FOUND;
  for (int j = i; j < l.count - 1; j++) memcpy(l.uids[j], l.uids[j + 1], UID_STR_LEN);
  l.count--;
  memset(l.uids[l.count], 0, UID_STR_LEN);
  return ErrCode::NONE;
}

void loadDefaults(CardList& l) {
  clear(l);
  static const char* const defaults[] = RFID_DEFAULT_UIDS;
  for (const char* u : defaults) add(l, u);
}

void sanitize(CardList& l) {
  CardList clean;
  clear(clean);
  const int n = l.count > RFID_MAX_CARDS ? RFID_MAX_CARDS : l.count;
  for (int i = 0; i < n; i++) {
    l.uids[i][UID_STR_LEN - 1] = '\0';
    add(clean, l.uids[i]);
  }
  l = clean;
}

}  // namespace cards
