#include "rfid_manager.h"
#include "card_list.h"
#include "app_state.h"
#include <SPI.h>
#include <MFRC522.h>
#include <string.h>

namespace rfid {

namespace {

MFRC522 mfrc(PIN_RFID_SS, PIN_RFID_RST);
bool present = false;
uint8_t ver = 0;
uint32_t lastHealthMs = 0;
uint32_t lastInitTryMs = 0;
char lastUid[UID_STR_LEN] = "";
uint32_t lastSeenMs = 0;

bool versionOk(uint8_t v) { return v != 0x00 && v != 0xFF; }   // 0x91/0x92 chính hãng, 0x88/0xB2/0x12 bản clone

void initReader(uint32_t now) {
  lastInitTryMs = now;
  mfrc.PCD_Init();
  ver = mfrc.PCD_ReadRegister(MFRC522::VersionReg);
  const bool ok = versionOk(ver);
  if (ok) mfrc.PCD_SetAntennaGain(MFRC522::RxGain_max);   // tăng tầm đọc
  if (ok != present) {
    if (ok) logf("RFID", "RC522 san sang (VersionReg=0x%02X)", ver);
    else logf("RFID", "Khong tim thay RC522 (VersionReg=0x%02X) - kiem tra day SPI/nguon 3.3V", ver);
  }
  present = ok;
}

}  // namespace

void begin() {
  SPI.begin(PIN_RFID_SCK, PIN_RFID_MISO, PIN_RFID_MOSI, PIN_RFID_SS);
  initReader(millis());
  if (!present) logf("RFID", "Se tu thu lai moi 5 s");
  lastHealthMs = millis();
}

bool ready() { return present; }
uint8_t version() { return ver; }

bool poll(uint32_t now, char* uidOut, size_t len) {
  if (!present) {
    if ((now - lastInitTryMs) >= 5000) initReader(now);
    return false;
  }
  // RC522 thỉnh thoảng "đơ" hoặc bị tắt ăng-ten do sụt áp bơm/servo -> kiểm tra VersionReg & TxControlReg
  if ((now - lastHealthMs) >= RFID_HEALTH_CHECK_MS) {
    lastHealthMs = now;
    const uint8_t v = mfrc.PCD_ReadRegister(MFRC522::VersionReg);
    const uint8_t txCtrl = mfrc.PCD_ReadRegister(MFRC522::TxControlReg);
    if (!versionOk(v) || (txCtrl & 0x03) != 0x03) {
      logf("RFID", "RC522 khong phan hoi/tat ang-ten (ver=0x%02X, tx=0x%02X) -> khoi tao lai", v, txCtrl);
      present = false;
      initReader(now);
      return false;
    }
  }

  if (!mfrc.PICC_IsNewCardPresent() || !mfrc.PICC_ReadCardSerial()) return false;
  char uid[UID_STR_LEN];
  const uint8_t n = mfrc.uid.size > 10 ? 10 : mfrc.uid.size;
  cards::uidBytesToString(mfrc.uid.uidByte, n, uid, sizeof(uid));
  mfrc.PICC_HaltA();
  mfrc.PCD_StopCrypto1();

  // Lọc quẹt lặp: thẻ để yên vẫn được đọc lại liên tục -> chỉ tính khi đã rời đi >= 2 s
  const bool repeat = (strcmp(uid, lastUid) == 0) && (now - lastSeenMs) < RFID_REPEAT_GUARD_MS;
  lastSeenMs = now;
  if (repeat) return false;
  strncpy(lastUid, uid, sizeof(lastUid) - 1);
  lastUid[sizeof(lastUid) - 1] = '\0';
  strncpy(uidOut, uid, len - 1);
  uidOut[len - 1] = '\0';
  return true;
}

}  // namespace rfid
