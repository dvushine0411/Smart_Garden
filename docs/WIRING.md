# WIRING.md — Sơ đồ nối dây Smart Garden STEM (ESP32 Dev Module)

> Áp dụng cho **ESP32 Dev Module** (board `esp32dev`, bản 30 chân hoặc 38 chân DevKitC).
> Mọi GPIO dưới đây đều có trên cả 2 bản. Bản 38 chân có thêm các chân **GPIO 6–11 (SD0–SD3, CMD, CLK)**:
> **TUYỆT ĐỐI KHÔNG nối gì vào đó** (chúng nối với flash, chạm vào sẽ treo/không boot).

## 1. Phân nguồn

```
 Nguồn 5V ≥ 2A (sạc dự phòng 5V-2A / 18650 + boost 5V-2A)
   │
   ├──► 5V ─┬─► VIN (5V) của ESP32  (hoặc cấp ESP32 bằng cáp USB riêng khi nạp code)
   │        ├─► VCC module Relay (cuộn relay)
   │        ├─► Dây đỏ Servo MG90S
   │        ├─► VCC MQ-2 (cuộn đốt ~150 mA)
   │        └─► Bơm chìm 5V (qua tiếp điểm relay, xem mục 4)
   │
   └──► GND ── NỐI CHUNG với GND ESP32 và GND mọi module (BẮT BUỘC)

 3V3 của ESP32 ─► DHT22, cảm biến đất điện dung, cảm biến lửa, RC522, (OLED)
```

- **Tụ lọc:** gắn 1 tụ hóa **470–1000 µF / 10 V** giữa 5V–GND gần servo và bơm. Servo + bơm khởi động cùng lúc gây sụt áp → ESP32 reset ("Brownout detector was triggered"). Firmware đã cho servo quay từng bước 10°/50 ms để giảm dòng đỉnh, nhưng tụ vẫn rất nên có.
- **Không cấp servo/bơm từ chân 3V3 hay 5V của ESP32 khi chạy bằng USB máy tính** (cổng USB chỉ ~500 mA).
- Khi cắm USB để nạp code trong lúc nguồn 5V ngoài vẫn đang cấp vào VIN: nối chung GND là đủ, KHÔNG nối 5V USB với 5V ngoài bằng dây khác.

## 2. Bảng nối dây

| Module | Chân module | Nối tới ESP32 | Nguồn module | Ghi chú |
|---|---|---|---|---|
| DHT22 (hoặc DHT11) | DATA | **GPIO 4** | 3V3 | Module 3 chân đã có trở kéo lên. Cảm biến trần 4 chân: thêm 10 kΩ DATA→3V3 |
| Độ ẩm đất điện dung v1.2/v2.0 | AOUT | **GPIO 34** | 3V3 | Chân chỉ-vào (input-only), ADC1 |
| MQ-2 | AOUT | **GPIO 35 qua cầu chia áp** | 5V | Xem mục 3 — KHÔNG nối thẳng |
| MQ-2 (tùy chọn, chế độ số) | DOUT | GPIO 32 qua cầu chia áp | 5V | Chỉ khi `MQ2_USE_ANALOG=0` |
| Cảm biến lửa IR | DOUT | **GPIO 33** | **3V3** | Cấp 3V3 để DOUT không vượt 3,3 V. Mức LOW = có lửa |
| RC522 | SDA (SS) | **GPIO 5** | **3V3 — không bao giờ 5V** | |
| RC522 | SCK | **GPIO 18** | | |
| RC522 | MOSI | **GPIO 23** | | |
| RC522 | MISO | **GPIO 19** | | |
| RC522 | RST | **GPIO 27** | | IRQ để trống |
| Relay bơm (IN1) | IN | **GPIO 26** | xem mục 4 | Kích mức thấp (`RELAY_ACTIVE_LOW=1`) |
| Servo MG90S | Cam (tín hiệu) | **GPIO 13** | 5V ngoài | Nâu=GND, Đỏ=5V |
| Còi chủ động (active buzzer) | I/O hoặc (+) | **GPIO 25** | 3V3/5V | Xem mục 5 |
| OLED SSD1306 (tùy chọn) | SDA / SCL | GPIO 21 / 22 | 3V3 | Bật bằng env `esp32dev_oled` |

**Vì sao chọn các chân này:** không dùng chân strapping 0/2/12/15 (làm hỏng quá trình boot), giữ GPIO 1/3 cho Serial,
analog chỉ dùng **ADC1** (GPIO 32–39) vì ADC2 không đọc được khi bật Wi-Fi. GPIO 5 cũng là chân strapping
nhưng chỉ cần mức cao lúc boot — chân SDA của RC522 là đầu vào nên không kéo nó xuống, an toàn.

## 3. Cầu chia áp MQ-2 (bắt buộc)

Module MQ-2 cấp 5V xuất AOUT tới gần 5V khi gas đậm → phá chân ESP32 (tối đa 3,6 V). Dùng cầu chia áp:

```
 MQ-2 AOUT ──[ R1 = 10 kΩ ]──┬──► GPIO 35
                             │
                         [ R2 = 18 kΩ ]
                             │
                            GND
 Vmax = 5 V × 18 / (10 + 18) = 3,21 V  (an toàn)
```

- Phương án thay thế trong ARCHITECTURE: 1 kΩ + 2 kΩ → 3,33 V (vẫn dùng được nhưng sát giới hạn hơn). Khuyến nghị 10k/18k (hoặc 10k/20k → 3,33 V; 22k/33k → 3,0 V).
- Vì đã chia áp, `gas_raw` thấp hơn số đọc trực tiếp. Hiệu chuẩn ngưỡng theo mục "MQ-2" trong `docs/TESTING.md`.
- Nếu dùng DOUT (chế độ số) thì DOUT cũng là mức 5V → cũng phải chia áp như trên.

## 4. Relay & bơm

```
 Nguồn 5V(+) ──► COM (relay)        NO (relay) ──► Bơm (+)
                                    Bơm (−) ─────► GND
```
- Dùng tiếp điểm **NO** (thường hở): khi ESP32 reset/mất điện, bơm luôn TẮT.
- Firmware ghi mức TẮT lên GPIO 26 **trước** khi bật chế độ OUTPUT → relay không "tạch" lúc khởi động.

**Lưu ý quan trọng với module relay 5V có optocoupler (loại phổ biến, kích mức thấp):**
chân IN được kéo lên VCC = 5V; mức HIGH của ESP32 chỉ 3,3 V nên với một số module **relay không nhả** (bơm không tắt).
Cách xử lý (chọn 1):
1. Module có jumper **JD-VCC**: bỏ jumper, nối **VCC = 3V3** (ESP32), **JD-VCC = 5V**, GND chung. Đây là cách tốt nhất (cách ly thật).
2. Dùng module relay có ghi "3.3V trigger" / "High/Low level trigger" chỉnh được.
3. Dùng module transistor kích mức cao → đặt `RELAY_ACTIVE_LOW 0` trong `include/config.h`.

Kiểm tra: gõ `pump on` / `pump off` trên Serial, nghe tiếng "tạch" cả hai chiều và đo áp ra bơm.

## 5. Còi

- **Module còi 3 chân (VCC/GND/I/O)** có transistor: nối I/O → GPIO 25. Nếu module ghi "Low Level Trigger" (kêu khi I/O = LOW) → đặt `BUZZER_ACTIVE_LOW 1`.
- **Còi chủ động 2 chân trần**: dòng ~25–30 mA, không nên nối thẳng GPIO. Dùng transistor NPN (S8050/2N2222): GPIO 25 → 1 kΩ → Base; Emitter → GND; Collector → (−) còi; (+) còi → 5V.
- Firmware dùng `digitalWrite` + `millis()`, không dùng `tone()` (tránh tranh timer LEDC với ESP32Servo).

## 6. Checklist trước khi cấp điện lần đầu

- [ ] Đo bằng đồng hồ: không chập 5V–GND, 3V3–GND.
- [ ] RC522 đang ở **3V3**, cảm biến lửa ở **3V3**.
- [ ] MQ-2 AOUT đi qua cầu chia áp, đo điểm giữa < 3,3 V khi thổi gas bật lửa (chưa đánh lửa) vào.
- [ ] GND nguồn ngoài nối với GND ESP32.
- [ ] Không có dây nào trên GPIO 6–11, 0, 2, 12, 15.
- [ ] Bơm đặt trong khay nước (bơm chìm chạy khô sẽ hỏng) — firmware có `FAULT_LOCK` khi nghi chạy khô nhưng đừng dựa vào nó.
