#pragma once
#include <Arduino.h>
#define DHT11 11
#define DHT22 22
class DHT {
 public:
  DHT(uint8_t pin, uint8_t type) : pin_(pin), type_(type) {}
  void begin() {}
  float readTemperature(bool S = false, bool force = false);
  float readHumidity(bool force = false);
 private:
  uint8_t pin_, type_;
};
