#include "sensor_manager.h"
#include "app_state.h"
#include <DHT.h>
#include <math.h>
#include <algorithm>

namespace sensors {

namespace {

DHT dht(PIN_DHT, DHT_TYPE);
SemaphoreHandle_t adcMutex = nullptr;      // GPIO34 (Task_Env) & GPIO35 (Task_Safety) cùng dùng ADC1
portMUX_TYPE simMux = portMUX_INITIALIZER_UNLOCKED;
SimState sim = {-1, NAN, NAN, -1, -1, false};

// Debounce
uint8_t flameCnt = 0;
bool flameState = false;
uint8_t gasCnt = 0;
bool gasState = false;
uint32_t bootMs = 0;

// Env
uint32_t lastDhtMs = 0, lastSoilMs = 0;
bool firstDht = true, firstSoil = true;
uint8_t dhtFails = 0, soilFails = 0;
bool dhtFault = false, soilFault = false;
float lastT = NAN, lastH = NAN;

int adcRead(uint8_t pin) {
  xSemaphoreTake(adcMutex, portMAX_DELAY);
  int v = analogRead(pin);
  xSemaphoreGive(adcMutex);
  return v;
}

// Bộ debounce đối xứng: cần N mẫu liên tiếp KHÁC trạng thái hiện tại mới đổi trạng thái
bool debounce(bool sample, bool& state, uint8_t& cnt) {
  if (sample != state) {
    if (++cnt >= DEBOUNCE_SAMPLES) { state = sample; cnt = 0; }
  } else {
    cnt = 0;
  }
  return state;
}

// Median 15 mẫu + độ phân tán P80-P20 (phát hiện chân ADC thả nổi / dây lỏng)
bool sampleSoil(int32_t& median) {
  int s[SOIL_SAMPLES];
  xSemaphoreTake(adcMutex, portMAX_DELAY);
  for (int i = 0; i < SOIL_SAMPLES; i++) {
    s[i] = analogRead(PIN_SOIL_ADC);
    delayMicroseconds(200);
  }
  xSemaphoreGive(adcMutex);
  std::sort(s, s + SOIL_SAMPLES);
  median = s[SOIL_SAMPLES / 2];
  const int spread = s[(SOIL_SAMPLES * 4) / 5] - s[SOIL_SAMPLES / 5];
  return median >= SOIL_RAW_MIN_VALID && median <= SOIL_RAW_MAX_VALID && spread <= SOIL_MAX_SPREAD;
}

SimState simCopy() {
  portENTER_CRITICAL(&simMux);
  SimState s = sim;
  portEXIT_CRITICAL(&simMux);
  return s;
}

}  // namespace

void begin() {
  bootMs = millis();
  adcMutex = xSemaphoreCreateMutex();
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_SOIL_ADC, ADC_11db);   // dải 0..~3.1 V
  analogSetPinAttenuation(PIN_MQ2_ADC, ADC_11db);
  // Kéo về mức "an toàn" khi chân hở (chưa lắp/tuột dây) -> không báo cháy/gas giả
  pinMode(PIN_FLAME_DOUT, FLAME_ACTIVE_LOW ? INPUT_PULLUP : INPUT_PULLDOWN);
#if ENABLE_GAS_SENSOR && !MQ2_USE_ANALOG
  // GPIO 34..39 là chân input-only trên ESP32 (không có pull-up/pull-down nội)
  pinMode(PIN_MQ2_DOUT, (PIN_MQ2_DOUT >= 34) ? INPUT : (MQ2_DOUT_ACTIVE_LOW ? INPUT_PULLUP : INPUT_PULLDOWN));
#endif
  dht.begin();
}

void pollSafety(uint32_t now, int32_t gasThreshold, SafetyReading& out) {
  const SimState sm = simCopy();

  // ---- Lửa (active-LOW mặc định) ----
  bool flameSample = false;
  if (sm.flame >= 0) flameSample = sm.flame != 0;
#if ENABLE_FLAME_SENSOR
  else flameSample = (digitalRead(PIN_FLAME_DOUT) == (FLAME_ACTIVE_LOW ? LOW : HIGH));
#endif
  out.flame = debounce(flameSample, flameState, flameCnt);

  // ---- Gas ----
  out.gasRaw = -1;
  bool gasSample = false;
  const bool warm = (now - bootMs) < GAS_WARMUP_MS;
  out.warmup = false;
  if (sm.gasRaw >= 0) {
    out.gasRaw = sm.gasRaw;   // giả lập: bỏ qua thời gian làm nóng
    gasSample = gasState ? sm.gasRaw >= gasThreshold - GAS_HYSTERESIS : sm.gasRaw >= gasThreshold;
  } else {
#if ENABLE_GAS_SENSOR
#if MQ2_USE_ANALOG
    int32_t sum = 0;
    for (int i = 0; i < GAS_SAMPLES_AVG; i++) sum += adcRead(PIN_MQ2_ADC);
    out.gasRaw = sum / GAS_SAMPLES_AVG;
    // Hysteresis: bật khi >= ngưỡng, chỉ tắt khi < ngưỡng - GAS_HYSTERESIS
    gasSample = gasState ? out.gasRaw >= gasThreshold - GAS_HYSTERESIS : out.gasRaw >= gasThreshold;
#else
    gasSample = (digitalRead(PIN_MQ2_DOUT) == (MQ2_DOUT_ACTIVE_LOW ? LOW : HIGH));
#endif
    if (warm) {   // MQ-2 vừa cấp nguồn cho số đo cao giả -> bỏ qua
      gasSample = false;
      out.warmup = true;
    }
#endif
  }
  out.gas = debounce(gasSample, gasState, gasCnt);
}

void pollEnv(uint32_t now, EnvReading& out) {
  out.dhtUpdated = false;
  out.soilUpdated = false;
  out.soilPctOverride = -1;
  const SimState sm = simCopy();

  // ---- DHT ----
  if (firstDht || (now - lastDhtMs) >= DHT_READ_INTERVAL_MS) {
    firstDht = false;
    lastDhtMs = now;
    float t = NAN, h = NAN;
    if (!sm.dhtFail) {
      // Thư viện DHT tự tắt ngắt (~5 ms) khi đo xung bit -> không bị Task_Safety chen ngang.
      // force=true cho nhiệt độ, độ ẩm dùng lại kết quả vừa đọc (cùng 1 lần giao tiếp).
      t = dht.readTemperature(false, true);
      h = dht.readHumidity(false);
    }
    if (!isnan(sm.temp)) t = sm.temp;
    if (!isnan(sm.hum)) h = sm.hum;
    if (sm.dhtFail) { t = NAN; h = NAN; }
    if (!isnan(t) && !isnan(h)) {
      dhtFails = 0;
      dhtFault = false;
      lastT = t;
      lastH = h;
    } else if (dhtFails < 255 && ++dhtFails >= DHT_FAULT_AFTER_FAILS) {
      dhtFault = true;
      lastT = NAN;
      lastH = NAN;
    }
    // 1–2 lần lỗi lẻ tẻ: giữ giá trị hợp lệ gần nhất
    out.dhtUpdated = true;
    out.temperature = lastT;
    out.humidity = lastH;
    out.faultDht = dhtFault;
  }

  // ---- Độ ẩm đất ----
  if (firstSoil || (now - lastSoilMs) >= SOIL_READ_INTERVAL_MS) {
    firstSoil = false;
    lastSoilMs = now;
    out.soilUpdated = true;
    if (sm.soilPct >= 0) {
      out.soilPctOverride = sm.soilPct;
      out.soilRaw = -1;
      out.soilOk = true;
      soilFails = 0;
      soilFault = false;
    } else {
      int32_t raw = 0;
      const bool ok = sampleSoil(raw);
      out.soilRaw = raw;
      out.soilOk = ok;
      if (ok) { soilFails = 0; soilFault = false; }
      else if (soilFails < 255 && ++soilFails >= SOIL_FAULT_AFTER_FAILS) soilFault = true;
    }
    out.faultSoil = soilFault;
  }
}

bool readSoilRawNow(int32_t& raw) { return sampleSoil(raw); }

void simSet(const SimState& s) {
  portENTER_CRITICAL(&simMux);
  sim = s;
  portEXIT_CRITICAL(&simMux);
}

SimState simGet() { return simCopy(); }

bool simActive() {
  const SimState s = simCopy();
  return s.soilPct >= 0 || !isnan(s.temp) || !isnan(s.hum) || s.flame >= 0 || s.gasRaw >= 0 || s.dhtFail;
}

void simClear() { simSet(SimState{-1, NAN, NAN, -1, -1, false}); }

}  // namespace sensors
