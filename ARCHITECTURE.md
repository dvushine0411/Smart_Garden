# ARCHITECTURE.md — Smart Garden STEM System (ESP32 + FreeRTOS + ThingsBoard Cloud)

## 1. Tổng quan hệ thống
Hệ thống vườn thông minh STEM chạy trên vi điều khiển **ESP32 Dev Module (board `esp32dev`, bản 30 hoặc 38 chân; vẫn build được cho `esp32doit-devkit-v1` qua env `esp32doit`)**, kết hợp:
- **Điều khiển tự động theo ngưỡng** tại chỗ (tưới nước theo độ ẩm đất/nhiệt độ có cơ chế trễ *hysteresis*, mở cửa bằng thẻ RFID, tự động xử lý khẩn cấp khi phát hiện lửa/khí gas).
- **Điều khiển thủ công & cấu hình từ xa** qua **ThingsBoard Cloud** (`thingsboard.cloud:8883` có mã hóa TLS, giao thức MQTT) và ứng dụng di động **ThingsBoard Mobile App** (hai chiều bằng RPC + Shared Attributes).
- **Hoạt động độc lập khi mất mạng (Offline-first):** Mọi logic an toàn, quẹt thẻ mở cửa và tự động tưới vẫn chạy bình thường nhờ kiến trúc **FreeRTOS đa nhiệm** ngay cả khi Wi-Fi/MQTT đứt kết nối.

---

## 2. Cấu trúc thư mục dự án (PlatformIO)

```text
SmartGarden_STEM/
├── ARCHITECTURE.md
├── platformio.ini                 # Env: esp32dev (mặc định), esp32dev_bare, esp32dev_offline, esp32dev_oled, esp32doit
├── include/
│   ├── config.h                   # Toàn bộ chân GPIO, feature flags, hằng số mặc định
│   ├── secrets.example.h          # Mẫu cấu hình Wi-Fi & ThingsBoard ACCESS_TOKEN
│   ├── secrets.h                  # (gitignored) Thông tin thật do người dùng điền
│   └── types.h                    # Struct trạng thái, enum chế độ/ưu tiên, lệnh Queue
├── src/
│   ├── main.cpp                   # Khởi tạo NVS, Mutex, Queue, tạo 3 Task FreeRTOS
│   ├── app_state.h/.cpp           # SharedData + stateMutex + Queue + log 1 dòng nguyên tử
│   ├── config_rules.h/.cpp        # (thuần C++) Bảng khóa cấu hình, mặc định, validate/clamp, ràng buộc soil_low/high
│   ├── card_list.h/.cpp           # (thuần C++) Chuẩn hóa UID, whitelist thẻ
│   ├── cloud_protocol.h/.cpp      # (thuần C++) JSON ThingsBoard: telemetry, RPC, Shared Attributes + shadow
│   ├── storage_manager.h/.cpp     # Lưu/nạp ngưỡng, auto_mode, UID RFID, calib đất (Preferences/NVS)
│   ├── sensor_manager.h/.cpp      # Đọc DHT11/DHT22, độ ẩm đất (ADC1 median filter), MQ-2, Flame
│   ├── actuator_manager.h/.cpp    # Điều khiển Relay bơm, Servo MG90S cổng, Active Buzzer (non-blocking)
│   ├── rfid_manager.h/.cpp        # Đọc thẻ RC522 (SPI), kiểm tra whitelist UID
│   ├── control_engine.h/.cpp      # Máy trạng thái (FSM) & phân xử độ ưu tiên (Emergency > Manual > Auto)
│   ├── mqtt_manager.h/.cpp        # Wi-Fi + ThingsBoard MQTT (Telemetry, Shared Attributes, Two-way RPC)
│   ├── display_manager.h/.cpp     # (Tùy chọn, bật qua ENABLE_OLED) Màn hình OLED 0.96" SSD1306
│   └── serial_cli.h/.cpp          # Giao diện lệnh qua Serial để test/calib nhanh trước khi demo
└── docs/
    ├── WIRING.md                  # Sơ đồ nối dây, phân nguồn 5V/3.3V & lưu ý cầu chia áp MQ-2
    ├── THINGSBOARD_SETUP.md       # Hướng dẫn tạo Device, Widget App, Alarm Rule & Root Rule Chain
    └── TESTING.md                 # Kiểm thử giả lập trên PC + quy trình kiểm thử phần cứng từng giai đoạn
web/                               # Giao diện web đăng nhập & điều khiển qua ThingsBoard (xem docs/WEB_UI.md)
test/host/                         # Kiểm thử trên máy tính (không cần ESP32)
    ├── test_core.cpp              # Unit test FSM / cấu hình / thẻ / JSON
    ├── shim/                      # Arduino + FreeRTOS + phần cứng ảo -> chạy NGUYÊN firmware trên Linux
    ├── scenarios.py               # Kịch bản tích hợp với MQTT broker thật đóng vai ThingsBoard
    └── Makefile
```
*(Các module "thuần C++" không gọi phần cứng/mutex nên kiểm thử được trực tiếp; `control_engine` cũng thuần C++.)*

---

## 3. Cấu hình phần cứng & Bảng phân bổ chân GPIO (ESP32 Dev Module `esp32dev`, 30/38 chân)

Không dùng chân strapping (`GPIO 0, 2, 12, 15`), **không dùng GPIO 6–11** (nối flash, có lộ ra trên bản 38 chân), giữ nguyên `TX0/RX0` (`1, 3`) cho Serial debug, và **mọi chân Analog bắt buộc thuộc nhóm ADC1** (để không xung đột với Wi-Fi). `GPIO 5` cũng là chân strapping nhưng chỉ yêu cầu mức cao lúc boot; SDA của RC522 là đầu vào nên an toàn.

| Module / Linh kiện | Chân module | GPIO ESP32 | Nguồn cấp | Ghi chú kỹ thuật & Ràng buộc |
| :--- | :--- | :--- | :--- | :--- |
| **DHT22 / DHT11** | DATA | `GPIO 4` | `3.3V` | Chọn loại bằng `#define DHT_TYPE DHT22` (đổi sang `DHT11` nếu dùng DHT11) |
| **Độ ẩm đất điện dung** | AOUT | `GPIO 34` (ADC1) | `3.3V` | Input-only; lấy trung vị 15 mẫu + map theo `soil_adc_dry` / `soil_adc_wet` |
| **Cảm biến khí gas MQ-2** | AOUT | `GPIO 35` (ADC1) | `5V` (cuộn đốt) | **Bắt buộc qua cầu chia áp** — khuyến nghị `10kΩ` nối tiếp + `18kΩ` xuống GND (≤ 3,21V); `1kΩ/2kΩ` cho 3,33V (sát giới hạn) |
| **MQ-2 (chế độ số dự phòng)** | DOUT | `GPIO 32` | `5V` | Chỉ dùng khi `MQ2_USE_ANALOG == 0` (cũng phải qua chia áp nếu VCC=5V) |
| **Cảm biến lửa hồng ngoại** | DOUT | `GPIO 33` | `3.3V` | Cấp `3.3V` để `DOUT` an toàn cho ESP32; active-LOW (`FLAME_ACTIVE_LOW = 1`); bật `INPUT_PULLUP` để chân hở không báo cháy giả |
| **RFID RC522 (SPI)** | SDA (SS) | `GPIO 5` | `3.3V` | **Tuyệt đối không cấp 5V** |
| **RFID RC522 (SPI)** | SCK | `GPIO 18` | `3.3V` | VSPI chuẩn |
| **RFID RC522 (SPI)** | MISO | `GPIO 19` | `3.3V` | VSPI chuẩn |
| **RFID RC522 (SPI)** | MOSI | `GPIO 23` | `3.3V` | VSPI chuẩn |
| **RFID RC522 (SPI)** | RST | `GPIO 27` | `3.3V` | Reset RC522 |
| **Relay bơm nước (IN1)** | IN | `GPIO 26` | `5V` | Cấu hình `RELAY_ACTIVE_LOW = 1`; tương thích cả module 1 kênh và kênh 1 của module 4 kênh (bỏ trống IN2–IN4). Module opto 5V có thể không nhả với mức 3,3V → tách `JD-VCC` (xem `docs/WIRING.md`). Ghi mức TẮT trước `pinMode(OUTPUT)` để không nháy lúc boot |
| **Servo MG90S (Cửa cổng)** | PWM (Cam) | `GPIO 13` | `5V` ngoài | **Nối chung GND**; góc đóng `0°`, góc mở `90°` (có thể chỉnh trong `config.h`); quay từng bước `10°/50 ms` để giảm dòng đỉnh, tránh brownout |
| **Active Buzzer** | I/O (+) | `GPIO 25` | `3.3V–5V` | Điều khiển bằng `digitalWrite` + `millis()`, **không dùng `tone()`** để tránh xung đột timer LEDC với `ESP32Servo`; module kích mức thấp → `BUZZER_ACTIVE_LOW = 1` |
| **OLED 0.96" I2C (tùy chọn)** | SDA / SCL | `GPIO 21 / 22` | `3.3V` | Bật/tắt qua `#define ENABLE_OLED 0` (mặc định `0`) |

**Cấu hình Feature Flags trong `include/config.h`:**
- `ENABLE_CLOUD` (mặc định `1`): Khi đặt `0`, chạy chế độ offline để test phần cứng thuần.
- `ENABLE_OLED` (mặc định `0`): Tắt/bật màn hình SSD1306.
- `DHT_TYPE` (`DHT22` hoặc `DHT11`, mặc định `DHT22`).
- `RELAY_ACTIVE_LOW` (mặc định `1`).
- `FLAME_ACTIVE_LOW` (mặc định `1`).
- `MQ2_USE_ANALOG` (mặc định `1`; đặt `0` nếu chỉ dùng chân số `DOUT`).
- `ENABLE_GAS_SENSOR` (mặc định `1`), `ENABLE_FLAME_SENSOR` (mặc định `1`): Cho phép tắt nhanh cảm biến chưa lắp để không báo lỗi giả khi test từng cụm (env `esp32dev_bare` tắt sẵn cả hai).
- `BUZZER_ACTIVE_LOW` (mặc định `0`), `MQ2_DOUT_ACTIVE_LOW` (mặc định `1`), `SERVO_DETACH_WHEN_IDLE` (mặc định `0`), `WIFI_LOW_LATENCY` (mặc định `1`, tắt modem-sleep để RPC phản hồi nhanh), `ENABLE_SIM_COMMANDS` (mặc định `1`, lệnh Serial `sim ...` giả lập cảm biến).
- Mọi flag có thể ghi đè bằng `build_flags` (`-DENABLE_CLOUD=0`) mà không sửa `config.h`.
- **Lưu ý nguồn:** Toàn bộ tải `5V` (Servo MG90S, bơm chìm 5V, Relay, MQ-2) lấy từ nguồn `5V >= 2A` ổn định (pin 18650 + mạch tăng áp 5V 2A hoặc sạc dự phòng 5V–2A), nối chung GND với ESP32.

---

## 4. Thư viện PlatformIO (`platformio.ini`)
- `platform = espressif32@^6.9.0` (Arduino-ESP32 core 2.0.17), `board = esp32dev`, `framework = arduino`, `monitor_speed = 115200`, `monitor_filters = esp32_exception_decoder`
- `knolleary/PubSubClient@^2.8` (**Bắt buộc gọi `setBufferSize`** — dùng `1536` (≥ 1024) để `getSystemState`/client attributes luôn vừa; payload lớn nhất đo được 634 byte)
- `bblanchon/ArduinoJson@^7.2.0` (sử dụng API v7 `JsonDocument`, không dùng `StaticJsonDocument`)
- `adafruit/DHT sensor library@^1.4.6` & `adafruit/Adafruit Unified Sensor@^1.1.14`
- `miguelbalboa/MFRC522@^1.4.11`
- `madhephaestus/ESP32Servo@^3.0.5`
- (Conditional/optional nếu bật OLED): `adafruit/Adafruit SSD1306`, `adafruit/Adafruit GFX Library`

---

## 5. Kiến trúc đa nhiệm FreeRTOS & Đồng bộ dữ liệu

### 5.1. Danh sách Tasks
| Task | Core | Priority | Chu kỳ | Trách nhiệm |
| :--- | :--- | :--- | :--- | :--- |
| `Task_Safety_Input` | Core 1 | High (`3`) | `50 ms` | Quét RFID RC522, đọc Flame/MQ-2 có debounce (`3` mẫu liên tiếp), cập nhật máy trạng thái Servo cổng & mẫu tiếng còi Buzzer (non-blocking). |
| `Task_Env_Irrigation` | Core 1 | Medium (`2`) | `200 ms` loop | **Chờ trên `controlQueue` (thay cho `vTaskDelay`)** nên lệnh RPC/RFID được xử lý ngay; mỗi 200 ms: đọc DHT mỗi `>= 2500 ms`, độ ẩm đất mỗi `2000 ms`, `serial_cli`, chạy `control_engine`, ghi relay bơm, ghi NVS (gom 500 ms), OLED (nếu bật). |
| `Task_Cloud_MQTT` | Core 0 | Low (`1`) | `100 ms` loop | Duy trì Wi-Fi/MQTT (backoff `5 s`, gọi lại `WiFi.begin` sau `20 s`), getter RPC trả lời ngay, setter RPC đẩy vào `controlQueue` rồi trả kết quả thật qua `resultQueue`, publish Telemetry mỗi `telemetry_interval_ms` (mặc định `3000 ms`) hoặc ngay khi có sự kiện (gom tối thiểu `250 ms`/bản tin). Ngủ bằng `ulTaskNotifyTake` để được đánh thức tức thì. |

- `loop()` tự xóa (`vTaskDelete`) để giải phóng RAM; `serial_cli` chạy trong `Task_Env_Irrigation`.
- **Task Watchdog** `10 s` (panic → reset) giám sát `Task_Safety_Input` và `Task_Env_Irrigation`: treo → chip reset, relay về TẮT. `Task_Cloud_MQTT` không đăng ký vì `connect()` có thể chặn tới vài giây (chỉ ảnh hưởng Core 0).
- **Một Task ghi cho mỗi cơ cấu chấp hành:** relay do `Task_Env` ghi; servo & còi do `Task_Safety` ghi. Thêm **chốt chặn cứng** `PUMP_HARD_LIMIT_MS = 130 s` kiểm tra ở `Task_Safety`, độc lập với `control_engine`.

### 5.2. Cơ chế đồng bộ
- `SemaphoreHandle_t stateMutex`: Bảo vệ struct `SystemState` và `SystemConfig`. **Tuyệt đối không giữ mutex khi gọi `vTaskDelay`, đọc DHT, hay gửi/nhận mạng.**
- `QueueHandle_t controlQueue`: Độ dài `16`, truyền struct `ControlCommand` từ `Task_Cloud_MQTT`, `Task_Safety_Input` (sự kiện RFID; lửa/gas chỉ gửi lệnh `WAKE` vì giá trị cảm biến đã nằm trong `SystemState` → đầy Queue cũng không mất trạng thái) và `serial_cli` sang bộ xử lý trung tâm `control_engine`.
- `QueueHandle_t resultQueue`: Độ dài `8`, `CommandResult` (kết quả thật sau phân xử, vd `EMERGENCY_ACTIVE`) về `Task_Cloud_MQTT` để trả lời RPC.
- `adcMutex`: GPIO34 (Task_Env) và GPIO35 (Task_Safety) cùng dùng ADC1.
- **Chống race condition:** Mỗi lệnh đổi trạng thái đều đi qua `control_engine` duy nhất để phân xử ưu tiên và phát cờ `telemetryDirty = true` để `Task_Cloud_MQTT` đẩy trạng thái mới nhất lên App ngay lập tức.

---

## 6. Logic điều khiển & Máy trạng thái (FSM)

### 6.1. Thứ tự phân xử ưu tiên (Cao $\rightarrow$ Thấp)
1. **`EMERGENCY` (Khẩn cấp — Lửa hoặc Gas):**
   - Trigger: `flame_detected == true` (debounce `>= 3` lần đọc liên tiếp) hoặc `gas_raw >= gas_threshold` (debounce 3 mẫu, trung bình 4 lần đọc ADC; chỉ hết báo khi `< gas_threshold − 100` — hysteresis), sau thời gian khởi động cảm biến `gas_warmup_ms = 20000 ms` (áp dụng cả chế độ analog và DOUT) để tránh báo giả lúc vừa cấp nguồn.
   - Hành động:
     - Còi Buzzer kêu mẫu khẩn cấp liên tục (có thể tạm tắt tiếng bằng RPC `silenceAlarm` trong `60 s`, nhưng vẫn giữ trạng thái báo động).
     - Nếu `auto_open_gate_on_emergency == true`: Tự động mở cửa cổng để thoát khí/người.
     - Nếu `flame_detected == true` **và** `safety_pump_on_fire == true`: Bật bơm **ngay lập tức** (không chờ cooldown của lần tưới trước), vẫn chịu giới hạn `max_pump_run_ms`; cháy kéo dài thì nghỉ `pump_cooldown_ms` giữa các đợt. Riêng rò rỉ gas **không** tự bật bơm nước.
     - Mọi lệnh bơm thủ công và lệnh đóng cổng (khi `auto_open_gate_on_emergency`) bị từ chối với lỗi `EMERGENCY_ACTIVE`; lệnh bơm tay đang chạy bị hủy.
   - Thoát `EMERGENCY`: Chỉ khi cả lửa và gas trở về an toàn liên tục tối thiểu `3000 ms` (hysteresis thoát báo động). Cổng đã mở do khẩn cấp tự đóng sau `gate_auto_close_ms`.

2. **`MANUAL` (Điều khiển trực tiếp từ người dùng qua App / Serial CLI):**
   - Người dùng chuyển `auto_mode = false` hoặc gửi trực tiếp lệnh RPC:
     - `setPump(true/false)`: Bật/tắt bơm ngay lập tức. Khi bật tay ở chế độ `auto_mode = true`, giữ cờ `manual_pump_override` cho đến khi người dùng tắt hoặc chạm `manual_pump_timeout_ms` (`30000 ms`) hoặc gửi lại `setAutoMode` (đã ghi trong `docs/THINGSBOARD_SETUP.md`). `setPump(false)` khi AUTO đang tưới: tắt và nghỉ `pump_cooldown_ms`, sau đó AUTO tự quyết.
     - `setGate("OPEN" | "CLOSE" | "PULSE")`: `OPEN` giữ mở, `CLOSE` đóng ngay, `PULSE` mở rồi tự đóng sau `gate_auto_close_ms` (`4000 ms`).
   - Mọi lệnh thủ công bật bơm vẫn bị khóa bởi `max_pump_run_ms` (hoặc `manual_pump_timeout_ms`) để tránh ngập khay demo nếu quên tắt.

3. **`AUTO` (Tự động theo ngưỡng — chạy khi `auto_mode == true` và không có `EMERGENCY`):**
   - **Tưới nước tự động (Hysteresis + Bảo vệ lỗi cảm biến):**
     - Chỉ xét tưới khi đọc độ ẩm đất hợp lệ (nếu `sensor_fault_soil == true` thì không tự bật bơm, đang bơm thì dừng, `pump_reason = FAULT_LOCK`). Lỗi đất = median ngoài `50..4050` hoặc độ phân tán P80−P20 > `400` (chân ADC hở), 2 lần liên tiếp.
     - **Bật bơm** khi `now - last_pump_stop_ms >= pump_cooldown_ms` **VÀ**:
       - `soil_moisture_pct < soil_low` (mặc định `40%`), **HOẶC**
       - (`!isnan(temperature)` && `!sensor_fault_dht` && `temperature >= temp_high` && `soil_moisture_pct < (soil_low + soil_high) / 2`) (nóng thì tưới sớm hơn — **ngưỡng giữa** tạo vùng trễ; nếu dùng `soil_high` như bản cũ, bơm sẽ bật/tắt liên tục quanh `soil_high`).
     - **Tắt bơm** khi:
       - `soil_moisture_pct >= soil_high` (mặc định `65%`), **HOẶC**
       - Thời gian chạy liên tục đạt `max_pump_run_ms` (mặc định `15000 ms`) $\rightarrow$ chuyển sang nghỉ `pump_cooldown_ms` (mặc định `10000 ms`).
     - **Bảo vệ chạy khô (`FAULT_LOCK`):** `3` chu kỳ liên tiếp chạm `max_pump_run_ms` mà độ ẩm tăng `< 3%` (hết nước / cảm biến tuột khỏi đất) → khóa tưới tự động. Mở khóa: RPC `clearFault`, CLI `fault clear`, hoặc bật lại `auto_mode`.
   - **Cửa tự động bằng thẻ RFID:**
     - Nếu UID nằm trong danh sách `whitelist` (tối đa `10` thẻ, lưu trong NVS, mặc định nạp sẵn placeholder `A3 4F 12 9B`; thêm thẻ thật bằng `card add-last`): Còi kêu `1` tiếng bíp ngắn $\rightarrow$ mở Servo `90°` $\rightarrow$ tự đóng `0°` sau `gate_auto_close_ms` (`4000 ms`; quẹt lại khi đang mở thì gia hạn). Ghi `gate_reason = "RFID_ALLOW"` + `last_uid`.
     - Nếu UID lạ: Giữ nguyên cổng đóng, còi kêu `3` tiếng ngắn, ghi `gate_reason = "RFID_DENY"` (giữ `gate_auto_close_ms` rồi về `IDLE`) + `last_uid` + cảnh báo truy cập trái phép.
     - Thẻ để yên trên đầu đọc chỉ tính 1 lần (`RFID_REPEAT_GUARD_MS = 2000`); RC522 được kiểm tra `VersionReg` mỗi `10 s`, treo/rút dây thì tự khởi tạo lại.

---

## 7. Hợp đồng dữ liệu ThingsBoard Cloud (MQTT Contract)

- **Broker:** `thingsboard.cloud`, cổng `8883` (MQTT qua TLS 1.2, xác minh máy chủ bằng chứng chỉ gốc trong `tb_root_ca.h`; TLS lỗi thì chạy offline, không tự hạ xuống cổng `1883`)
- **Xác thực:** `username = TB_ACCESS_TOKEN` (từ `include/secrets.h`)
- **Client ID:** Sinh duy nhất theo `WiFi.macAddress()` (ví dụ `smartgarden-<mac>`).

### 7.1. Telemetry (`v1/devices/me/telemetry`)
Gửi định kỳ mỗi `telemetry_interval_ms` (mặc định `3 s`, chỉnh `2..60 s` qua Shared Attribute — tiết kiệm hạn mức gói miễn phí) và gửi ngay khi phát sinh sự kiện (bật/tắt bơm, đóng/mở cổng, quẹt thẻ, đổi trạng thái cảnh báo, lỗi cảm biến):
```json
{
  "temperature": 29.5,
  "humidity": 68.0,
  "soil_moisture": 42,
  "soil_raw": 2450,
  "gas_raw": 620,
  "gas_detected": false,
  "flame_detected": false,
  "pump_state": false,
  "pump_reason": "IDLE",
  "gate_state": "CLOSED",
  "gate_reason": "IDLE",
  "auto_mode": true,
  "emergency": false,
  "alarm_active": false,
  "last_uid": "A3 4F 12 9B",
  "last_uid_valid": true,
  "sensor_fault_dht": false,
  "sensor_fault_soil": false,
  "uptime_s": 128,
  "rssi": -58
}
```
*(Giá trị `pump_reason`: `"IDLE" | "AUTO_SOIL" | "AUTO_TEMP" | "MANUAL" | "FIRE_SAFETY" | "COOLDOWN" | "FAULT_LOCK"`).*
*(Bổ sung: `mode` (`AUTO|MANUAL|EMERGENCY`), `alarm_muted`, `gas_warmup`, `rfid_ready`, `sim_active` (chỉ khi đang giả lập). Không gửi `temperature/humidity` khi DHT lỗi (JSON không có `NaN`), `gas_raw` khi dùng DOUT, `last_uid*` khi chưa quẹt thẻ.)*
*(Client attributes `v1/devices/me/attributes`: `fw_version, board, mac, ip, free_heap, cards_count` + cấu hình đang chạy với tiền tố `active_` — gửi khi kết nối, khi cấu hình đổi và mỗi 60 s.)*
*(Giá trị `gate_state`: `"CLOSED" | "OPEN"`; `gate_reason`: `"IDLE" | "RFID_ALLOW" | "RFID_DENY" | "MANUAL" | "EMERGENCY"`).*

### 7.2. Shared Attributes (Cấu hình ngưỡng từ xa)
- Subscribe: `v1/devices/me/attributes` và `v1/devices/me/attributes/response/+`
- Khi vừa kết nối MQTT, publish request vào `v1/devices/me/attributes/request/1` để kéo toàn bộ cấu hình mới nhất từ Cloud:
  ```json
  {"sharedKeys":"auto_mode,soil_low,soil_high,temp_high,gas_threshold,gate_auto_close_ms,max_pump_run_ms,pump_cooldown_ms,safety_pump_on_fire,auto_open_gate_on_emergency,manual_pump_timeout_ms,telemetry_interval_ms"}
  ```
- **Cơ chế shadow (chống ghi đè thay đổi local):** thiết bị lưu NVS giá trị Shared Attributes đã thấy lần trước. Khi đồng bộ lúc kết nối lại, khóa nào **trên Cloud không đổi** so với shadow thì giữ giá trị local (thay đổi bằng CLI / `setAutoMode` khi offline); khóa nào **Cloud đã đổi** thì áp dụng. Cập nhật đẩy trực tiếp (`v1/devices/me/attributes`) luôn được áp dụng.
- Kiểm tra miền giá trị hợp lệ (validate & clamp) trước khi áp dụng và lưu xuống NVS (`Preferences`):
  - `auto_mode`: `bool` (mặc định `true`)
  - `soil_low`: `0..90` (mặc định `40`, luôn đảm bảo `soil_low < soil_high - 5`)
  - `soil_high`: `10..100` (mặc định `65`)
  - `temp_high`: `15.0..60.0` (mặc định `35.0`)
  - `gas_threshold`: `200..4000` (mặc định `1800`)
  - `gate_auto_close_ms`: `1000..30000` (mặc định `4000`)
  - `max_pump_run_ms`: `2000..60000` (mặc định `15000`)
  - `pump_cooldown_ms`: `1000..60000` (mặc định `10000`)
  - `safety_pump_on_fire`: `bool` (mặc định `false` để an toàn khi thử bật lửa cạnh mô hình demo; người dùng bật `true` trên App khi muốn tự xịt nước)
  - `auto_open_gate_on_emergency`: `bool` (mặc định `true`)
  - `manual_pump_timeout_ms`: `2000..120000` (mặc định `30000`)
  - `telemetry_interval_ms`: `2000..60000` (mặc định `3000`)
  - Patch nhiều khóa được áp dụng **nguyên tử** (1 lần ghi NVS); nếu `soil_low` và `soil_high` cùng đổi mà vi phạm ràng buộc thì ưu tiên `soil_high`.

### 7.3. Two-way RPC (`v1/devices/me/rpc/request/+` $\rightarrow$ `v1/devices/me/rpc/response/{id}`)
| Method | Params | Phản hồi / Hành vi |
| :--- | :--- | :--- |
| `setAutoMode` | `true` / `false` | Bật/tắt chế độ tự động, lưu NVS, trả `{"auto_mode": bool}` |
| `getAutoMode` | `{}` | Trả `bool` (dùng cho nút gạt Switch Widget ThingsBoard) |
| `setPump` | `true` / `false` | Điều khiển bơm thủ công (tôn trọng timeout an toàn), trả `{"pump_state": bool}` |
| `getPumpState` | `{}` | Trả `bool` |
| `setGate` | `"OPEN" \| "CLOSE" \| "PULSE"` hoặc `true/false` | `true` tương đương `"PULSE"` (mở rồi tự đóng), `false` tương đương `"CLOSE"`, trả `{"gate_state": "..."}` |
| `getGateState` | `{}` | Trả `bool` (`true` nếu đang `"OPEN"`) |
| `silenceAlarm` | `60` (giây) hoặc `true` | Tạm tắt tiếng còi buzzer (mặc định `60s`), không tắt giám sát |
| `addCard` | `"A3 4F 12 9B"` | Thêm UID thẻ RFID vào whitelist NVS |
| `removeCard` | `"A3 4F 12 9B"` | Xóa UID khỏi whitelist NVS |
| `listCards` | `{}` | Trả mảng các UID đã đăng ký |
| `calibrateSoil` | `{"dry": 3300, "wet": 1400}` | Lưu giá trị ADC khô/ướt vào NVS |
| `getSystemState` | `{}` | Trả snapshot JSON trạng thái hiện tại |
| `setConfig` | `{"soil_low":35,...}` | Đặt nhiều khóa cấu hình cùng lúc |
| `getConfig` | `{}` | Trả toàn bộ cấu hình đang chạy |
| `clearFault` | `{}` | Xóa `FAULT_LOCK` của bơm |

- Getter trả lời ngay trong `Task_Cloud_MQTT`; setter đi qua `controlQueue` → `control_engine` → `resultQueue` nên phản hồi là **kết quả thật**: `{"ok":true,...}` hoặc `{"ok":false,"error":"EMERGENCY_ACTIVE|BAD_PARAM|BAD_UID|CARDS_FULL|NOT_FOUND|BAD_CALIB|BUSY|UNKNOWN_METHOD"}`.
- Params chấp nhận `true`, `"true"`, `1`, `"on"`, `{"value": ...}` và chuỗi JSON lồng (một số widget gửi kiểu này). UID chấp nhận `a34f129b`, `A3:4F:12:9B`, `A3-4F-12-9B`.

---

## 8. Serial CLI phục vụ Test & Hiệu chuẩn (115200 baud)
Hỗ trợ gõ lệnh trực tiếp trên Serial Monitor khi lắp phần cứng:
- `status` — in toàn bộ cảm biến, trạng thái, ngưỡng hiện tại
- `auto on` / `auto off`
- `pump on` / `pump off`
- `gate open` / `gate close` / `gate pulse`
- `calib dry` / `calib wet` — lấy mẫu ADC đất hiện tại lưu vào NVS
- `card add <UID>` / `card add-last` / `card rm <UID>` / `card list`
- `set soil_low <val>` / `set soil_high <val>` / `set temp_high <val>` / `set gas_threshold <val>`
- `alarm mute [giây]` / `alarm unmute` / `reset-config` / `fault clear` / `reboot` / `config` / `help`
- `card clear`; `set <bất kỳ khóa cấu hình nào>` (kể cả `soil_adc_dry`, `max_pump_run_ms`...)
- `sim soil <%> | temp <C> | hum <%> | flame 0/1 | gas <raw> | dht fail/ok | card <UID> | <x> off | off` — giả lập cảm biến chưa lắp (telemetry báo `sim_active`)

---

## 9. Quy ước code & Tiêu chí nghiệm thu
- Code C++ rõ ràng, chia module tách bạch, **không dùng `delay()` chặn luồng** trong các hàm điều khiển/MQTT/RFID (chỉ dùng `vTaskDelay` trong Task hoặc `millis()` state machine).
- Không dùng `String` động liên tục gây phân mảnh heap trong vòng lặp telemetry/MQTT — ưu tiên buffer `char[]` cố định và `ArduinoJson` v7.
- Comment tiếng Việt ngắn gọn ở các đoạn logic quan trọng (hysteresis, phân xử ưu tiên, cầu chia áp, an toàn bơm).
- `secrets.h` phải được thêm vào `.gitignore`; chỉ commit `secrets.example.h`.
- Trong `docs/THINGSBOARD_SETUP.md`, ghi rõ cấu hình Alarm Rule & Root Rule Chain (bao gồm thiết lập `msgType: "POST_ATTRIBUTES_REQUEST"`, `metadata.notifyDevice = "true"` và bật **`Force notification to the device`** trên node `save attributes` khi cần ThingsBoard đẩy ngược Shared Attributes về thiết bị).
---

## 10. Nhật ký tối ưu so với bản thiết kế ban đầu (v1.1)

| # | Vấn đề ở bản thiết kế ban đầu | Cách xử lý trong code |
|---|---|---|
| 1 | Board thực tế là ESP32 Dev Module | `board = esp32dev`; giữ env `esp32doit` cho DOIT V1; ghi chú cấm GPIO 6–11 trên bản 38 chân |
| 2 | `setAutoMode` (RPC) và Shared Attribute `auto_mode` xung đột: khi kết nối lại, giá trị cũ trên Cloud ghi đè thay đổi local | Cơ chế **shadow** (mục 7.2) + client attributes `active_*` cho dashboard |
| 3 | Tưới theo nhiệt độ dùng điều kiện `soil < soil_high` → bơm dao động quanh `soil_high` (chỉ cooldown làm trễ) | Ngưỡng giữa `(soil_low + soil_high) / 2` |
| 4 | `FAULT_LOCK` có trong danh sách nhưng chưa định nghĩa; cảm biến tuột/hết nước → bơm lặp vô hạn | Bảo vệ chạy khô 3 chu kỳ + khóa khi cảm biến đất lỗi |
| 5 | Bơm chữa cháy phải chờ cooldown của lần tưới trước (phát hiện khi giả lập) | Cháy → bơm ngay; cooldown chỉ giữa các đợt chữa cháy |
| 6 | Thẻ để yên trên RC522 bị đọc liên tục → mở cổng/bíp lặp; RC522 có thể treo do nhiễu | Lọc quẹt lặp 2 s + health check `VersionReg` mỗi 10 s |
| 7 | RPC trả lời trước khi lệnh được phân xử (không báo được bị chặn do khẩn cấp) | `resultQueue` trả kết quả thật |
| 8 | Task_Env dùng `vTaskDelay(200)` → lệnh chờ tới 200 ms | Chờ trên `controlQueue` có timeout → xử lý tức thì |
| 9 | Gas chỉ có ngưỡng đơn → nhấp nháy quanh ngưỡng | Hysteresis 100 + trung bình 4 mẫu; warm-up áp dụng cả DOUT |
| 10 | Chân lửa/DOUT hở (chưa lắp, tuột dây) báo cháy giả | `INPUT_PULLUP` + env `esp32dev_bare` |
| 11 | Relay có thể nháy lúc boot; servo + bơm khởi động cùng lúc gây brownout | Ghi mức TẮT trước `pinMode`; servo quay từng bước; khuyến nghị tụ 470–1000 µF |
| 12 | Không có cơ chế tự phục hồi khi Task treo | Task Watchdog 10 s + chốt chặn cứng bơm 130 s |
| 13 | Telemetry 2 s × ~20 key tốn hạn mức ThingsBoard Cloud | Mặc định 3 s, chỉnh được; sự kiện gửi ngay, gom tối thiểu 250 ms |
| 14 | Lưu NVS có thể hỏng / đổi cấu trúc struct | Blob có `magic + version + size + CRC32`, hỏng → mặc định; gom ghi 500 ms; chỉ Task_Env ghi NVS |
| 15 | Module relay opto 5V có thể không nhả với tín hiệu 3,3 V | Hướng dẫn tách `JD-VCC` trong `docs/WIRING.md` |
| 16 | Chưa có cách kiểm thử trước khi lắp mạch | Lệnh `sim` trên Serial + bộ giả lập toàn hệ thống trên PC (`test/host`, `docs/TESTING.md`) |
| 17 | Telemetry trạng thái không phân biệt được 2 lần quẹt cùng một thẻ, không có lịch sử ra vào | Sự kiện `access_event` riêng cho mỗi lần quẹt, hàng đợi 8 lượt khi mất mạng |
