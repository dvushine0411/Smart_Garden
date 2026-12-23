#pragma once
#include <Arduino.h>
class MFRC522 {
 public:
  enum PCD_Register : uint8_t { TxControlReg = 0x14 << 1, VersionReg = 0x37 << 1 };
  enum PCD_RxGain : uint8_t { RxGain_max = 0x07 << 4 };
  struct Uid { uint8_t size; uint8_t uidByte[10]; uint8_t sak; };
  Uid uid;
  MFRC522(uint8_t ss, uint8_t rst) { (void)ss; (void)rst; uid.size = 0; }
  void PCD_Init();
  uint8_t PCD_ReadRegister(PCD_Register reg);
  void PCD_SetAntennaGain(uint8_t) {}
  bool PICC_IsNewCardPresent();
  bool PICC_ReadCardSerial();
  uint8_t PICC_HaltA() { return 0; }
  void PCD_StopCrypto1() {}
};
