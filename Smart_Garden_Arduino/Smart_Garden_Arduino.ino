// =============================================================================
//  Smart_Garden_Arduino — Bản chạy trực tiếp trên Arduino IDE
//
//  Cài đủ 5 thư viện trong Library Manager (Sketch -> Include Library -> Manage Libraries):
//    1. PubSubClient         (by Nick O'Leary)
//    2. ArduinoJson          (by Benoit Blanchon — bản 7.x)
//    3. DHT sensor library   (by Adafruit, kèm Adafruit Unified Sensor)
//    4. MFRC522              (by GithubCommunity / Miguel Balboa)
//    5. ESP32Servo           (by Kevin Harrington)
//
//  Cấu hình Wi-Fi & ThingsBoard: mở tab "secrets.h" bên trên và điền thông tin của bạn.
//  Cấu hình chân GPIO & thông số: mở tab "config.h".
//  Hàm setup() và loop() chính nằm ở tab "app_main.cpp".
// =============================================================================

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <SPI.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include <MFRC522.h>
#include <ESP32Servo.h>
#include "config.h"
