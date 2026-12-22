#include "display_manager.h"
#include "config.h"

#if ENABLE_OLED
#include "app_state.h"
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <math.h>

namespace display {

namespace {
Adafruit_SSD1306 oled(128, 64, &Wire, -1);
bool ok = false;
uint32_t lastMs = 0;
}  // namespace

void begin() {
  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL);
  Wire.setClock(400000);
  ok = oled.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR);
  if (!ok) {
    logf("OLED", "Khong tim thay SSD1306 tai 0x%02X", OLED_I2C_ADDR);
    return;
  }
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.println("Smart Garden STEM");
  oled.println("FW " FW_VERSION);
  oled.display();
}

void update(uint32_t now) {
  if (!ok || (now - lastMs) < 1000) return;
  lastMs = now;
  SharedData d;
  snapshot(d);   // không giữ mutex khi vẽ (I2C ~25 ms)
  const SystemState& s = d.st;
  oled.clearDisplay();
  oled.setCursor(0, 0);
  oled.printf("%s %s%s\n", modeName(ControlEngine::mode(d)), s.wifiConnected ? "WiFi" : "----",
              s.mqttConnected ? "+TB" : "");
  if (isnan(s.temperature)) oled.printf("T: --.-C  H: --%%\n");
  else oled.printf("T:%4.1fC  H:%2.0f%%\n", s.temperature, s.humidity);
  if (s.faultSoil) oled.printf("Dat: LOI CAM BIEN\n");
  else oled.printf("Dat:%3ld%% (%ld-%ld)\n", (long)s.soilPct, (long)d.cfg.soilLow, (long)d.cfg.soilHigh);
  oled.printf("Bom:%s %s\n", s.pumpOn ? "BAT" : "tat", pumpReasonName(s.pumpReason));
  oled.printf("Cong:%s\n", gateStateName(s.gate));
  if (s.emergency) oled.printf("!! %s%s !!\n", s.flameDetected ? "LUA " : "", s.gasDetected ? "GAS" : "");
  else if (s.lastUid[0]) oled.printf("%s %s\n", s.lastUidValid ? "OK" : "X", s.lastUid);
  oled.display();
}

}  // namespace display

#else

namespace display {
void begin() {}
void update(uint32_t) {}
}  // namespace display

#endif
