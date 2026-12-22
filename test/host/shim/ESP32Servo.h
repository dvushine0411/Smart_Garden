#pragma once
#include <Arduino.h>
class ESP32PWM {
 public:
  static void allocateTimer(int) {}
};
class Servo {
 public:
  int setPeriodHertz(int hz) { return hz; }
  int attach(int pin, int minUs, int maxUs);
  void write(int angle);
  void detach();
  bool attached() const { return attached_; }
 private:
  bool attached_ = false;
};
