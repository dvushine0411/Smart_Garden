#pragma once
#include <stdint.h>
#include <stddef.h>
class Print {
 public:
  virtual ~Print() {}
  virtual size_t write(uint8_t c) = 0;
  virtual size_t write(const uint8_t* b, size_t n) {
    size_t i = 0;
    for (; i < n; i++) if (!write(b[i])) break;
    return i;
  }
};
