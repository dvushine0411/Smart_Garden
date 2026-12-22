# TESTING.md — Hướng dẫn kiểm thử Smart Garden STEM

Gồm 2 phần:
- **A. Kiểm thử giả lập trên máy tính** (không cần phần cứng) — đã chạy đạt toàn bộ trước khi giao code.
- **B. Kiểm thử trên phần cứng thật** — làm lần lượt từng giai đoạn, **lắp đến đâu test đến đó**.

---

## A. Kiểm thử giả lập trên máy tính (Linux / WSL)

```bash
pio pkg install -e esp32dev            # tải thư viện (ArduinoJson, PubSubClient...) một lần
make -C test/host unit                 # 50 unit test: FSM, cấu hình, thẻ, JSON ThingsBoard (kèm ASan/UBSan)
make -C test/host sim                  # build NGUYÊN firmware chạy trên Linux (shim Arduino + FreeRTOS)
pip install paho-mqtt                  # cần Docker đang chạy (Mosquitto đóng vai MQTT broker)
python3 test/host/scenarios.py --sim test/host/build/sim     # 17 kịch bản tích hợp
make -C test/host sim-tsan && python3 test/host/scenarios.py --sim test/host/build/sim-tsan --scale 2   # dò data race
```

Bản giả lập chạy đúng mã `src/*.cpp` sẽ nạp vào ESP32; chỉ thay phần cứng bằng mô hình ảo (relay, servo, còi, DHT, ADC, RC522,
Wi-Fi, NVS lưu ra file) và có Task Watchdog thật (task treo → test fail). Chạy tay để "chơi" với hệ thống:

```bash
cd test/host && SIM_TIME_SCALE=1 ./build/sim
status                 # lệnh Serial như trên ESP32
@hw soil_raw 3000      # đất khô -> thấy "BOM BAT (AUTO_SOIL)" và "@hw pin 26=0" (relay kích mức thấp)
@hw card A3 4F 12 9B   # quẹt thẻ -> "@hw servo 10..90" rồi tự đóng
@hw flame 1            # cháy -> KHAN CAP, còi hú (pin 25 bật/tắt liên tục)
@hw quit
```

---

## B. Kiểm thử trên phần cứng thật

### Chuẩn bị chung
- Nạp code: mở thư mục dự án bằng **VS Code + PlatformIO** (trên Windows dễ nhất, vì WSL không thấy cổng USB nếu chưa cài `usbipd`).
  - Nạp: `pio run -e esp32dev -t upload` (hoặc nút → Upload). Không nạp được → giữ nút **BOOT** khi thấy `Connecting....`.
  - Xem log: `pio device monitor` (115200, đã bật echo để thấy lệnh mình gõ).
- Gõ `help` để xem danh sách lệnh, `status` để xem toàn bộ trạng thái bất cứ lúc nào.
- Lệnh `sim ...` giúp giả lập cảm biến **chưa lắp** (vd `sim soil 20`). Khi đang giả lập, `status` hiện `[DANG GIA LAP CAM BIEN]`
  và telemetry có `sim_active: true`. Gõ `sim off` khi xong.

### Giai đoạn 0 — Chỉ có board ESP32 (làm được NGAY bây giờ)

| # | Thao tác | Kết quả mong đợi |
|---|---|---|
| 0.1 | Nạp env **`esp32dev_bare`** (tắt MQ-2/lửa vì chân hở dễ báo giả; Cloud tự tắt nếu `secrets.h` chưa điền), mở monitor | `[BOOT] === Smart Garden STEM FW 1.2.0 ...`, `Whitelist trong -> nap 1 the mac dinh`, bảng lệnh `help` |
| 0.2 | Đợi 10 s | Không reset lặp lại. `[RFID] Khong tim thay RC522` là bình thường (chưa lắp) |
| 0.3 | `status` | Đất thường báo `LOI CAM BIEN` (chân 34 hở — đúng, vì chưa lắp) và `Bom: TAT (FAULT_LOCK)`; DHT báo `LOI` sau ~7,5 s |
| 0.4 | `sim soil 20` rồi đợi 2 s | `[ENG] BOM BAT (AUTO_SOIL), dat=20%`. Đo GPIO 26 = **0 V** (relay kích mức thấp) |
| 0.5 | `sim soil 70` | `BOM TAT (IDLE)`, GPIO 26 = 3,3 V |
| 0.6 | `sim card A3 4F 12 9B` | `RFID HOP LE`, `CONG MO (RFID_ALLOW...)`, 4 s sau `CONG DONG (IDLE)` |
| 0.7 | `sim card 11 22 33 44` rồi `card add-last` rồi `sim card 11223344` | Lần 1 `TU CHOI`; sau khi thêm thì `HOP LE` |
| 0.8 | `sim flame 1` | `!!! KHAN CAP: LUA`, `CONG MO (EMERGENCY)`; `pump on` bị từ chối `LOI: EMERGENCY_ACTIVE` |
| 0.9 | `alarm mute 10`, rồi `sim flame off` | `Tat tieng coi 10 s`; ~3 s sau `Het khan cap`, cổng đóng sau 4 s |
| 0.10 | `set soil_low 30`, nhấn nút **EN** (reset), `config` | `soil_low = 30` vẫn còn (đã lưu NVS) |
| 0.11 | Điền `include/secrets.h`, nạp lại env `esp32dev_bare` | `[WIFI] Da ket noi, IP=...`, `[MQTT] Da ket noi ThingsBoard`. Trên ThingsBoard có Latest telemetry |
| 0.12 | Trên ThingsBoard gửi RPC / bấm widget `setPump true` (cần `sim soil` để AUTO không can thiệp, hoặc `auto off`) | Serial: `BOM BAT (MANUAL)`; dashboard `pump_state = true` |
| 0.13 | Rút router Wi-Fi 1 phút, trong lúc đó `sim soil 20` | Log `Mat ket noi Wi-Fi - he thong van chay offline`, bơm vẫn bật; cắm lại → tự kết nối, telemetry cập nhật |

> Hết giai đoạn 0 bạn đã kiểm chứng toàn bộ logic + Cloud trên ESP32 thật. `sim off` trước khi sang giai đoạn sau.
> Từ giai đoạn 1 nạp env **`esp32dev`** (đầy đủ). Chưa lắp MQ-2 hoặc cảm biến lửa thì đặt `ENABLE_GAS_SENSOR 0` /
> `ENABLE_FLAME_SENSOR 0` trong `include/config.h` cho tới khi lắp.

### Giai đoạn 1 — Nguồn
1. Cấp nguồn 5V ngoài (chưa nối tải), đo VIN ≈ 5 V, chân 3V3 ≈ 3,3 V.
2. Nối servo + relay + bơm. Chạy `gate open` / `gate close` và `pump on` / `pump off` nhiều lần liên tiếp.
   **Đạt:** ESP32 không reset. Nếu thấy `Brownout detector was triggered` → thêm tụ 470–1000 µF, dùng nguồn khỏe hơn, dây ngắn/to hơn.

### Giai đoạn 2 — Từng module (lắp module nào, test module đó)

**Relay + bơm (GPIO 26)**
- `auto off` → `pump on`: nghe "tạch", bơm chạy. `pump off`: bơm dừng. Không tắt được → xem `docs/WIRING.md` mục 4 (vấn đề 3,3 V với relay 5V).
- `pump on` rồi để yên: bơm tự tắt sau **30 s** (`Bom thu cong het thoi gian an toan`).
- Nhấn EN (reset) khi bơm đang chạy: bơm phải **tắt ngay** và không "tạch" lại lúc khởi động.

**Servo cổng (GPIO 13)**
- `gate open` (quay mượt ~0,5 s tới 90°), `gate close`, `gate pulse` (mở rồi tự đóng sau 4 s).
- Góc sai chiều / chưa đủ: sửa `SERVO_ANGLE_OPEN`, `SERVO_ANGLE_CLOSED` trong `include/config.h`.
- Servo rung/kêu "è è" khi đứng yên: đặt `SERVO_DETACH_WHEN_IDLE 1`.

**Còi (GPIO 25)**: quẹt thẻ hợp lệ = 1 bíp, thẻ lạ = 3 bíp, thêm thẻ = 2 bíp, khẩn cấp = hú liên tục.
Còi kêu liên tục ngay khi cấp điện → module kích mức thấp: đặt `BUZZER_ACTIVE_LOW 1`.

**DHT22 (GPIO 4)**: `status` → `DHT: 27.5 C, 65.0 %`. Hà hơi vào cảm biến, sau ≤ 2,5 s độ ẩm tăng.
`DHT: LOI` → kiểm tra dây DATA/nguồn, trở kéo lên 10 kΩ, và `DHT_TYPE` (DHT11 hay DHT22) trong `config.h`.

**Cảm biến đất (GPIO 34) — hiệu chuẩn bắt buộc**
1. Để cảm biến **ngoài không khí, khô**, đợi 3 s → `calib dry` (log `Do duoc raw=3xxx -> luu soil_adc_dry`).
2. Nhúng cảm biến vào **cốc nước** tới vạch giới hạn → đợi 3 s → `calib wet` (raw ~1200–1600).
3. `status` → ngoài không khí ≈ 0%, trong nước ≈ 100%. Cắm vào chậu đất ẩm vừa: 40–70%.
- `LOI: BAD_CALIB` = khô và ướt chênh < 200 → cảm biến chưa nối đúng.
- `LOI CAM BIEN` khi đã lắp → dây AOUT lỏng (số đọc nhảy lung tung) hoặc chạm GND/3V3.

**Cảm biến lửa (GPIO 33)**: bật lửa bật lửa cách 20–40 cm → LED trên module sáng, sau ~150 ms log `KHAN CAP: LUA`.
Chỉnh biến trở trên module sao cho đèn phòng/ánh nắng **không** làm LED sáng (cảm biến IR rất nhạy với nắng).

**MQ-2 (GPIO 35 qua cầu chia áp)**
1. Lần đầu dùng: cấp điện cho MQ-2 **ít nhất 10–30 phút** (tốt nhất vài giờ) để cuộn đốt ổn định.
2. Sau 20 s khởi động (`gas_warmup` = false), `status` ghi lại `gas_raw` trong **không khí sạch** (vd 300–700).
3. Xịt gas bật lửa (KHÔNG đánh lửa) gần cảm biến → ghi `gas_raw` đỉnh (vd 1500–3000).
4. Đặt ngưỡng khoảng giữa, vd `set gas_threshold 1200` (hoặc Shared Attribute trên Cloud).
5. Xịt lại → `KHAN CAP: GAS`, cổng mở, **bơm KHÔNG chạy**. Khi `gas_raw` < ngưỡng − 100 liên tục 3 s → `Het khan cap`.

**RC522 (SPI)**: log khởi động `RC522 san sang (VersionReg=0x92)` (bản clone có thể là 0x88/0xB2/0x12 — vẫn dùng được).
Quẹt thẻ lạ → log `RFID TU CHOI: XX XX XX XX` → gõ `card add-last` để đăng ký → quẹt lại → mở cổng.
Để thẻ nằm yên trên đầu đọc: chỉ mở cổng **1 lần**. Rút dây SDA trong lúc chạy: ≤ 10 s sau log `RC522 khong phan hoi -> khoi tao lai`,
cắm lại tự hoạt động. `Khong tim thay RC522` → kiểm tra 3V3, thứ tự dây SPI, chân RST = GPIO 27.

### Giai đoạn 3 — Tích hợp logic tự động (đủ phần cứng)

| # | Kịch bản | Đạt khi |
|---|---|---|
| 3.1 | Đất khô (< `soil_low`, mặc định 40%) | Bơm bật `AUTO_SOIL`, tắt khi ≥ `soil_high` (65%). Ở giữa 40–65% bơm **vẫn chạy** (trễ hysteresis) |
| 3.2 | Đất vẫn khô sau khi bơm 15 s | Bơm nghỉ `COOLDOWN` 10 s rồi bơm tiếp |
| 3.3 | Nhấc cảm biến đất ra khỏi chậu để trong không khí khi đang tưới | Sau 3 chu kỳ (~75 s) log `FAULT_LOCK`, bơm dừng hẳn. `fault clear` hoặc `auto on` để mở khóa |
| 3.4 | Dùng máy sấy thổi nóng DHT > 35 °C, đất 45% | Bơm bật `AUTO_TEMP` (vì đất < ngưỡng giữa 52%); đất 60% thì KHÔNG bơm |
| 3.5 | Lửa + `set safety_pump_on_fire true` | Bơm `FIRE_SAFETY` chạy ngay (kể cả vừa tưới xong), tối đa 15 s/đợt |
| 3.6 | Gas + `safety_pump_on_fire true` | Cổng mở, còi hú, **bơm không chạy** |
| 3.7 | Khẩn cấp + bấm `setPump`/`setGate CLOSE` trên app | Trả `EMERGENCY_ACTIVE`, trạng thái không đổi |
| 3.8 | Rút cảm biến đất khi đang tưới | ≤ 4 s: `sensor_fault_soil`, bơm dừng (`FAULT_LOCK`) |

### Giai đoạn 4 — ThingsBoard Cloud & app (xem `docs/THINGSBOARD_SETUP.md`)

| # | Kiểm tra | Đạt khi |
|---|---|---|
| 4.1 | Latest telemetry | Cập nhật mỗi 3 s; quẹt thẻ/bật bơm hiện **ngay** (< 1 s) |
| 4.2 | Switch AUTO / Bơm / Cổng trên dashboard và Mobile App | Đổi trạng thái, Serial có log tương ứng; switch hiển thị đúng sau khi tải lại trang |
| 4.3 | Đổi Shared Attribute `soil_low` = 30 | Serial `Shared attributes (cap nhat)`; client attribute `active_soil_low` = 30 |
| 4.4 | Tắt router 2 phút, trong lúc đó sửa `soil_high` trên Cloud và gõ `set temp_high 30` trên Serial; bật router | Sau khi kết nối lại: `soil_high` = giá trị Cloud mới, `temp_high` giữ 30 (cơ chế shadow) |
| 4.5 | Alarm rules | Lửa/gas tạo alarm Critical; thẻ lạ tạo Warning; thông báo về điện thoại |
| 4.6 | RPC `addCard`, `listCards`, `removeCard`, `calibrateSoil` | Phản hồi `{"ok":true,...}` |

### Giai đoạn 5 — Chạy dài (nghiệm thu)
- Để hệ thống chạy liên tục ≥ 2 giờ (lý tưởng 24 h) có Wi-Fi. Thỉnh thoảng gõ `status`, xem dòng `He thong`:
  `heap` không giảm dần theo thời gian; `stack con` của mỗi task > 500 byte. Không có reset bất thường
  (nếu có, monitor in nguyên nhân + backtrace đã giải mã nhờ `esp32_exception_decoder`).
- Task Watchdog 10 s: nếu Task_Safety/Task_Env treo, chip tự reset và relay về TẮT.

### Bảng xử lý sự cố nhanh

| Hiện tượng | Nguyên nhân thường gặp |
|---|---|
| Reset liên tục khi bơm/servo chạy | Sụt áp: thêm tụ, nguồn ≥ 2 A, GND chung chắc chắn |
| Bơm không tắt | Relay opto 5V + tín hiệu 3,3 V (WIRING mục 4) |
| `[MQTT] That bai (state=-2)` | Không tới được server: Wi-Fi không có Internet / DNS |
| `[MQTT] That bai (state=5)` | Sai Access Token |
| Wi-Fi không kết nối | Mạng 5 GHz, sai mật khẩu, router chặn thiết bị lạ |
| Gas báo động ngay khi bật | MQ-2 chưa làm nóng đủ / ngưỡng quá thấp — hiệu chuẩn lại |
| Lửa báo động giả | Ánh nắng / đèn sợi đốt — vặn biến trở, che chắn cảm biến |
| Độ ẩm đất "nhảy" hoặc LOI CAM BIEN | Dây AOUT lỏng, chưa hiệu chuẩn, cảm biến cắm quá nông |
