#pragma once
#include <Arduino.h>
#include "Client.h"
#include "IPAddress.h"
typedef enum { WL_IDLE_STATUS = 0, WL_CONNECTED = 3, WL_DISCONNECTED = 6 } wl_status_t;
typedef enum { WIFI_OFF = 0, WIFI_STA = 1 } wifi_mode_t;
class WiFiClass {
 public:
  bool mode(wifi_mode_t m) { (void)m; return true; }
  uint8_t* macAddress(uint8_t* mac);
  bool setHostname(const char*) { return true; }
  bool setAutoReconnect(bool) { return true; }
  bool setSleep(bool) { return true; }
  wl_status_t begin(const char* ssid, const char* pass);
  bool disconnect() { return true; }
  wl_status_t status();
  IPAddress localIP();
  int8_t RSSI();
};
extern WiFiClass WiFi;

// TCP client thật (POSIX socket). Tên miền TB_SERVER được chuyển hướng tới SIM_MQTT_HOST:SIM_MQTT_PORT.
class WiFiClient : public Client {
 public:
  WiFiClient() {}
  ~WiFiClient() { stop(); }
  int connect(IPAddress ip, uint16_t port) override;
  int connect(const char* host, uint16_t port) override;
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* buf, size_t size) override;
  int available() override;
  int read() override;
  int read(uint8_t* buf, size_t size) override;
  int peek() override;
  void flush() override {}
  void stop() override;
  uint8_t connected() override;
  operator bool() override { return connected(); }
 private:
  bool alive();
  int fd_ = -1;
  uint32_t epoch_ = 0;
};
