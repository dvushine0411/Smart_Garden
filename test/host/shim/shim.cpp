// =============================================================================
//  shim.cpp — Hiện thực Arduino/FreeRTOS/phần cứng ảo cho bản giả lập trên máy tính
//
//  Điều khiển phần cứng ảo qua stdin (các dòng khác được chuyển vào Serial RX):
//    @hw soil_raw <0..4095>      @hw soil_noise <biên độ>     @hw gas_raw <0..4095>
//    @hw flame 0|1               @hw mq2_dout 0|1             @hw dht <t> <h> | @hw dht fail
//    @hw card <UID>  (chạm 1 lần) @hw cardhold <UID> | @hw cardremove (thẻ để yên)
//    @hw rc522 0|1               @hw wifi 0|1                 @hw dump      @hw quit
//  Đầu ra phần cứng in ra stdout:  "@hw pin <n>=<v> t=<ms>", "@hw servo <deg> t=<ms>",
//    "@hwstate {...}" (khi dump), "@hw WDT_TIMEOUT <task>", "@hw RESTART".
// =============================================================================
#include <Arduino.h>
#include <WiFi.h>
#include <DHT.h>
#include <MFRC522.h>
#include <SPI.h>
#include <ESP32Servo.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include "config.h"
#include "card_list.h"

#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>
#include <netdb.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>

HardwareSerial Serial;
EspClass ESP;
WiFiClass WiFi;
SPIClass SPI;

// -----------------------------------------------------------------------------
// Thời gian ảo
// -----------------------------------------------------------------------------
namespace {

using Clock = std::chrono::steady_clock;
const Clock::time_point kStart = Clock::now();

double timeScale() {
  static double s = [] {
    const char* e = getenv("SIM_TIME_SCALE");
    double v = e ? atof(e) : 1.0;
    return v > 0 ? v : 1.0;
  }();
  return s;
}

void realSleepSimMs(double simMs) {
  if (simMs <= 0) { std::this_thread::yield(); return; }
  std::this_thread::sleep_for(std::chrono::microseconds((int64_t)(simMs * 1000.0 / timeScale())));
}

Clock::time_point deadlineFor(TickType_t ticks) {
  return Clock::now() + std::chrono::microseconds((int64_t)((double)ticks * 1000.0 / timeScale()));
}

std::mutex g_outMutex;
void rawOut(const char* s, size_t n) {
  std::lock_guard<std::mutex> l(g_outMutex);
  size_t off = 0;
  while (off < n) {
    ssize_t w = ::write(1, s + off, n - off);
    if (w <= 0) break;
    off += (size_t)w;
  }
}

void hwPrintf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void hwPrintf(const char* fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
  va_end(ap);
  if (n < 0) return;
  if ((size_t)n > sizeof(buf) - 2) n = sizeof(buf) - 2;
  buf[n++] = '\n';
  rawOut(buf, (size_t)n);
}

}  // namespace

uint32_t millis() {
  const double ms = std::chrono::duration<double, std::milli>(Clock::now() - kStart).count() * timeScale();
  return (uint32_t)(uint64_t)ms;
}
uint32_t micros() {
  const double us = std::chrono::duration<double, std::micro>(Clock::now() - kStart).count() * timeScale();
  return (uint32_t)(uint64_t)us;
}
void delay(uint32_t ms) { realSleepSimMs(ms); }
void delayMicroseconds(uint32_t) {}
void yield() { std::this_thread::sleep_for(std::chrono::microseconds(200)); }

// -----------------------------------------------------------------------------
// Phần cứng ảo
// -----------------------------------------------------------------------------
namespace {

struct HwModel {
  std::mutex m;
  int pinMode[40] = {0};
  int outLevel[40];
  int inLevel[40];
  int analog[40] = {0};
  int soilNoise = 0;
  float dhtT = 28.0f, dhtH = 60.0f;
  bool dhtFail = false;
  bool rc522 = true;
  bool cardPending = false;
  bool cardHold = false;
  bool cardHoldToggle = false;
  uint8_t cardBytes[10];
  uint8_t cardLen = 0;
  bool wifi = true;
  int servoAngle = -1;
  bool servoAttached = false;
  uint32_t rng = 12345;
  HwModel() {
    for (int i = 0; i < 40; i++) { outLevel[i] = -1; inLevel[i] = HIGH; }
    analog[PIN_SOIL_ADC] = 2300;   // ~50% với hiệu chuẩn mặc định
    analog[PIN_MQ2_ADC] = 400;
  }
  int rand(int amp) {
    rng = rng * 1103515245u + 12345u;
    return amp ? (int)((rng >> 8) % (uint32_t)(2 * amp + 1)) - amp : 0;
  }
};
HwModel hw;
std::atomic<uint32_t> g_wifiEpoch{1};

// Serial RX
std::mutex g_rxMutex;
std::deque<uint8_t> g_rx;

// Watchdog
struct WdtEntry { std::string name; uint32_t last; };
std::mutex g_wdtMutex;
std::map<SimTask*, WdtEntry> g_wdt;
uint32_t g_wdtTimeoutMs = 5000;

bool parseUidBytes(const char* s, uint8_t* out, uint8_t& len) {
  char norm[UID_STR_LEN];
  if (!cards::normalizeUid(s, norm, sizeof(norm))) return false;
  const size_t n = (strlen(norm) + 1) / 3;   // "AA BB CC DD" -> 4 byte
  len = 0;
  for (size_t i = 0; i < n && len < 10; i++) out[len++] = (uint8_t)strtoul(std::string(norm + i * 3, 2).c_str(), nullptr, 16);
  return true;
}

void hwDump() {
  std::lock_guard<std::mutex> l(hw.m);
  const int relay = hw.outLevel[PIN_PUMP_RELAY];
  const bool pumpOn = relay == (RELAY_ACTIVE_LOW ? LOW : HIGH);
  const int buz = hw.outLevel[PIN_BUZZER];
  hwPrintf("@hwstate {\"t\":%u,\"relay_pin\":%d,\"pump_on\":%s,\"servo\":%d,\"servo_attached\":%s,"
           "\"buzzer_pin\":%d,\"buzzer_on\":%s,\"wifi\":%s}",
           millis(), relay, pumpOn ? "true" : "false", hw.servoAngle, hw.servoAttached ? "true" : "false", buz,
           (buz == (BUZZER_ACTIVE_LOW ? LOW : HIGH)) ? "true" : "false", hw.wifi ? "true" : "false");
}

void hwCommand(const std::string& line) {
  char cmd[32] = {0};
  char a1[64] = {0};
  char a2[64] = {0};
  const int n = sscanf(line.c_str(), "@hw %31s %63s %63s", cmd, a1, a2);
  if (n < 1) return;
  std::string c(cmd);
  if (c == "dump") { hwDump(); return; }
  if (c == "quit") { fflush(stdout); _exit(0); }
  std::lock_guard<std::mutex> l(hw.m);
  if (c == "soil_raw") hw.analog[PIN_SOIL_ADC] = atoi(a1);
  else if (c == "soil_noise") hw.soilNoise = atoi(a1);
  else if (c == "gas_raw") hw.analog[PIN_MQ2_ADC] = atoi(a1);
  else if (c == "flame") hw.inLevel[PIN_FLAME_DOUT] = atoi(a1) ? (FLAME_ACTIVE_LOW ? LOW : HIGH) : (FLAME_ACTIVE_LOW ? HIGH : LOW);
  else if (c == "mq2_dout") hw.inLevel[PIN_MQ2_DOUT] = atoi(a1) ? LOW : HIGH;
  else if (c == "dht") {
    if (!strcmp(a1, "fail")) hw.dhtFail = true;
    else { hw.dhtFail = false; hw.dhtT = (float)atof(a1); if (n >= 3) hw.dhtH = (float)atof(a2); }
  } else if (c == "rc522") hw.rc522 = atoi(a1) != 0;
  else if (c == "card" || c == "cardhold") {
    const char* uid = line.c_str() + line.find(c) + c.size();
    if (parseUidBytes(uid, hw.cardBytes, hw.cardLen)) {
      hw.cardPending = true;
      hw.cardHold = (c == "cardhold");
    } else {
      hwPrintf("@hw ERR bad uid");
    }
  } else if (c == "cardremove") { hw.cardHold = false; hw.cardPending = false; }
  else if (c == "wifi") {
    const bool on = atoi(a1) != 0;
    if (hw.wifi && !on) g_wifiEpoch++;   // cắt mọi socket đang mở
    hw.wifi = on;
  } else {
    hwPrintf("@hw ERR unknown '%s'", cmd);
    return;
  }
  hwPrintf("@hw ok %s", cmd);
}

void stdinReader() {
  std::string line;
  char ch;
  while (true) {
    ssize_t r = ::read(0, &ch, 1);
    if (r <= 0) {   // stdin đóng -> kết thúc mô phỏng
      fflush(stdout);
      _exit(0);
    }
    if (ch == '\n') {
      if (line.rfind("@hw", 0) == 0) {
        hwCommand(line);
      } else {
        std::lock_guard<std::mutex> l(g_rxMutex);
        for (char c : line) g_rx.push_back((uint8_t)c);
        g_rx.push_back('\n');
      }
      line.clear();
    } else if (ch != '\r') {
      line.push_back(ch);
    }
  }
}

void wdtMonitor() {
  while (true) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::lock_guard<std::mutex> l(g_wdtMutex);
    const uint32_t now = millis();  // đọc SAU khi khóa: nếu không, last có thể > now -> tràn số, báo treo giả
    for (auto& kv : g_wdt) {
      if (now - kv.second.last > g_wdtTimeoutMs) {
        hwPrintf("@hw WDT_TIMEOUT %s (%u ms khong reset)", kv.second.name.c_str(), now - kv.second.last);
        fflush(stdout);
        _exit(42);
      }
    }
  }
}

}  // namespace

namespace simhw {
void init() {
  std::thread(stdinReader).detach();
  std::thread(wdtMonitor).detach();
}
void waitForever() {
  while (true) std::this_thread::sleep_for(std::chrono::hours(1));
}
}  // namespace simhw

void pinMode(uint8_t pin, uint8_t mode) {
  std::lock_guard<std::mutex> l(hw.m);
  hw.pinMode[pin] = mode;
}

void digitalWrite(uint8_t pin, uint8_t val) {
  bool changed;
  {
    std::lock_guard<std::mutex> l(hw.m);
    changed = hw.outLevel[pin] != val;
    hw.outLevel[pin] = val;
  }
  if (changed) hwPrintf("@hw pin %u=%u t=%u", pin, val, millis());
}

int digitalRead(uint8_t pin) {
  std::lock_guard<std::mutex> l(hw.m);
  return hw.inLevel[pin];
}

uint16_t analogRead(uint8_t pin) {
  std::lock_guard<std::mutex> l(hw.m);
  int v = hw.analog[pin];
  if (pin == PIN_SOIL_ADC) v += hw.rand(hw.soilNoise);
  return (uint16_t)constrain(v, 0, 4095);
}
void analogReadResolution(uint8_t) {}
void analogSetPinAttenuation(uint8_t, adc_attenuation_t) {}

// -----------------------------------------------------------------------------
// Serial / ESP
// -----------------------------------------------------------------------------
int HardwareSerial::available() {
  std::lock_guard<std::mutex> l(g_rxMutex);
  return (int)g_rx.size();
}
int HardwareSerial::read() {
  std::lock_guard<std::mutex> l(g_rxMutex);
  if (g_rx.empty()) return -1;
  int c = g_rx.front();
  g_rx.pop_front();
  return c;
}
size_t HardwareSerial::write(const uint8_t* buf, size_t n) {
  rawOut((const char*)buf, n);
  return n;
}
void EspClass::restart() {
  hwPrintf("@hw RESTART");
  fflush(stdout);
  _exit(3);
}

// -----------------------------------------------------------------------------
// FreeRTOS
// -----------------------------------------------------------------------------
struct SimTask {
  std::string name;
  std::mutex m;
  std::condition_variable cv;
  uint32_t notify = 0;
  UBaseType_t prio = 1;
};
struct SimMutex {
  std::timed_mutex m;
};
struct SimQueue {
  std::mutex m;
  std::condition_variable cvNotEmpty, cvNotFull;
  std::deque<std::vector<uint8_t>> items;
  size_t len, itemSize;
};

namespace {
thread_local SimTask* tl_task = nullptr;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char* name, uint32_t, void* arg, UBaseType_t prio,
                                   TaskHandle_t* handle, BaseType_t) {
  SimTask* t = new SimTask();
  t->name = name;
  t->prio = prio;
  if (handle) *handle = t;   // gán TRƯỚC khi thread chạy
  std::thread([fn, arg, t] {
    tl_task = t;
    fn(arg);
  }).detach();
  return pdPASS;
}

void vTaskDelay(TickType_t ticks) { realSleepSimMs(ticks); }

void vTaskDelayUntil(TickType_t* prev, TickType_t inc) {
  *prev += inc;
  const int32_t wait = (int32_t)(*prev - millis());
  if (wait > 0) realSleepSimMs(wait);
  else *prev = millis();
}

TickType_t xTaskGetTickCount() { return millis(); }

void vTaskDelete(TaskHandle_t t) {
  if (t == nullptr && tl_task == nullptr) return;   // loop() của Arduino (thread chính)
  if (t == nullptr) {
    while (true) std::this_thread::sleep_for(std::chrono::hours(1));
  }
}

uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks) {
  SimTask* t = tl_task;
  if (!t) { realSleepSimMs(ticks); return 0; }
  std::unique_lock<std::mutex> l(t->m);
  if (ticks == portMAX_DELAY) t->cv.wait(l, [t] { return t->notify > 0; });
  else t->cv.wait_until(l, deadlineFor(ticks), [t] { return t->notify > 0; });
  const uint32_t v = t->notify;
  if (clear) t->notify = 0;
  else if (t->notify) t->notify--;
  return v;
}

BaseType_t xTaskNotifyGive(TaskHandle_t t) {
  if (!t) return pdFALSE;
  {
    std::lock_guard<std::mutex> l(t->m);
    t->notify++;
  }
  t->cv.notify_all();
  return pdPASS;
}

UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return 1000; }
UBaseType_t uxTaskPriorityGet(TaskHandle_t t) {
  SimTask* s = t ? t : tl_task;
  return s ? s->prio : 1;
}
void vTaskPrioritySet(TaskHandle_t t, UBaseType_t p) {
  SimTask* s = t ? t : tl_task;
  if (s) s->prio = p;
}

SemaphoreHandle_t xSemaphoreCreateMutex() { return new SimMutex(); }

BaseType_t xSemaphoreTake(SemaphoreHandle_t m, TickType_t ticks) {
  if (ticks == portMAX_DELAY) { m->m.lock(); return pdTRUE; }
  return m->m.try_lock_until(deadlineFor(ticks)) ? pdTRUE : pdFALSE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t m) {
  m->m.unlock();
  return pdTRUE;
}

QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t itemSize) {
  SimQueue* q = new SimQueue();
  q->len = len;
  q->itemSize = itemSize;
  return q;
}

BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t ticks) {
  std::unique_lock<std::mutex> l(q->m);
  auto notFull = [q] { return q->items.size() < q->len; };
  if (ticks == portMAX_DELAY) q->cvNotFull.wait(l, notFull);
  else if (!q->cvNotFull.wait_until(l, deadlineFor(ticks), notFull)) return pdFALSE;
  const uint8_t* p = (const uint8_t*)item;
  q->items.emplace_back(p, p + q->itemSize);
  l.unlock();
  q->cvNotEmpty.notify_one();
  return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t q, void* out, TickType_t ticks) {
  std::unique_lock<std::mutex> l(q->m);
  auto notEmpty = [q] { return !q->items.empty(); };
  if (ticks == portMAX_DELAY) q->cvNotEmpty.wait(l, notEmpty);
  else if (!q->cvNotEmpty.wait_until(l, deadlineFor(ticks), notEmpty)) return pdFALSE;
  memcpy(out, q->items.front().data(), q->itemSize);
  q->items.pop_front();
  l.unlock();
  q->cvNotFull.notify_one();
  return pdTRUE;
}

// -----------------------------------------------------------------------------
// Task Watchdog
// -----------------------------------------------------------------------------
esp_err_t esp_task_wdt_init(uint32_t timeout_s, bool) {
  std::lock_guard<std::mutex> l(g_wdtMutex);
  g_wdtTimeoutMs = timeout_s * 1000;
  return 0;
}
esp_err_t esp_task_wdt_add(TaskHandle_t t) {
  SimTask* s = t ? t : tl_task;
  if (!s) return -1;
  std::lock_guard<std::mutex> l(g_wdtMutex);
  g_wdt[s] = WdtEntry{s->name, millis()};
  return 0;
}
esp_err_t esp_task_wdt_reset() {
  if (!tl_task) return -1;
  std::lock_guard<std::mutex> l(g_wdtMutex);
  auto it = g_wdt.find(tl_task);
  if (it != g_wdt.end()) it->second.last = millis();
  return 0;
}

// -----------------------------------------------------------------------------
// DHT / RC522 / Servo
// -----------------------------------------------------------------------------
float DHT::readTemperature(bool, bool) {
  std::lock_guard<std::mutex> l(hw.m);
  return hw.dhtFail ? NAN : hw.dhtT;
}
float DHT::readHumidity(bool) {
  std::lock_guard<std::mutex> l(hw.m);
  return hw.dhtFail ? NAN : hw.dhtH;
}

void MFRC522::PCD_Init() {}
uint8_t MFRC522::PCD_ReadRegister(PCD_Register reg) {
  std::lock_guard<std::mutex> l(hw.m);
  if (reg == TxControlReg) return hw.rc522 ? 0x83 : 0x00;   // 0x03 = ăng-ten đang bật
  return hw.rc522 ? 0x92 : 0x00;
}
bool MFRC522::PICC_IsNewCardPresent() {
  std::lock_guard<std::mutex> l(hw.m);
  if (!hw.rc522 || !hw.cardPending) return false;
  if (hw.cardHold) {   // thẻ để yên: như RC522 thật, đọc được xen kẽ mỗi 2 lần gọi
    hw.cardHoldToggle = !hw.cardHoldToggle;
    return hw.cardHoldToggle;
  }
  return true;
}
bool MFRC522::PICC_ReadCardSerial() {
  std::lock_guard<std::mutex> l(hw.m);
  if (!hw.cardPending) return false;
  uid.size = hw.cardLen;
  memcpy(uid.uidByte, hw.cardBytes, hw.cardLen);
  if (!hw.cardHold) hw.cardPending = false;
  return true;
}

int Servo::attach(int, int, int) {
  attached_ = true;
  std::lock_guard<std::mutex> l(hw.m);
  hw.servoAttached = true;
  return 1;
}
void Servo::write(int angle) {
  bool changed;
  {
    std::lock_guard<std::mutex> l(hw.m);
    changed = hw.servoAngle != angle;
    hw.servoAngle = angle;
  }
  if (changed) hwPrintf("@hw servo %d t=%u", angle, millis());
}
void Servo::detach() {
  attached_ = false;
  std::lock_guard<std::mutex> l(hw.m);
  hw.servoAttached = false;
}

// -----------------------------------------------------------------------------
// Preferences (NVS giả lập, lưu file)
// -----------------------------------------------------------------------------
namespace {
std::mutex g_nvsMutex;
std::map<std::string, std::vector<uint8_t>> g_nvs;
bool g_nvsLoaded = false;

const char* nvsFile() {
  const char* f = getenv("SIM_NVS_FILE");
  return f ? f : "sim_nvs.bin";
}

void nvsLoad() {
  if (g_nvsLoaded) return;
  g_nvsLoaded = true;
  FILE* f = fopen(nvsFile(), "rb");
  if (!f) return;
  while (true) {
    uint16_t kl;
    uint32_t vl;
    if (fread(&kl, 2, 1, f) != 1) break;
    std::string k(kl, '\0');
    if (fread(&k[0], 1, kl, f) != kl) break;
    if (fread(&vl, 4, 1, f) != 1) break;
    std::vector<uint8_t> v(vl);
    if (vl && fread(v.data(), 1, vl, f) != vl) break;
    g_nvs[k] = v;
  }
  fclose(f);
}

void nvsSave() {
  const std::string tmp = std::string(nvsFile()) + ".tmp";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return;
  for (auto& kv : g_nvs) {
    const uint16_t kl = (uint16_t)kv.first.size();
    const uint32_t vl = (uint32_t)kv.second.size();
    fwrite(&kl, 2, 1, f);
    fwrite(kv.first.data(), 1, kl, f);
    fwrite(&vl, 4, 1, f);
    if (vl) fwrite(kv.second.data(), 1, vl, f);
  }
  fclose(f);
  rename(tmp.c_str(), nvsFile());
}
}  // namespace

bool Preferences::begin(const char* ns, bool) {
  ns_ = ns;
  std::lock_guard<std::mutex> l(g_nvsMutex);
  nvsLoad();
  return true;
}
size_t Preferences::putBytes(const char* key, const void* value, size_t len) {
  std::lock_guard<std::mutex> l(g_nvsMutex);
  const uint8_t* p = (const uint8_t*)value;
  g_nvs[ns_ + "/" + key] = std::vector<uint8_t>(p, p + len);
  nvsSave();
  return len;
}
size_t Preferences::getBytesLength(const char* key) {
  std::lock_guard<std::mutex> l(g_nvsMutex);
  auto it = g_nvs.find(ns_ + "/" + key);
  return it == g_nvs.end() ? 0 : it->second.size();
}
size_t Preferences::getBytes(const char* key, void* buf, size_t maxLen) {
  std::lock_guard<std::mutex> l(g_nvsMutex);
  auto it = g_nvs.find(ns_ + "/" + key);
  if (it == g_nvs.end() || it->second.size() > maxLen) return 0;
  memcpy(buf, it->second.data(), it->second.size());
  return it->second.size();
}
bool Preferences::clear() {
  std::lock_guard<std::mutex> l(g_nvsMutex);
  for (auto it = g_nvs.begin(); it != g_nvs.end();) {
    if (it->first.rfind(ns_ + "/", 0) == 0) it = g_nvs.erase(it);
    else ++it;
  }
  nvsSave();
  return true;
}

// -----------------------------------------------------------------------------
// Wi-Fi + TCP
// -----------------------------------------------------------------------------
uint8_t* WiFiClass::macAddress(uint8_t* mac) {
  const uint8_t m[6] = {0x24, 0x6F, 0x28, 0xAB, 0xCD, 0xEF};
  memcpy(mac, m, 6);
  return mac;
}
wl_status_t WiFiClass::begin(const char*, const char*) { return status(); }
wl_status_t WiFiClass::status() {
  std::lock_guard<std::mutex> l(hw.m);
  return hw.wifi ? WL_CONNECTED : WL_DISCONNECTED;
}
IPAddress WiFiClass::localIP() { return status() == WL_CONNECTED ? IPAddress(192, 168, 1, 50) : IPAddress(); }
int8_t WiFiClass::RSSI() { return status() == WL_CONNECTED ? -58 : 0; }

int WiFiClient::connect(IPAddress ip, uint16_t port) {
  char host[20];
  snprintf(host, sizeof(host), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
  return connect(host, port);
}

int WiFiClient::connect(const char* host, uint16_t port) {
  stop();
  if (WiFi.status() != WL_CONNECTED) return 0;
  if (const char* h = getenv("SIM_MQTT_HOST")) host = h;
  if (const char* p = getenv("SIM_MQTT_PORT")) port = (uint16_t)atoi(p);
  char portStr[8];
  snprintf(portStr, sizeof(portStr), "%u", port);
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  if (getaddrinfo(host, portStr, &hints, &res) != 0 || !res) return 0;
  int s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (s < 0) { freeaddrinfo(res); return 0; }
  timeval tv{3, 0};
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
  if (::connect(s, res->ai_addr, res->ai_addrlen) != 0) {
    ::close(s);
    freeaddrinfo(res);
    return 0;
  }
  freeaddrinfo(res);
  int one = 1;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  fd_ = s;
  epoch_ = g_wifiEpoch.load();
  return 1;
}

bool WiFiClient::alive() {
  if (fd_ < 0) return false;
  if (epoch_ != g_wifiEpoch.load() || WiFi.status() != WL_CONNECTED) { stop(); return false; }
  return true;
}

size_t WiFiClient::write(const uint8_t* buf, size_t size) {
  if (!alive()) return 0;
  size_t off = 0;
  while (off < size) {
    ssize_t w = ::send(fd_, buf + off, size - off, MSG_NOSIGNAL);
    if (w <= 0) { stop(); return off; }
    off += (size_t)w;
  }
  return off;
}

int WiFiClient::available() {
  if (!alive()) return 0;
  int n = 0;
  if (ioctl(fd_, FIONREAD, &n) != 0) return 0;
  return n;
}

int WiFiClient::read() {
  uint8_t c;
  return read(&c, 1) == 1 ? c : -1;
}

int WiFiClient::read(uint8_t* buf, size_t size) {
  if (!alive()) return -1;
  ssize_t r = ::recv(fd_, buf, size, MSG_DONTWAIT);
  if (r == 0) { stop(); return -1; }
  return r < 0 ? -1 : (int)r;
}

int WiFiClient::peek() {
  if (!alive()) return -1;
  uint8_t c;
  return ::recv(fd_, &c, 1, MSG_PEEK | MSG_DONTWAIT) == 1 ? c : -1;
}

void WiFiClient::stop() {
  if (fd_ >= 0) {
    ::shutdown(fd_, SHUT_RDWR);
    ::close(fd_);
  }
  fd_ = -1;
}

uint8_t WiFiClient::connected() {
  if (!alive()) return 0;
  uint8_t c;
  ssize_t r = ::recv(fd_, &c, 1, MSG_PEEK | MSG_DONTWAIT);
  if (r == 0) { stop(); return 0; }
  if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK) { stop(); return 0; }
  return 1;
}
