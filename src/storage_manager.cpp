#include "storage_manager.h"
#include "config_rules.h"
#include "card_list.h"
#include "app_state.h"
#include <Preferences.h>
#include <string.h>

namespace storage {

namespace {

Preferences prefs;
bool opened = false;

constexpr const char* NS = "garden";
constexpr uint32_t MAGIC = 0x53474431;   // "SGD1"
// Tăng version khi đổi cấu trúc struct -> dữ liệu cũ tự bị bỏ qua
constexpr uint16_t VER_CONFIG = 2;
constexpr uint16_t VER_CARDS = 1;
constexpr uint16_t VER_SHADOW = 2;

struct Header {
  uint32_t magic;
  uint16_t version;
  uint16_t size;
  uint32_t crc;
};

bool saveBlob(const char* key, uint16_t ver, const void* data, size_t size) {
  if (!opened) return false;
  uint8_t buf[sizeof(Header) + 512];
  if (size > 512) return false;
  Header h{MAGIC, ver, (uint16_t)size, crc32((const uint8_t*)data, size)};
  memcpy(buf, &h, sizeof(h));
  memcpy(buf + sizeof(h), data, size);
  return prefs.putBytes(key, buf, sizeof(h) + size) == sizeof(h) + size;
}

bool loadBlob(const char* key, uint16_t ver, void* data, size_t size) {
  if (!opened || size > 512) return false;
  uint8_t buf[sizeof(Header) + 512];
  const size_t len = prefs.getBytesLength(key);
  if (len != sizeof(Header) + size) return false;
  if (prefs.getBytes(key, buf, len) != len) return false;
  Header h;
  memcpy(&h, buf, sizeof(h));
  if (h.magic != MAGIC || h.version != ver || h.size != size) return false;
  if (crc32(buf + sizeof(h), size) != h.crc) return false;
  memcpy(data, buf + sizeof(h), size);
  return true;
}

}  // namespace

uint32_t crc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}

bool begin() {
  opened = prefs.begin(NS, false);
  if (!opened) logf("NVS", "Khong mo duoc NVS namespace '%s' -> dung cau hinh mac dinh", NS);
  return opened;
}

void loadAll(SystemConfig& cfg, CardList& cards, ConfigShadow& shadow) {
  if (loadBlob("cfg", VER_CONFIG, &cfg, sizeof(cfg))) {
    cfgrules::sanitize(cfg);
    logf("NVS", "Da nap cau hinh tu NVS");
  } else {
    cfgrules::setDefaults(cfg);
    logf("NVS", "Chua co cau hinh (hoac hong) -> dung mac dinh");
  }

  if (loadBlob("cards", VER_CARDS, &cards, sizeof(cards))) {
    cards::sanitize(cards);
    logf("NVS", "Da nap %d the RFID", cards.count);
  } else {
    cards::loadDefaults(cards);
    logf("NVS", "Whitelist trong -> nap %d the mac dinh", cards.count);
    saveCards(cards);
  }

  if (!loadBlob("shadow", VER_SHADOW, &shadow, sizeof(shadow))) memset(&shadow, 0, sizeof(shadow));
}

bool saveConfig(const SystemConfig& cfg) { return saveBlob("cfg", VER_CONFIG, &cfg, sizeof(cfg)); }
bool saveCards(const CardList& cards) { return saveBlob("cards", VER_CARDS, &cards, sizeof(cards)); }
bool saveShadow(const ConfigShadow& shadow) { return saveBlob("shadow", VER_SHADOW, &shadow, sizeof(shadow)); }

}  // namespace storage
