// =============================================================================
//  Host shim: Arduino API tối thiểu để chạy NGUYÊN firmware trên Linux.
//  Phần cứng được giả lập trong shim.cpp và điều khiển qua stdin bằng dòng "@hw ...".
// =============================================================================
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <algorithm>
#include "freertos/FreeRTOS.h"

typedef uint8_t byte;
typedef bool boolean;

#define HIGH 1
#define LOW 0
#define INPUT 0x01
#define OUTPUT 0x03
#define INPUT_PULLUP 0x05
#define INPUT_PULLDOWN 0x09

typedef enum { ADC_0db, ADC_2_5db, ADC_6db, ADC_11db } adc_attenuation_t;

uint32_t millis();
uint32_t micros();
void delay(uint32_t ms);
void delayMicroseconds(uint32_t us);
void yield();
void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t val);
int digitalRead(uint8_t pin);
uint16_t analogRead(uint8_t pin);
void analogReadResolution(uint8_t bits);
void analogSetPinAttenuation(uint8_t pin, adc_attenuation_t a);

#define constrain(amt, low, high) ((amt) < (low) ? (low) : ((amt) > (high) ? (high) : (amt)))
#define pgm_read_byte_near(p) (*(const uint8_t*)(p))
#define PROGMEM

class HardwareSerial {
 public:
  void begin(unsigned long) {}
  int available();
  int read();
  size_t write(const uint8_t* buf, size_t n);
  size_t write(uint8_t c) { return write(&c, 1); }
  void flush() {}
};
extern HardwareSerial Serial;

class EspClass {
 public:
  uint32_t getFreeHeap() { return 200000; }
  uint32_t getMinFreeHeap() { return 180000; }
  [[noreturn]] void restart();
};
extern EspClass ESP;
