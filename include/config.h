// =============================================================================
//  config.h — Toàn bộ chân GPIO, feature flags và hằng số mặc định
//  Board: ESP32 Dev Module (esp32dev) — cũng tương thích esp32doit-devkit-v1
// =============================================================================
#pragma once

#define FW_VERSION "1.2.0"

// -----------------------------------------------------------------------------
// FEATURE FLAGS (có thể ghi đè bằng build_flags trong platformio.ini: -DENABLE_CLOUD=0)
// -----------------------------------------------------------------------------
#ifndef ENABLE_CLOUD
#define ENABLE_CLOUD 1            // 0 = chạy offline thuần (test phần cứng)
#endif
#ifndef ENABLE_GAS_SENSOR
#define ENABLE_GAS_SENSOR 1       // 0 = bỏ qua MQ-2 (chưa lắp)
#endif
#ifndef ENABLE_FLAME_SENSOR
#define ENABLE_FLAME_SENSOR 1     // 0 = bỏ qua cảm biến lửa (chưa lắp)
#endif
#ifndef ENABLE_SIM_COMMANDS
#define ENABLE_SIM_COMMANDS 1     // 1 = cho phép lệnh "sim ..." trên Serial để giả lập cảm biến
#endif

// Loại DHT: DHT22 hoặc DHT11 (hằng số lấy từ thư viện Adafruit DHT: DHT11=11, DHT22=22)
#ifndef DHT_TYPE
#define DHT_TYPE DHT11
#endif

#ifndef RELAY_ACTIVE_LOW
#define RELAY_ACTIVE_LOW 0        // Relay mạch của bạn kích mức HIGH
#endif
#ifndef FLAME_ACTIVE_LOW
#define FLAME_ACTIVE_LOW 1        // DOUT cảm biến lửa = LOW khi thấy lửa
#endif
#ifndef MQ2_USE_ANALOG
#define MQ2_USE_ANALOG 0          // 0 = dùng chân số D0 của cảm biến gas (không cần cầu chia áp)
#endif
#ifndef MQ2_DOUT_ACTIVE_LOW
#define MQ2_DOUT_ACTIVE_LOW 0     // D0 cảm biến gas mạch của bạn xuất HIGH khi có gas
#endif
#ifndef PASSIVE_BUZZER
#define PASSIVE_BUZZER 1          // 1 = còi thụ động (phát sóng tone() cho to), 0 = còi chủ động (HIGH/LOW)
#endif
#ifndef BUZZER_ACTIVE_LOW
#define BUZZER_ACTIVE_LOW 0       // Đặt 1 nếu dùng module còi "Low Level Trigger"
#endif
#ifndef SERVO_DETACH_WHEN_IDLE
#define SERVO_DETACH_WHEN_IDLE 0  // 1 = nhả xung servo khi đứng yên (bớt rung/hú, tiết kiệm điện)
#endif
#ifndef WIFI_LOW_LATENCY
#define WIFI_LOW_LATENCY 1        // 1 = tắt modem-sleep để RPC phản hồi nhanh (tốn ~+30–40 mA)
#endif

// -----------------------------------------------------------------------------
// BẢNG CHÂN GPIO (không dùng strapping 0/2/12/15, không dùng 6–11 (flash),
// giữ TX0/RX0 = 1/3 cho Serial, analog chỉ dùng ADC1 vì ADC2 xung đột Wi-Fi)
// -----------------------------------------------------------------------------
#define PIN_DHT          33
#define PIN_SOIL_ADC     34   // ADC1_CH6, input-only
#define PIN_MQ2_ADC      35   // ADC1_CH7, input-only
#define PIN_MQ2_DOUT     35   // Cảm biến gas D0 nối vào GPIO 35
#define PIN_FLAME_DOUT   32   // Cảm biến lửa D0 nối vào GPIO 32
#define PIN_RFID_SS      5    // VSPI SS
#define PIN_RFID_SCK     18
#define PIN_RFID_MISO    19
#define PIN_RFID_MOSI    23
#define PIN_RFID_RST     17
#define PIN_PUMP_RELAY   26
#define PIN_SERVO        27
#define PIN_BUZZER       14

// -----------------------------------------------------------------------------
// SERVO CỔNG
// -----------------------------------------------------------------------------
#define SERVO_ANGLE_CLOSED      0
#define SERVO_ANGLE_OPEN        90
#define SERVO_MIN_US            500
#define SERVO_MAX_US            2400
#define SERVO_STEP_DEG          10    // Bước quay mỗi chu kỳ 50 ms -> 90° trong ~450 ms (giảm dòng khởi động, tránh sụt áp)
#define SERVO_DETACH_IDLE_MS    1500

// -----------------------------------------------------------------------------
// FREERTOS
// -----------------------------------------------------------------------------
#define SAFETY_TASK_PERIOD_MS   50
#define ENV_TASK_PERIOD_MS      200
#define CLOUD_TASK_PERIOD_MS    100
#define SAFETY_TASK_STACK       4096
#define ENV_TASK_STACK          6144
#define CLOUD_TASK_STACK        12288 // bắt tay TLS cần nhiều stack hơn
#define SAFETY_TASK_PRIO        3
#define ENV_TASK_PRIO           2
#define CLOUD_TASK_PRIO         1
#define CONTROL_QUEUE_LEN       16
#define RESULT_QUEUE_LEN        8
#define TASK_WDT_TIMEOUT_S      10    // Task Watchdog: Task_Safety/Task_Env treo > 10 s -> reset chip (bơm tắt)

// -----------------------------------------------------------------------------
// CẢM BIẾN
// -----------------------------------------------------------------------------
#define DHT_READ_INTERVAL_MS    2500  // An toàn cho cả DHT11 (1 s) và DHT22 (2 s)
#define DHT_FAULT_AFTER_FAILS   3     // 3 lần đọc lỗi liên tiếp -> sensor_fault_dht
#define SOIL_READ_INTERVAL_MS   2000
#define SOIL_SAMPLES            15    // Lấy trung vị 15 mẫu
#define SOIL_RAW_MIN_VALID      0     // Cho phép đọc sát 0 khi đất rất ướt
#define SOIL_RAW_MAX_VALID      4095  // Cho phép đọc tới 4095 khi đất rất khô (tránh báo lỗi giả FAULT_LOCK)
#define SOIL_MAX_SPREAD         600   // Độ phân tán (P80-P20)
#define SOIL_FAULT_AFTER_FAILS  2
#define SOIL_CALIB_MIN_DIFF     200   // |dry - wet| tối thiểu để hiệu chuẩn hợp lệ
#define DEBOUNCE_SAMPLES        3     // Flame / Gas: 3 mẫu liên tiếp (50 ms/mẫu)
#define GAS_SAMPLES_AVG         4
#define GAS_HYSTERESIS          100   // Gas tắt báo khi < threshold - 100 (chống nhấp nháy)
#define GAS_WARMUP_MS           3000  // Chờ 3 s đầu sau khi cấp nguồn cho cảm biến gas ổn định

// -----------------------------------------------------------------------------
// LOGIC ĐIỀU KHIỂN
// -----------------------------------------------------------------------------
#define EMERGENCY_EXIT_HOLD_MS   3000  // Phải an toàn liên tục 3 s mới thoát khẩn cấp
#define ALARM_BUZZER_DURATION_MS 3000  // Có lửa hoặc gas -> còi kêu liền 1 lúc 3 giây rồi tắt
#define PUMP_PULSE_ON_MS         1000  // Chế độ bơm chậm: chạy 1 giây
#define PUMP_PULSE_OFF_MS        4000  // Nghỉ 4 giây rồi mới bơm đợt tiếp theo
#define DEFAULT_SILENCE_S       60
#define DRY_RUN_MAX_CYCLES      3     // 3 đợt bơm liền mà đất không ẩm lên -> FAULT_LOCK (hết nước / cảm biến tuột dây). 0 = tắt, CHỈ khi test
#define DRY_RUN_MIN_RISE_PCT    3     // Độ ẩm phải tăng >= 3% mỗi chu kỳ bơm
#define PUMP_HARD_LIMIT_MS      130000UL // Chốt chặn cuối (độc lập control_engine) — lớn hơn mọi timeout cấu hình
#define RFID_REPEAT_GUARD_MS    2000  // Bỏ qua cùng 1 thẻ quẹt lặp trong 2 s
#define RFID_HEALTH_CHECK_MS    10000 // Kiểm tra RC522 còn sống mỗi 10 s, tự khởi tạo lại nếu treo
#define RFID_MAX_CARDS          10
#define ACCESS_EVENT_QUEUE      8     // Số lần quẹt thẻ giữ lại khi mất mạng (đầy -> bỏ lần cũ nhất)
#define ACCESS_EVENT_GAP_MS     150   // Giãn cách gửi: ThingsBoard ghi đè 2 giá trị cùng key trùng mili-giây
#define TELEMETRY_MIN_GAP_MS    250   // Gom các sự kiện dồn dập thành 1 bản tin
#define PERSIST_DELAY_MS        500   // Gom nhiều thay đổi cấu hình thành 1 lần ghi NVS

// UID mặc định nạp vào whitelist lần đầu (NVS trống): 0x09, 0x9B, 0xEC, 0x59
#define RFID_DEFAULT_UIDS { "09 9B EC 59" }

// -----------------------------------------------------------------------------
// MẠNG / MQTT
// -----------------------------------------------------------------------------
// Mã hóa đường truyền ESP32 <-> ThingsBoard (TLS) và xác minh máy chủ bằng include tb_root_ca.h.
// Muốn tắt tạm để dò lỗi hoặc dùng ThingsBoard tự cài: thêm  #define TB_USE_TLS 0  vào secrets.h.
// Code KHÔNG bao giờ tự hạ xuống kết nối không mã hóa khi TLS lỗi.
#define TB_TLS_PORT             8883
#define TLS_HANDSHAKE_TIMEOUT_S 15
#define MQTT_BUFFER_SIZE        1536  // >= 1024 theo yêu cầu; dư cho getSystemState
#define MQTT_MAX_PAYLOAD        (MQTT_BUFFER_SIZE - 96)  // chừa header MQTT + topic
#define MQTT_KEEPALIVE_S        30
#define MQTT_SOCKET_TIMEOUT_S   5
#define MQTT_RETRY_MS           5000  // Backoff kết nối lại MQTT
#define WIFI_RETRY_MS           20000 // Gọi lại WiFi.begin nếu mất kết nối quá lâu
#define CLIENT_ATTR_REFRESH_MS  60000 // Gửi lại client attributes (ip, rssi, heap) định kỳ
