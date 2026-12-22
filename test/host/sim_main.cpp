// Điểm vào của bản giả lập toàn hệ thống: chạy setup()/loop() của firmware thật trên Linux
#include <Arduino.h>

void setup();
void loop();
namespace simhw {
void init();
void waitForever();
}

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  simhw::init();
  setup();
  loop();   // loop() gọi vTaskDelete(nullptr) như trên ESP32
  simhw::waitForever();
  return 0;
}
