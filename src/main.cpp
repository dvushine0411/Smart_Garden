// =============================================================================
//  main.cpp — Smart Garden STEM (ESP32 + FreeRTOS + ThingsBoard Cloud)
//  Khởi tạo NVS, Mutex, Queue và 3 Task:
//    Task_Safety_Input  (Core 1, prio 3, 50 ms)  : lửa/gas, RFID, servo cổng, còi
//    Task_Env_Irrigation(Core 1, prio 2, 200 ms) : DHT, đất, controlQueue, control_engine, bơm, CLI, OLED, NVS
//    Task_Cloud_MQTT    (Core 0, prio 1, 100 ms) : Wi-Fi/MQTT, RPC, attributes, telemetry
// =============================================================================
#include <Arduino.h>
#include <esp_task_wdt.h>
#include "app_state.h"
#include "config_rules.h"
#include "cloud_protocol.h"
#include "storage_manager.h"
#include "sensor_manager.h"
#include "actuator_manager.h"
#include "rfid_manager.h"
#include "mqtt_manager.h"
#include "display_manager.h"
#include "serial_cli.h"
#include <math.h>

namespace {

void engineLog(const char* msg) { logf("ENG", "%s", msg); }

void wdtSetup() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
  esp_task_wdt_config_t c = {};
  c.timeout_ms = TASK_WDT_TIMEOUT_S * 1000;
  c.idle_core_mask = 0;
  c.trigger_panic = true;
  esp_task_wdt_reconfigure(&c);
#else
  esp_task_wdt_init(TASK_WDT_TIMEOUT_S, true);   // panic -> reset chip (relay về TẮT)
#endif
}

// -----------------------------------------------------------------------------
// Task_Env_Irrigation
// -----------------------------------------------------------------------------
void processCommand(const ControlCommand& cmd) {
  const uint32_t now = millis();
  CommandResult r;
  bool pump, dirty;
  {
    StateLock lock;
    r = g_engine.handle(g_data, cmd, now);
    pump = g_data.st.pumpOn;
    dirty = g_data.st.telemetryDirty;
  }
  actuators::setPump(pump, now);
  if (cmd.source == CmdSource::CLOUD && cmd.rpcId >= 0) {
    if (xQueueSend(g_resultQueue, &r, 0) != pdTRUE) logf("ENV", "resultQueue day - mat phan hoi RPC %ld", (long)r.rpcId);
  } else if (cmd.source == CmdSource::SERIAL_CLI) {
    cli::printResult(r);
  }
  if (dirty) notifyCloud();
}

void persistIfDue(uint32_t now) {
  uint8_t mask = 0;
  SystemConfig cfg;
  CardList cards;
  ConfigShadow shadow;
  {
    StateLock lock;
    if (g_data.persistMask && (int32_t)(now - g_data.persistDueMs) >= 0) {
      mask = g_data.persistMask;
      g_data.persistMask = 0;
      cfg = g_data.cfg;
      cards = g_data.cards;
      shadow = g_data.shadow;
    }
  }
  // Ghi NVS NGOÀI mutex
  if (mask & PERSIST_CONFIG) storage::saveConfig(cfg);
  if (mask & PERSIST_CARDS) storage::saveCards(cards);
  if (mask & PERSIST_SHADOW) storage::saveShadow(shadow);
  if (mask) logf("NVS", "Da luu (mask=0x%02X)", mask);
}

void envPeriodic(uint32_t now) {
  // 1. Cảm biến môi trường (không giữ mutex khi đọc)
  EnvReading er;
  sensors::pollEnv(now, er);
  const bool simOn = sensors::simActive();

  // 2. Serial CLI
  cli::poll(now);

  // 3. Cập nhật state + chạy control_engine
  bool pump, dirty;
  {
    StateLock lock;
    SystemState& st = g_data.st;
    if (er.dhtUpdated) {
      if (st.faultDht != er.faultDht) st.telemetryDirty = true;
      st.temperature = er.temperature;
      st.humidity = er.humidity;
      st.faultDht = er.faultDht;
    }
    if (er.soilUpdated) {
      if (er.soilPctOverride >= 0) {
        st.soilPct = er.soilPctOverride;
        st.soilRaw = cfgrules::soilPctToRaw(er.soilPctOverride, g_data.cfg.soilAdcDry, g_data.cfg.soilAdcWet);
        st.soilValid = true;
      } else {
        st.soilRaw = er.soilRaw;
        if (er.soilOk) {
          st.soilPct = cfgrules::soilRawToPct(er.soilRaw, g_data.cfg.soilAdcDry, g_data.cfg.soilAdcWet);
          st.soilValid = true;
        }
      }
      if (st.faultSoil != er.faultSoil) st.telemetryDirty = true;
      st.faultSoil = er.faultSoil;
    }
    if (st.simActive != simOn) { st.simActive = simOn; st.telemetryDirty = true; }
    g_engine.update(g_data, now);
    pump = st.pumpOn;
    dirty = st.telemetryDirty;
  }
  actuators::setPump(pump, now);

  // 4. NVS, OLED
  persistIfDue(now);
  display::update(now);
  if (dirty) notifyCloud();
}

void envTask(void*) {
  esp_task_wdt_add(nullptr);
  uint32_t nextTick = millis();
  for (;;) {
    esp_task_wdt_reset();
    uint32_t now = millis();
    int32_t waitMs = (int32_t)(nextTick - now);
    if (waitMs < 0) waitMs = 0;
    if (waitMs > ENV_TASK_PERIOD_MS) waitMs = ENV_TASK_PERIOD_MS;
    // Chờ lệnh trong Queue thay vì vTaskDelay: lệnh RPC/RFID được xử lý ngay lập tức
    ControlCommand cmd;
    if (xQueueReceive(g_controlQueue, &cmd, pdMS_TO_TICKS(waitMs)) == pdTRUE) {
      processCommand(cmd);
      while (xQueueReceive(g_controlQueue, &cmd, 0) == pdTRUE) processCommand(cmd);
    }
    now = millis();
    if ((int32_t)(now - nextTick) < 0) continue;
    nextTick = now + ENV_TASK_PERIOD_MS;
    envPeriodic(now);
  }
}

// -----------------------------------------------------------------------------
// Task_Safety_Input
// -----------------------------------------------------------------------------
void safetyTask(void*) {
  esp_task_wdt_add(nullptr);
  TickType_t lastWake = xTaskGetTickCount();
  int32_t gasThreshold;
  {
    StateLock lock;
    gasThreshold = g_data.cfg.gasThreshold;
  }
  for (;;) {
    esp_task_wdt_reset();
    const uint32_t now = millis();

    SafetyReading sr;
    sensors::pollSafety(now, gasThreshold, sr);
    const bool rfidOk = rfid::ready();

    bool hazardChanged;
    GateState gate;
    bool siren;
    uint32_t beepSeq;
    BuzzerPattern pattern;
    {
      StateLock lock;   // 1 lần khóa / chu kỳ
      SystemState& st = g_data.st;
      hazardChanged = st.flameDetected != sr.flame || st.gasDetected != sr.gas;
      if (hazardChanged || st.gasWarmup != sr.warmup || st.rfidReady != rfidOk) st.telemetryDirty = true;
      st.flameDetected = sr.flame;
      st.gasDetected = sr.gas;
      st.gasRaw = sr.gasRaw;
      st.gasWarmup = sr.warmup;
      st.rfidReady = rfidOk;
      gate = st.gate;
      siren = st.sirenOn;
      beepSeq = st.beepSeq;
      pattern = st.beepPattern;
      gasThreshold = g_data.cfg.gasThreshold;
    }
    // Lửa/gas đổi trạng thái -> đánh thức control_engine ngay (không chờ chu kỳ 200 ms)
    if (hazardChanged) {
      ControlCommand w;
      cloudproto::makeCommand(w, CmdType::WAKE, CmdSource::LOCAL);
      sendCommand(w, 0);   // Queue đầy cũng không sao: trạng thái đã nằm trong g_data
    }

    char uid[UID_STR_LEN];
    if (rfid::poll(now, uid, sizeof(uid))) {
      ControlCommand c;
      cloudproto::makeCommand(c, CmdType::RFID_SCAN, CmdSource::LOCAL);
      strncpy(c.text, uid, UID_STR_LEN - 1);
      if (!sendCommand(c, 20)) logf("SAFE", "controlQueue day - bo lo the %s", uid);
    }

    actuators::updateGate(gate, now);
    actuators::updateBuzzer(now, siren, beepSeq, pattern);
    actuators::pumpHardLimitCheck(now);

    vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(SAFETY_TASK_PERIOD_MS));
  }
}

}  // namespace

// -----------------------------------------------------------------------------
void setup() {
  actuators::beginEarly();   // relay bơm về TẮT trước mọi thứ khác
  Serial.begin(115200);
  delay(200);
  logf("BOOT", "=== Smart Garden STEM FW %s | ESP32 Dev Module ===", FW_VERSION);

  g_stateMutex = xSemaphoreCreateMutex();
  g_controlQueue = xQueueCreate(CONTROL_QUEUE_LEN, sizeof(ControlCommand));
  g_resultQueue = xQueueCreate(RESULT_QUEUE_LEN, sizeof(CommandResult));
  if (!g_stateMutex || !g_controlQueue || !g_resultQueue) {
    logf("BOOT", "LOI: khong tao duoc mutex/queue -> khoi dong lai");
    delay(1000);
    ESP.restart();
  }

  memset(&g_data, 0, sizeof(g_data));
  ControlEngine::initState(g_data.st);
  storage::begin();
  storage::loadAll(g_data.cfg, g_data.cards, g_data.shadow);
  g_engine.setLogger(engineLog);

  actuators::begin();
  sensors::begin();
  rfid::begin();
  display::begin();
  wdtSetup();

  logf("BOOT", "auto_mode=%s soil=%ld..%ld%% temp_high=%.1f gas=%ld | %d the | Cloud=%s",
       g_data.cfg.autoMode ? "true" : "false", (long)g_data.cfg.soilLow, (long)g_data.cfg.soilHigh,
       g_data.cfg.tempHigh, (long)g_data.cfg.gasThreshold, g_data.cards.count,
       ENABLE_CLOUD ? (cloud::configured() ? "BAT" : "CHUA CAU HINH") : "TAT");

  // Tạo Task_Cloud TRƯỚC để g_cloudTask có giá trị trước khi Task_Env gọi notifyCloud()
#if ENABLE_CLOUD
  if (cloud::configured())
    xTaskCreatePinnedToCore(cloud::taskFn, "Task_Cloud", CLOUD_TASK_STACK, nullptr, CLOUD_TASK_PRIO, &g_cloudTask, 0);
  else
    logf("BOOT", "secrets.h chua dien WIFI_SSID / TB_ACCESS_TOKEN -> chay OFFLINE (logic local van day du)");
#endif
  xTaskCreatePinnedToCore(safetyTask, "Task_Safety", SAFETY_TASK_STACK, nullptr, SAFETY_TASK_PRIO, &g_safetyTask, 1);
  xTaskCreatePinnedToCore(envTask, "Task_Env", ENV_TASK_STACK, nullptr, ENV_TASK_PRIO, &g_envTask, 1);
  cli::printHelp();
}

void loop() {
  // Mọi công việc nằm trong các Task FreeRTOS -> xóa loopTask để giải phóng RAM
  vTaskDelete(nullptr);
}
