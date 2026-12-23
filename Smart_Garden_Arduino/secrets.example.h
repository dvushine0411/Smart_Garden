// =============================================================================
//  secrets.example.h — MẪU. Sao chép thành include/secrets.h rồi điền thông tin thật.
//  secrets.h đã nằm trong .gitignore, KHÔNG commit file đó.
// =============================================================================
#pragma once

#define WIFI_SSID        "YOUR_WIFI_SSID"
#define WIFI_PASSWORD    "YOUR_WIFI_PASSWORD"   // ESP32 chỉ hỗ trợ Wi-Fi 2.4 GHz

#define TB_SERVER        "thingsboard.cloud"
#define TB_PORT          8883   // MQTT qua TLS (đã mã hóa)
// #define TB_USE_TLS    0      // Bỏ // ở đầu dòng để TẮT mã hóa (chỉ khi dò lỗi hoặc dùng ThingsBoard tự cài, cổng 1883)
#define TB_ACCESS_TOKEN  "YOUR_DEVICE_ACCESS_TOKEN"  // Devices -> chọn thiết bị -> Copy access token
