#include "mqtt_manager.h"
#include "app_state.h"
#include "cloud_protocol.h"
#include "config_rules.h"
#include <WiFi.h>
#include <PubSubClient.h>
#include <string.h>
#include <stdlib.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#warning "Chua co include/secrets.h -> dung secrets.example.h (hay sao chep va dien thong tin that)"
#include "secrets.example.h"
#endif

#ifndef TB_USE_TLS
#define TB_USE_TLS 1
#endif
#if TB_USE_TLS
#include <WiFiClientSecure.h>
#include "tb_root_ca.h"
#endif

#ifndef BOARD_NAME
#define BOARD_NAME "esp32dev"
#endif

namespace cloud {

namespace {

constexpr const char* TOPIC_TELEMETRY = "v1/devices/me/telemetry";
constexpr const char* TOPIC_ATTR = "v1/devices/me/attributes";
constexpr const char* TOPIC_ATTR_REQ_PREFIX = "v1/devices/me/attributes/request/";
constexpr const char* TOPIC_ATTR_RESP_PREFIX = "v1/devices/me/attributes/response/";
constexpr const char* TOPIC_RPC_REQ_PREFIX = "v1/devices/me/rpc/request/";
constexpr const char* TOPIC_RPC_RESP_PREFIX = "v1/devices/me/rpc/response/";

#if TB_USE_TLS
WiFiClientSecure net;
// secrets.h cũ còn ghi 1883 (cổng không mã hóa) thì tự chuyển sang cổng TLS
constexpr uint16_t MQTT_PORT = (TB_PORT == 1883) ? TB_TLS_PORT : TB_PORT;
#else
WiFiClient net;
constexpr uint16_t MQTT_PORT = TB_PORT;
#endif
PubSubClient mqtt(net);
char clientId[32];
char macStr[18];
char pubBuf[MQTT_MAX_PAYLOAD];

bool wifiUp = false;
bool mqttUp = false;
uint32_t lastWifiBeginMs = 0;
uint32_t lastMqttTryMs = 0;
uint32_t lastTelemetryMs = 0;
uint32_t lastAttrPubMs = 0;
uint32_t lastAccessPubMs = 0;
uint32_t publishedCfgSeq = 0xFFFFFFFF;
uint32_t attrReqId = 0;

bool startsWith(const char* s, const char* prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

uint32_t uptimeS() { return millis() / 1000; }

bool publish(const char* topic, const char* payload, size_t len) {
  if (!mqtt.connected()) return false;
  return mqtt.publish(topic, (const uint8_t*)payload, (unsigned int)len, false);
}

void publishRpcResponse(int32_t id, const char* payload, size_t len) {
  char topic[64];
  snprintf(topic, sizeof(topic), "%s%ld", TOPIC_RPC_RESP_PREFIX, (long)id);
  if (len == 0) {
    static const char kErr[] = "{\"ok\":false,\"error\":\"RESPONSE_TOO_BIG\"}";
    publish(topic, kErr, sizeof(kErr) - 1);
    return;
  }
  publish(topic, payload, len);
}

// ---- RPC: getter trả lời ngay, setter đẩy vào controlQueue, kết quả trả qua resultQueue ----
void handleRpc(int32_t id, const uint8_t* payload, unsigned int len) {
  cloudproto::RpcDecision dec;
  cloudproto::decodeRpc((const char*)payload, len, id, dec);
  // Từ đây không dùng payload nữa (buffer của PubSubClient sẽ bị publish dùng lại)
  size_t n = 0;
  switch (dec.kind) {
    case cloudproto::RpcKind::GETTER: {
      SharedData snap;
      snapshot(snap);
      n = cloudproto::buildGetterResponse(dec.getter, snap, uptimeS(), pubBuf, sizeof(pubBuf));
      publishRpcResponse(id, pubBuf, n);
      break;
    }
    case cloudproto::RpcKind::COMMAND:
      if (!sendCommand(dec.cmd, 50)) {
        n = cloudproto::buildError(ErrCode::BUSY, pubBuf, sizeof(pubBuf));
        publishRpcResponse(id, pubBuf, n);
      }
      break;
    case cloudproto::RpcKind::ERROR:
      logf("MQTT", "RPC id=%ld bi tu choi: %s", (long)id, errName(dec.err));
      n = cloudproto::buildError(dec.err, pubBuf, sizeof(pubBuf));
      publishRpcResponse(id, pubBuf, n);
      break;
  }
}

void handleAttributes(const uint8_t* payload, unsigned int len, bool isResponse) {
  ConfigShadow shadow;
  {
    StateLock lock;
    shadow = g_data.shadow;
  }
  ControlCommand cmd;
  cloudproto::makeCommand(cmd, CmdType::SET_CONFIG, CmdSource::CLOUD);
  if (cloudproto::decodeSharedAttributes((const char*)payload, len, isResponse, shadow, cmd.patch)) {
    logf("MQTT", "Shared attributes %s: mask=0x%04X", isResponse ? "(dong bo)" : "(cap nhat)", cmd.patch.mask);
    if (!sendCommand(cmd, 100)) logf("MQTT", "controlQueue day - bo qua attributes");
  } else if (isResponse) {
    logf("MQTT", "Dong bo attributes: khong co thay doi moi tu Cloud");
  }
}

void onMessage(char* topic, uint8_t* payload, unsigned int len) {
  if (startsWith(topic, TOPIC_RPC_REQ_PREFIX)) {
    handleRpc(atol(topic + strlen(TOPIC_RPC_REQ_PREFIX)), payload, len);
  } else if (startsWith(topic, TOPIC_ATTR_RESP_PREFIX)) {
    handleAttributes(payload, len, true);
  } else if (strcmp(topic, TOPIC_ATTR) == 0) {
    handleAttributes(payload, len, false);
  }
}

void setLinkState(bool wifi, bool mq, int32_t rssi) {
  StateLock lock;
  g_data.st.wifiConnected = wifi;
  g_data.st.mqttConnected = mq;
  g_data.st.rssi = rssi;
}

void publishClientAttributes(uint32_t now) {
  SharedData snap;
  snapshot(snap);
  cloudproto::DeviceInfo info;
  memset(&info, 0, sizeof(info));
  info.fwVersion = FW_VERSION;
  info.board = BOARD_NAME;
  strncpy(info.mac, macStr, sizeof(info.mac) - 1);
  IPAddress ip = WiFi.localIP();
  snprintf(info.ip, sizeof(info.ip), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
  info.freeHeap = ESP.getFreeHeap();
  info.rssi = WiFi.RSSI();
  const size_t n = cloudproto::buildClientAttributes(snap, info, pubBuf, sizeof(pubBuf));
  if (n && publish(TOPIC_ATTR, pubBuf, n)) {
    publishedCfgSeq = snap.configSeq;
    lastAttrPubMs = now;
  }
}

bool connectMqtt(uint32_t now) {
  lastMqttTryMs = now;
  logf("MQTT", "Ket noi %s:%u (%s) ...", TB_SERVER, (unsigned)MQTT_PORT, TB_USE_TLS ? "TLS" : "KHONG MA HOA");
  // ThingsBoard: username = ACCESS_TOKEN, không mật khẩu
  if (!mqtt.connect(clientId, TB_ACCESS_TOKEN, nullptr)) {
    logf("MQTT", "That bai (state=%d) - thu lai sau %d s", mqtt.state(), MQTT_RETRY_MS / 1000);
#if TB_USE_TLS
    char err[100] = "";
    if (net.lastError(err, sizeof(err)) != 0) logf("TLS", "Loi: %s", err);
    net.stop();   // giải phóng bộ nhớ TLS trước lần thử sau
#endif
    return false;
  }
  mqtt.subscribe("v1/devices/me/rpc/request/+", 1);
  mqtt.subscribe(TOPIC_ATTR, 1);
  mqtt.subscribe("v1/devices/me/attributes/response/+", 1);
  // Kéo toàn bộ cấu hình Shared Attributes mới nhất
  char topic[64];
  snprintf(topic, sizeof(topic), "%s%lu", TOPIC_ATTR_REQ_PREFIX, (unsigned long)++attrReqId);
  const size_t n = cloudproto::buildAttributeRequest(pubBuf, sizeof(pubBuf));
  publish(topic, pubBuf, n);
  publishClientAttributes(now);
  {
    StateLock lock;
    g_data.st.telemetryDirty = true;
  }
  logf("MQTT", "Da ket noi ThingsBoard (clientId=%s)%s", clientId, TB_USE_TLS ? " - DA MA HOA TLS" : " - KHONG MA HOA");
  return true;
}

void ensureWifi(uint32_t now) {
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiUp) {
      wifiUp = true;
      setLinkState(true, false, WiFi.RSSI());   // cập nhật ngay (connect MQTT có thể chặn vài giây)
      IPAddress ip = WiFi.localIP();
      logf("WIFI", "Da ket noi, IP=%u.%u.%u.%u RSSI=%d dBm", ip[0], ip[1], ip[2], ip[3], (int)WiFi.RSSI());
      lastMqttTryMs = now - MQTT_RETRY_MS;   // thử MQTT ngay
    }
    return;
  }
  if (wifiUp) {
    wifiUp = false;
    setLinkState(false, false, 0);
    logf("WIFI", "Mat ket noi Wi-Fi - he thong van chay offline");
  }
  // Wi-Fi stack tự reconnect; nếu quá lâu vẫn mất thì begin() lại
  if ((now - lastWifiBeginMs) >= WIFI_RETRY_MS) {
    lastWifiBeginMs = now;
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
}

void drainResults(bool canPublish) {
  CommandResult r;
  while (xQueueReceive(g_resultQueue, &r, 0) == pdTRUE) {
    if (!canPublish || r.rpcId < 0) continue;
    const size_t n = cloudproto::buildCommandResponse(r, pubBuf, sizeof(pubBuf));
    publishRpcResponse(r.rpcId, pubBuf, n);
  }
}

void maybePublishTelemetry(uint32_t now) {
  bool dirty;
  int32_t interval;
  uint32_t cfgSeq;
  {
    StateLock lock;
    dirty = g_data.st.telemetryDirty;
    interval = g_data.cfg.telemetryIntervalMs;
    cfgSeq = g_data.configSeq;
  }
  const uint32_t since = now - lastTelemetryMs;
  if ((dirty && since >= TELEMETRY_MIN_GAP_MS) || since >= (uint32_t)interval) {
    SharedData snap;
    {
      StateLock lock;
      g_data.st.rssi = WiFi.RSSI();
      g_data.st.telemetryDirty = false;
      snap = g_data;
    }
    const size_t n = cloudproto::buildTelemetry(snap, uptimeS(), pubBuf, sizeof(pubBuf));
    if (n && publish(TOPIC_TELEMETRY, pubBuf, n)) {
      lastTelemetryMs = now;
    } else {
      StateLock lock;
      g_data.st.telemetryDirty = true;   // gửi lỗi -> thử lại lần sau
      lastTelemetryMs = now;
    }
  }
  if (cfgSeq != publishedCfgSeq || (now - lastAttrPubMs) >= CLIENT_ATTR_REFRESH_MS) publishClientAttributes(now);
}

// Gửi từng lần quẹt thẻ; chỉ xóa khỏi hàng đợi khi đã gửi được (mất mạng thì gửi bù sau)
void maybePublishAccess(uint32_t now) {
  if ((now - lastAccessPubMs) < ACCESS_EVENT_GAP_MS) return;
  AccessEvent ev;
  uint32_t firstSeq;
  {
    StateLock lock;
    const AccessLog& al = g_data.access;
    if (al.count == 0) return;
    ev = al.items[al.head];
    firstSeq = al.seq - al.count;
  }
  const size_t n = cloudproto::buildAccessEvent(ev, now, pubBuf, sizeof(pubBuf));
  if (!n || !publish(TOPIC_TELEMETRY, pubBuf, n)) return;
  lastAccessPubMs = now;
  StateLock lock;
  AccessLog& al = g_data.access;
  if (al.count && al.seq - al.count == firstSeq) {   // chưa bị đẩy ra do hàng đợi đầy
    al.head = (al.head + 1) % ACCESS_EVENT_QUEUE;
    al.count--;
  }
}

}  // namespace

bool configured() {
  return strncmp(TB_ACCESS_TOKEN, "YOUR_", 5) != 0 && strncmp(WIFI_SSID, "YOUR_", 5) != 0;
}

void taskFn(void*) {
  uint8_t mac[6];
  WiFi.mode(WIFI_STA);
  WiFi.macAddress(mac);
  snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  snprintf(clientId, sizeof(clientId), "smartgarden-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3],
           mac[4], mac[5]);

  if (!configured()) {   // setup() đã kiểm tra; phòng hờ: ngủ vĩnh viễn (không xóa Task vì g_cloudTask còn trỏ tới)
    WiFi.mode(WIFI_OFF);
    for (;;) vTaskDelay(portMAX_DELAY);
  }

  WiFi.setHostname(clientId);
  WiFi.setAutoReconnect(true);
#if WIFI_LOW_LATENCY
  WiFi.setSleep(false);
#endif
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  lastWifiBeginMs = millis();
  logf("WIFI", "Dang ket noi SSID '%s' ...", WIFI_SSID);

#if TB_USE_TLS
  net.setCACert(TB_ROOT_CA);   // KHÔNG dùng setInsecure(): sẽ không phát hiện được máy chủ giả
  net.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);
#endif
  mqtt.setServer(TB_SERVER, MQTT_PORT);
  mqtt.setBufferSize(MQTT_BUFFER_SIZE);
  mqtt.setKeepAlive(MQTT_KEEPALIVE_S);
  mqtt.setSocketTimeout(MQTT_SOCKET_TIMEOUT_S);
  mqtt.setCallback(onMessage);

  for (;;) {
    const uint32_t now = millis();
    ensureWifi(now);

    if (wifiUp) {
      if (!mqtt.connected()) {
        if (mqttUp) {
          mqttUp = false;
          logf("MQTT", "Mat ket noi MQTT (state=%d)", mqtt.state());
        }
        if ((now - lastMqttTryMs) >= MQTT_RETRY_MS) mqttUp = connectMqtt(now);
      }
      if (mqtt.connected()) {
        mqtt.loop();   // nhận RPC / attributes (gọi onMessage)
        drainResults(true);
        maybePublishTelemetry(millis());
        maybePublishAccess(millis());
      } else {
        drainResults(false);
      }
    } else {
      if (mqttUp) {
        mqttUp = false;
        mqtt.disconnect();
      }
      drainResults(false);
    }
    setLinkState(wifiUp, mqtt.connected(), wifiUp ? WiFi.RSSI() : 0);
    // Ngủ tối đa 100 ms, thức dậy ngay khi control_engine báo có sự kiện
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(CLOUD_TASK_PERIOD_MS));
  }
}

}  // namespace cloud
