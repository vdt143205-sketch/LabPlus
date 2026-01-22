#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <PubSubClient.h>

// ===== WIFI (Gateway) =====
const char* ssid     = "CDHK";
const char* password = "Dung1422005";

// ===== HTTP Server (FastAPI) =====
const char* API_BASE = "http://192.168.100.104:8000";
const char* API_PATH = "/api/telemetry";

// ===== MQTT (Mosquitto local) =====
const char* MQTT_HOST = "192.168.100.104";
const uint16_t MQTT_PORT = 1883;

const char* TOPIC_CMD  = "coldchain/gateway/cmd";
const char* TOPIC_STAT = "coldchain/gateway/stat";
const char* TOPIC_TLM  = "coldchain/gateway/telemetry"; // optional để xem trên MQTT Explorer

// ===== WEB =====
WebServer server(80);

// ===== MQTT client =====
WiFiClient wifiClient;
PubSubClient mqttClient(wifiClient);

// ===== ESP-NOW message types =====
enum MsgType : uint8_t {
  MSG_TELEMETRY = 1,   // Node -> Gateway
  MSG_CMD       = 2,   // Gateway -> Node
  MSG_STAT      = 3    // Node -> Gateway (ACK/Status)
};

// Telemetry Node -> Gateway
typedef struct __attribute__((packed)) TelemetryMsg {
  uint8_t type;        // MSG_TELEMETRY
  uint32_t ts_ms;      // millis() at Node
  float temp;
  bool alarmOn;
} TelemetryMsg;

// Command Gateway -> Node
typedef struct __attribute__((packed)) CmdMsg {
  uint8_t type;        // MSG_CMD
  uint8_t cmd;         // 1=RESET_ALARM
} CmdMsg;

// Status Node -> Gateway
typedef struct __attribute__((packed)) StatMsg {
  uint8_t type;        // MSG_STAT
  uint8_t stat;        // 1=ALARM_OFF, 2=ALARM_ON
} StatMsg;

// ===== State for UI =====
float currentTemp = 0.0;
bool  currentAlarmOn = false;
unsigned long lastReceived = 0;

// ===== Auto learned Node MAC =====
uint8_t nodeMac[6] = {0};
bool hasNode = false;

// ===== Store & Forward queue (RAM) =====
struct QueueItem {
  uint32_t ts_ms;
  float temp;
  bool alarmOn;
};

static const int QSIZE = 300;  // ~300 mẫu (tùy bạn)
QueueItem q[QSIZE];
volatile int qHead = 0;
volatile int qTail = 0;
volatile int qCount = 0;

bool enqueue(const QueueItem& it) {
  if (qCount >= QSIZE) return false;
  q[qTail] = it;
  qTail = (qTail + 1) % QSIZE;
  qCount++;
  return true;
}

bool peek(QueueItem& it) {
  if (qCount <= 0) return false;
  it = q[qHead];
  return true;
}

bool dequeue(QueueItem& it) {
  if (qCount <= 0) return false;
  it = q[qHead];
  qHead = (qHead + 1) % QSIZE;
  qCount--;
  return true;
}

// ===== Helpers =====
String macToString(const uint8_t* mac) {
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

bool ensurePeer(const uint8_t* peerMac, uint8_t channel) {
  if (esp_now_is_peer_exist(peerMac)) return true;
  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, peerMac, 6);
  peerInfo.channel = channel;
  peerInfo.encrypt = false;
  return (esp_now_add_peer(&peerInfo) == ESP_OK);
}

bool postTelemetryHTTP(const QueueItem& it, const String& node_mac_str) {
  if (WiFi.status() != WL_CONNECTED) return false;

  String url = String(API_BASE) + String(API_PATH);

  HTTPClient http;
  http.begin(url);
  http.addHeader("Content-Type", "application/json");

  String body = "{";
  body += "\"temp\":" + String(it.temp, 2) + ",";
  body += "\"alarmOn\":" + String(it.alarmOn ? "true" : "false") + ",";
  body += "\"ts\":" + String(it.ts_ms) + ",";
  body += "\"node_mac\":\"" + node_mac_str + "\"";
  body += "}";

  int code = http.POST(body);
  http.end();

  return (code >= 200 && code < 300);
}

// ===== MQTT callback (UPDATED) =====
void mqttCallback(char* topic, byte* payload, unsigned int length) {
  String t = String(topic);
  String msg;
  for (unsigned int i = 0; i < length; i++) msg += (char)payload[i];
  msg.trim();

  if (t == TOPIC_CMD) {
    if (!hasNode) {
      mqttClient.publish(TOPIC_STAT, "NO_NODE_YET");
      return;
    }

    if (msg == "RESET_ALARM") {
      uint8_t ch;
      wifi_second_chan_t sch;
      esp_wifi_get_channel(&ch, &sch);

      ensurePeer(nodeMac, ch);

      CmdMsg cmd = {};
      cmd.type = MSG_CMD;
      cmd.cmd  = 1; // RESET_ALARM

      esp_err_t r = esp_now_send(nodeMac, (uint8_t*)&cmd, sizeof(cmd));
      if (r == ESP_OK) mqttClient.publish(TOPIC_STAT, "CMD_SENT_RESET_ALARM");
      else mqttClient.publish(TOPIC_STAT, "CMD_SEND_FAIL");
    }
  }
}

// ===== MQTT connect helper (UPDATED) =====
void mqttEnsureConnected() {
  static unsigned long dbg = 0;
if (millis() - dbg > 3000) {
  dbg = millis();
  Serial.println("loop alive");
}

  if (mqttClient.connected()) return;

  String clientId = "gateway-" + String((uint32_t)ESP.getEfuseMac(), HEX);

  if (mqttClient.connect(clientId.c_str())) {
    Serial.println("✓ MQTT connected");
    mqttClient.subscribe(TOPIC_CMD);
    mqttClient.publish(TOPIC_STAT, "GATEWAY_ONLINE");
  } else {
    Serial.print("❌ MQTT connect failed, rc=");
    Serial.println(mqttClient.state());
  }
}

// ===== ESP-NOW receive =====
void OnDataRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (len < 1) return;

  uint8_t type = data[0];

  // Learn node MAC from first packet
  if (!hasNode) {
    memcpy(nodeMac, info->src_addr, 6);
    hasNode = true;

    String learned = "NODE_LEARNED_" + macToString(nodeMac);
    if (mqttClient.connected()) mqttClient.publish(TOPIC_STAT, learned.c_str());
    Serial.print("✓ Learned Node MAC: ");
    Serial.println(macToString(nodeMac));
  }

  if (type == MSG_TELEMETRY && len >= (int)sizeof(TelemetryMsg)) {
    TelemetryMsg tm;
    memcpy(&tm, data, sizeof(tm));

    currentTemp = tm.temp;
    currentAlarmOn = tm.alarmOn;
    lastReceived = millis();

    // Push to queue first (store&forward)
    QueueItem it;
    it.ts_ms = tm.ts_ms;
    it.temp = tm.temp;
    it.alarmOn = tm.alarmOn;
    if (!enqueue(it)) {
      Serial.println("⚠ Queue full, dropping sample!");
    }

    // Optional publish telemetry lên MQTT
    if (mqttClient.connected()) {
      String j = "{";
      j += "\"temp\":" + String(tm.temp, 2) + ",";
      j += "\"alarmOn\":" + String(tm.alarmOn ? "true" : "false") + ",";
      j += "\"ts\":" + String(tm.ts_ms) + ",";
      j += "\"node_mac\":\"" + macToString(info->src_addr) + "\"";
      j += "}";
      mqttClient.publish(TOPIC_TLM, j.c_str());
    }

    Serial.print("✓ Telemetry from ");
    Serial.print(macToString(info->src_addr));
    Serial.print(" | Temp=");
    Serial.print(tm.temp);
    Serial.print(" | Alarm=");
    Serial.println(tm.alarmOn ? "ON" : "OFF");
  }
  else if (type == MSG_STAT && len >= (int)sizeof(StatMsg)) {
    StatMsg st;
    memcpy(&st, data, sizeof(st));

    if (mqttClient.connected()) {
      if (st.stat == 1) mqttClient.publish(TOPIC_STAT, "ALARM_OFF");
      else if (st.stat == 2) mqttClient.publish(TOPIC_STAT, "ALARM_ON");
      else mqttClient.publish(TOPIC_STAT, "STAT_UNKNOWN");
    }
  }
}

// ===== Web handlers =====
void handleRoot() {
  String html = "<!DOCTYPE html><html><head>";
  html += "<meta charset='UTF-8'>";
  html += "<meta name='viewport' content='width=device-width, initial-scale=1.0'>";
  html += "<title>Cold Chain Gateway</title>";
  html += "<style>body{font-family:Arial;margin:20px;background:#f0f0f0;}";
  html += ".container{background:white;padding:20px;border-radius:10px;max-width:520px;margin:auto;}";
  html += "h2{color:#333;}p{font-size:18px;}</style>";
  html += "<script>setInterval(function(){fetch('/data').then(r=>r.json()).then(d=>{";
  html += "document.getElementById('temp').innerText=d.temp.toFixed(2);";
  html += "document.getElementById('alarm').innerText=d.alarmOn?'ALARM ON':'ALARM OFF';";
  html += "document.getElementById('alarm').style.color=d.alarmOn?'red':'green';";
  html += "document.getElementById('q').innerText=d.queue;";
  html += "});},2000);</script>";
  html += "</head><body><div class='container'>";
  html += "<h2>Cold Chain Gateway</h2>";
  html += "<p>Nhiệt độ: <b><span id='temp'>" + String(currentTemp, 2) + "</span> °C</b></p>";
  html += "<p>Alarm: <b id='alarm' style='color:" + String(currentAlarmOn ? "red" : "green") + "'>";
  html += (currentAlarmOn ? "ALARM ON" : "ALARM OFF");
  html += "</b></p>";
  html += "<p>Queue (RAM): <b><span id='q'>" + String(qCount) + "</span></b></p>";
  html += "</div></body></html>";

  server.send(200, "text/html", html);
}

void handleData() {
  String json = "{";
  json += "\"temp\":" + String(currentTemp, 2) + ",";
  json += "\"alarmOn\":" + String(currentAlarmOn ? "true" : "false") + ",";
  json += "\"queue\":" + String(qCount);
  json += "}";
  server.send(200, "application/json", json);
}

void setup() {
  Serial.begin(115200);
  delay(500);

  Serial.println("\n=============================");
  Serial.println("  COLD CHAIN GATEWAY");
  Serial.println("=============================");

  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true);
  delay(100);

  Serial.print("Gateway MAC (STA): ");
  Serial.println(WiFi.macAddress());

  Serial.print("Connecting WiFi: ");
  Serial.println(ssid);
  WiFi.begin(ssid, password);

  int retry = 0;
  while (WiFi.status() != WL_CONNECTED && retry < 60) {
    delay(200);
    Serial.print(".");
    retry++;
  }
  Serial.println();

  uint8_t primary = 1;
  wifi_second_chan_t secondary;
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("✓ WiFi connected. IP: ");
    Serial.println(WiFi.localIP());
    esp_wifi_get_channel(&primary, &secondary);
    Serial.print("WiFi Channel: ");
    Serial.println(primary);
  } else {
    Serial.println("⚠ WiFi failed. Fallback channel 1");
    primary = 1;
  }

  // lock channel
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(primary, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);

  // ESP-NOW init
  if (esp_now_init() != ESP_OK) {
    Serial.println("❌ ESP-NOW init failed!");
    return;
  }
  esp_now_register_recv_cb(OnDataRecv);
  Serial.println("✓ ESP-NOW ready");

  // MQTT
  mqttClient.setServer(MQTT_HOST, MQTT_PORT);
  mqttClient.setCallback(mqttCallback);

  // Web
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.begin();
  Serial.println("✓ HTTP web started");

  Serial.println("Waiting for Node telemetry...");
}

void loop() {
  server.handleClient();

  // keep mqtt
  mqttEnsureConnected();
  mqttClient.loop();

  // Try flush queue to HTTP when connected
  static unsigned long lastFlush = 0;
  if (millis() - lastFlush > 1000) {
    lastFlush = millis();

    if (WiFi.status() == WL_CONNECTED && hasNode) {
      int budget = 5;
      while (budget-- > 0) {
        QueueItem it;
        if (!peek(it)) break;

        bool ok = postTelemetryHTTP(it, macToString(nodeMac));
        if (!ok) break;
        dequeue(it);
      }
    }
  }

  // Warnings
  static unsigned long lastCheck = 0;
  if (millis() - lastCheck > 10000) {
    lastCheck = millis();
    if (lastReceived == 0) Serial.println("⚠ No data received yet.");
    else if (millis() - lastReceived > 15000) Serial.println("⚠ No data for 15s.");
  }
}
