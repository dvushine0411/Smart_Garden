# THINGSBOARD_SETUP.md — Cấu hình ThingsBoard Cloud cho Smart Garden STEM

> Tên menu có thể khác đôi chút giữa các phiên bản ThingsBoard Cloud; bản chất các bước không đổi.

## 1. Tạo thiết bị & lấy Access Token

1. Đăng nhập `https://thingsboard.cloud` → **Entities → Devices** → **+ → Add new device**, tên ví dụ `SmartGarden-01`.
2. Mở thiết bị → **Copy access token**.
3. Trên máy tính: sao chép `include/secrets.example.h` thành `include/secrets.h` (đã có sẵn bản trống) và điền:
   ```c
   #define WIFI_SSID        "TenWiFi_2.4GHz"
   #define WIFI_PASSWORD    "matkhau"
   #define TB_ACCESS_TOKEN  "token_vua_copy"
   ```
   ESP32 chỉ dùng được Wi-Fi **2.4 GHz**. Nếu để nguyên `YOUR_...`, firmware tự chạy **offline** (log: `chay OFFLINE`).
4. Nạp code, mở Serial: thấy `[MQTT] Da ket noi ThingsBoard` và tab **Latest telemetry** của thiết bị bắt đầu có dữ liệu.

Thiết bị dùng MQTT qua TLS `thingsboard.cloud:8883` (đã mã hóa), username = Access Token, client ID = `smartgarden-<mac>`.

## 2. Dữ liệu thiết bị gửi lên

**Telemetry** (`v1/devices/me/telemetry`) — gửi mỗi `telemetry_interval_ms` (mặc định 3 s) và **ngay lập tức** khi có sự kiện
(bơm/cổng đổi trạng thái, quẹt thẻ, báo động, lỗi cảm biến; các sự kiện dồn dập được gom tối đa 4 bản tin/giây):

| Key | Kiểu | Ý nghĩa |
|---|---|---|
| `temperature`, `humidity` | số | Bỏ qua (không gửi) khi DHT lỗi |
| `soil_moisture`, `soil_raw` | số | % và ADC thô |
| `gas_raw`, `gas_detected`, `gas_warmup` | số/bool | `gas_warmup`=true trong 20 s đầu (MQ-2 đang làm nóng) |
| `flame_detected` | bool | |
| `pump_state`, `pump_reason` | bool / chuỗi | `IDLE, AUTO_SOIL, AUTO_TEMP, MANUAL, FIRE_SAFETY, COOLDOWN, FAULT_LOCK` |
| `gate_state`, `gate_reason` | chuỗi | `OPEN/CLOSED`; `IDLE, RFID_ALLOW, RFID_DENY, MANUAL, EMERGENCY` |
| `auto_mode`, `mode` | bool / chuỗi | `mode` = `AUTO / MANUAL / EMERGENCY` |
| `emergency`, `alarm_active`, `alarm_muted` | bool | |
| `last_uid`, `last_uid_valid` | chuỗi / bool | Chỉ có sau lần quẹt thẻ đầu tiên |
| `sensor_fault_dht`, `sensor_fault_soil`, `rfid_ready` | bool | |
| `sim_active` | bool | Chỉ xuất hiện khi đang dùng lệnh `sim` (giả lập) trên Serial |
| `uptime_s`, `rssi` | số | |
| `access_event` | JSON | Mỗi lần quẹt thẻ gửi riêng 1 bản: `{"uid":"A3 4F 12 9B","ok":true,"age_ms":120}`. Giờ quẹt = thời điểm nhận − `age_ms`. Mất mạng giữ 8 lượt gần nhất rồi gửi bù (reset/mất điện thì mất) |

**Client attributes** (gửi khi kết nối, khi cấu hình đổi và mỗi 60 s): `fw_version, board, mac, ip, free_heap, cards_count`
và cấu hình **đang chạy thật** với tiền tố `active_` (vd `active_soil_low`). Dùng các key `active_*` để hiển thị trên dashboard
giá trị thiết bị đang áp dụng (có thể khác Shared Attributes nếu vừa đổi bằng Serial/RPC).

## 3. Shared Attributes (cấu hình từ xa)

Thiết bị → tab **Attributes** → chọn scope **Shared attributes** → **+** để thêm. Chỉ cần tạo key muốn chỉnh; key không có thì thiết bị giữ giá trị hiện tại.

| Key | Kiểu | Miền hợp lệ | Mặc định |
|---|---|---|---|
| `auto_mode` | Boolean | | true |
| `soil_low` | Integer | 0..90 (luôn < `soil_high` − 5) | 40 |
| `soil_high` | Integer | 10..100 | 65 |
| `temp_high` | Double | 15..60 | 35.0 |
| `gas_threshold` | Integer | 200..4000 | 1800 |
| `gate_auto_close_ms` | Integer | 1000..30000 | 4000 |
| `max_pump_run_ms` | Integer | 2000..60000 | 15000 |
| `pump_cooldown_ms` | Integer | 1000..60000 | 10000 |
| `safety_pump_on_fire` | Boolean | | false |
| `auto_open_gate_on_emergency` | Boolean | | true |
| `manual_pump_timeout_ms` | Integer | 2000..120000 | 30000 |
| `telemetry_interval_ms` | Integer | 2000..60000 | 3000 |

- Giá trị ngoài miền bị **giới hạn (clamp)**, không bị từ chối. Đặt `soil_low` ≥ `soil_high`−5 thì giá trị còn lại tự dịch.
- Khi bạn sửa Shared Attribute, ThingsBoard đẩy ngay xuống thiết bị (log `Shared attributes (cap nhat)`).
- Khi thiết bị vừa kết nối (hoặc kết nối lại), nó gửi `attributes/request` để kéo toàn bộ cấu hình.
  **Cơ chế shadow:** thiết bị nhớ giá trị Cloud đã thấy lần trước. Nếu giá trị trên Cloud **không đổi** kể từ lần đó, thiết bị **giữ
  thay đổi local** (vd bạn vừa `set soil_low 45` trên Serial hoặc bấm `setAutoMode` khi đang offline). Nếu Cloud **đã đổi** trong lúc
  thiết bị offline, giá trị Cloud được áp dụng.

### Rule Chain (chỉ cần khi cấu hình qua Rule Engine)
Sửa attribute trên giao diện/REST API thì ThingsBoard tự thông báo thiết bị. Nếu bạn ghi Shared Attributes bằng **Rule Chain**
(vd node *save attributes* trong Root Rule Chain), cần:
- Message có `msgType` phù hợp và `metadata.scope = "SHARED_SCOPE"`, `metadata.notifyDevice = "true"`.
- Trong node **save attributes**, bật tùy chọn **Force notification to the device** (tên có thể là *Send attributes updated notification*),
  nếu không thiết bị sẽ không nhận được cập nhật.
- Không cần sửa Rule Chain để xử lý `attributes/request` (`POST_ATTRIBUTES_REQUEST`) — ThingsBoard xử lý sẵn ở tầng transport.

## 4. RPC hai chiều (nút bấm trên Dashboard / Mobile App)

| Method | Params | Phản hồi |
|---|---|---|
| `getAutoMode` | `{}` | `true/false` |
| `setAutoMode` | `true/false` | `{"ok":true,"auto_mode":false}` |
| `getPumpState` | `{}` | `true/false` |
| `setPump` | `true/false` | `{"ok":true,"pump_state":true}` |
| `getGateState` | `{}` | `true` nếu đang mở |
| `setGate` | `"OPEN"`, `"CLOSE"`, `"PULSE"`, `true` (=PULSE), `false` (=CLOSE) | `{"ok":true,"gate_state":"OPEN"}` |
| `silenceAlarm` | số giây, `true` (=60 s), `false` (bật lại tiếng) | `{"ok":true,"silenced_s":60}` |
| `addCard` / `removeCard` | `"A3 4F 12 9B"` (chấp nhận cả `a34f129b`, `A3:4F:12:9B`) | `{"ok":true,"uid":"...","count":2}` |
| `listCards` | `{}` | `["A3 4F 12 9B", ...]` |
| `calibrateSoil` | `{"dry":3300,"wet":1400}` | `{"ok":true,"dry":3300,"wet":1400}` |
| `setConfig` | `{"soil_low":35,...}` (khóa bất kỳ ở mục 3) | `{"ok":true,...}` |
| `getConfig` | `{}` | toàn bộ cấu hình đang chạy |
| `clearFault` | `{}` | xóa `FAULT_LOCK` bơm |
| `getSystemState` | `{}` | snapshot trạng thái |

- Params cũng chấp nhận dạng `{"value": ...}` và chuỗi `"true"/"on"/"1"` (một số widget gửi kiểu này).
- Lỗi trả về `{"ok":false,"error":"..."}`: `EMERGENCY_ACTIVE` (đang khẩn cấp, lệnh bơm/đóng cổng bị chặn), `BAD_PARAM`, `BAD_UID`,
  `CARDS_FULL` (tối đa 10 thẻ), `NOT_FOUND`, `BAD_CALIB` (|dry−wet| < 200), `BUSY`, `UNKNOWN_METHOD`.

### Hành vi bơm thủ công (quan trọng — giải thích cho người dùng)
- **Chế độ MANUAL** (`auto_mode=false`): bơm chỉ chạy khi bấm `setPump(true)`, tự tắt sau `manual_pump_timeout_ms` (30 s) nếu quên tắt.
- **Chế độ AUTO + bấm `setPump(true)`**: lệnh tay **được ưu tiên** hơn AUTO (cờ manual override) cho tới khi: bấm tắt, hết 30 s, hoặc
  gửi lại `setAutoMode` (bật/tắt chế độ). Sau đó AUTO tiếp quản.
- **Chế độ AUTO + bấm `setPump(false)`** khi AUTO đang tưới: bơm tắt và nghỉ `pump_cooldown_ms`; nếu đất vẫn khô AUTO sẽ tưới lại.
  Muốn tắt hẳn → chuyển `auto_mode=false`.
- **Khi khẩn cấp (lửa/gas)**: mọi lệnh bơm tay và lệnh đóng cổng bị từ chối (`EMERGENCY_ACTIVE`).
- **FAULT_LOCK**: AUTO bơm 3 chu kỳ liên tiếp chạm `max_pump_run_ms` mà độ ẩm không tăng ≥ 3% (hết nước / cảm biến tuột khỏi đất)
  → khóa tưới tự động. Mở khóa bằng RPC `clearFault`, bật lại `auto_mode`, hoặc lệnh Serial `fault clear`.

## 5. Dashboard gợi ý

Tạo **Dashboards → + → Create new dashboard**, thêm widget, chọn datasource là thiết bị:

| Widget | Cấu hình |
|---|---|
| Thẻ giá trị / Gauge | `temperature`, `humidity`, `soil_moisture`, `gas_raw` |
| Time-series chart | `soil_moisture` + `pump_state`, `temperature` |
| Switch (Control widgets) "Chế độ tự động" | Lấy giá trị: RPC `getAutoMode`; đặt giá trị: RPC `setAutoMode` |
| Switch "Bơm" | RPC `getPumpState` / `setPump` |
| Switch "Cổng" | RPC `getGateState` / `setGate` (true = mở rồi tự đóng) |
| Nút "Tắt còi" | RPC `silenceAlarm`, params `60` |
| Bảng / thẻ trạng thái | `mode`, `pump_reason`, `gate_state`, `gate_reason`, `last_uid`, `last_uid_valid` |
| Alarms table | Hiển thị cảnh báo mục 6 |
| Shared attributes (Update attributes) | Chỉnh `soil_low`, `soil_high`, `temp_high`, `gas_threshold`, ... |

**ThingsBoard Mobile App**: đăng nhập cùng tài khoản; dashboard trên hiển thị trực tiếp trong app (RPC hoạt động như trên web).

## 6. Alarm Rules (Device Profile)

**Profiles → Device profiles →** profile của thiết bị → tab **Alarm rules → Add alarm rule**:

| Alarm type | Mức | Điều kiện tạo | Điều kiện xóa |
|---|---|---|---|
| `Fire` | Critical | `flame_detected` = true | `flame_detected` = false |
| `Gas leak` | Critical | `gas_detected` = true | `gas_detected` = false |
| `Unauthorized card` | Warning | `gate_reason` = `RFID_DENY` | `gate_reason` ≠ `RFID_DENY` |
| `Pump fault` | Major | `pump_reason` = `FAULT_LOCK` | `pump_reason` ≠ `FAULT_LOCK` |
| `Sensor fault` | Minor | `sensor_fault_dht` = true **OR** `sensor_fault_soil` = true | cả hai = false |
| `Device offline` (tùy chọn) | Major | Dùng *Inactivity timeout* của thiết bị | |

`gate_reason = RFID_DENY` được giữ `gate_auto_close_ms` (4 s) nên luôn có ít nhất 1 bản tin chứa giá trị này.
Bật thông báo đẩy về điện thoại trong **Notification center → Rules** (chọn trigger *Alarm*).

## 7. Lưu ý gói miễn phí

Gói miễn phí ThingsBoard Cloud giới hạn số message / data point. Mặc định firmware gửi 3 s/lần, gần 29.000 bản tin/ngày (≈ 20 key/bản tin).
Có thể tăng `telemetry_interval_ms` lên 10000–30000 để tiết kiệm; sự kiện quan trọng vẫn được gửi ngay.

## 8. Kết nối mã hóa (TLS)

- Mặc định bật. `secrets.h` cũ còn ghi `TB_PORT 1883` vẫn dùng được, code tự chuyển sang cổng 8883.
- Kết nối thành công, Serial in: `Da ket noi ThingsBoard ... - DA MA HOA TLS`.
- Lỗi chứng chỉ hoặc mạng chặn cổng 8883: Serial in `[TLS] Loi: ...`. Thử mạng khác, ví dụ điểm phát Wi-Fi từ điện thoại (2.4 GHz).
- Dùng ThingsBoard tự cài hoặc cần dò lỗi: thêm `#define TB_USE_TLS 0` và để `TB_PORT 1883` trong `secrets.h`.
- Sau khi bật TLS lần đầu, nên đổi Access Token, vì token cũ từng được gửi không mã hóa.
