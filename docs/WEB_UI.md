# WEB_UI.md — Giao diện web đăng nhập & điều khiển

Thư mục `web/` là trang web tĩnh (HTML/CSS/JS thuần), không cần build. Trình duyệt gọi thẳng ThingsBoard:

```
Trình duyệt (web/) ──REST + WebSocket──► ThingsBoard ──MQTT──► ESP32
```

## Chạy

```bash
cd web
python3 -m http.server 8000
```
Mở `http://localhost:8000`. Xem từ điện thoại cùng Wi-Fi: `http://<IP máy tính>:8000`
(chạy trong WSL thì điện thoại thường không vào được; hãy chạy lệnh trên bằng Python của Windows).

## Đăng nhập

- Dùng **email + mật khẩu tài khoản ThingsBoard** (không phải Access Token của thiết bị).
- Tài khoản tạo bằng "Đăng nhập với Google/GitHub" không có mật khẩu: đặt mật khẩu trên ThingsBoard, hoặc tạo user Customer như dưới.
- Mục **Máy chủ**: mặc định `https://thingsboard.cloud`; phải cùng máy chủ với `TB_SERVER` trong `include/secrets.h`.
- Trang mở bằng `https://` không gọi được ThingsBoard tự cài chạy `http://` (trình duyệt chặn).

**Cho người khác dùng:** tạo **Customer** trên ThingsBoard → thêm user → gán thiết bị cho Customer đó.
User này chỉ thấy thiết bị được gán, nhưng vẫn điều khiển và sửa được cấu hình thiết bị.

## Bảo mật

- Mật khẩu chỉ gửi tới máy chủ ThingsBoard đã nhập, không được lưu. Trình duyệt chỉ lưu token phiên.
- Máy dùng chung: bỏ chọn "Ghi nhớ đăng nhập" và bấm Đăng xuất khi xong.
