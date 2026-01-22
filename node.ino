#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>

#define LED_ALARM_PIN 18

// WiFi để Node lấy channel giống Gateway/router
const char* ssid     = "CDHK";
const char* password = "Dung1422005";

// ===== ESP-NOW message types =====
enum MsgType : uint8_t {
  MSG_TELEMETRY = 1,
  MSG_CMD       = 2,
  MSG_STAT      = 3
};

typedef struct __attribute__((packed)) TelemetryMsg {
  uint8_t type;        // MSG_TELEMETRY
  uint32_t ts_ms;      // millis() at Node
  float temp;
  bool alarmOn;
} TelemetryMsg;

typedef struct __attribute__((packed)) CmdMsg {
  uint8_t type;        // MSG_CMD
  uint8_t cmd;         // 1=RESET_ALARM
} CmdMsg;

typedef struct __attribute__((packed)) StatMsg {
  uint8_t type;        // MSG_STAT
  uint8_t stat;        // 1=ALARM_OFF, 2=ALARM_ON
} StatMsg;

// Gateway MAC: bạn vẫn cần điền đúng MAC thật của Gateway
// (lấy từ Serial của Gateway: "Gateway MAC (STA): xx:xx:xx:xx:xx:xx")
uint8_t gatewayAddress[] = {0xF0, 0x24, 0xF9, 0x45, 0xCA, 0xF4}; // <-- sửa đúng MAC thật

uint8_t wifiChannel = 1;

TelemetryMsg outgoing;
bool alarmState = false;

unsigned long lastSend = 0;
unsigned long lastOkSend = 0;

float fakeTemp = 5.0;

// Hàm gửi STAT về gateway
void sendStat(uint8_t stat) {
  StatMsg st = {};
  st.type = MSG_STAT;
  st.stat = stat;
  esp_now_send(gatewayAddress, (uint8_t*)&st, sizeof(st));
}

// Callback khi gửi xong
void OnDataSent(const wifi_tx_info_t *tx_info, esp_now_send_status_t status) {
  if (status == ESP_NOW_SEND_SUCCESS) {
    lastOkSend = millis();
  }
}

// Callback nhận CMD từ gateway
void OnDataRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (len < 1) return;
  uint8_t type = data[0];
  if (type != MSG_CMD || len < (int)sizeof(CmdMsg)) return;

  CmdMsg cmd;
  memcpy(&cmd, data, sizeof(cmd));

  if (cmd.cmd == 1) { // RESET_ALARM
    alarmState = false;
    digitalWrite(LED_ALARM_PIN, LOW);
    sendStat(1); // ALARM_OFF
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(LED_ALARM_PIN, OUTPUT);
  digitalWrite(LED_ALARM_PIN, LOW);

  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true);
  delay(100);

  // Connect WiFi to get the channel (same as Gateway)
  Serial.print("Node connecting WiFi: ");
  Serial.println(ssid);
  WiFi.begin(ssid, password);

  int retry = 0;
  while (WiFi.status() != WL_CONNECTED && retry < 60) {
    delay(200);
    Serial.print(".");
    retry++;
  }
  Serial.println();

  wifi_second_chan_t secondary;
  if (WiFi.status() == WL_CONNECTED) {
    esp_wifi_get_channel(&wifiChannel, &secondary);
    Serial.print("✓ Node WiFi channel=");
    Serial.println(wifiChannel);
  } else {
    Serial.println("⚠ Node WiFi failed, fallback channel 1");
    wifiChannel = 1;
  }

  // lock channel
  esp_wifi_set_promiscuous(true);
  esp_wifi_set_channel(wifiChannel, WIFI_SECOND_CHAN_NONE);
  esp_wifi_set_promiscuous(false);

  Serial.print("Node MAC: ");
  Serial.println(WiFi.macAddress());

  // Init ESP-NOW
  if (esp_now_init() != ESP_OK) {
    Serial.println("❌ ESP-NOW init failed!");
    return;
  }

  esp_now_register_send_cb(OnDataSent);
  esp_now_register_recv_cb(OnDataRecv);

  // Add peer = gateway
  esp_now_peer_info_t peerInfo = {};
  memcpy(peerInfo.peer_addr, gatewayAddress, 6);
  peerInfo.channel = wifiChannel;
  peerInfo.encrypt = false;

  if (esp_now_add_peer(&peerInfo) != ESP_OK) {
    Serial.println("❌ Failed to add gateway peer!");
    return;
  }

  Serial.println("✓ Node ready");
  lastOkSend = millis();
}

void loop() {
  // Fake temperature profile for demo:
  // - bình thường 5°C
  // - thỉnh thoảng quá nhiệt 10.5°C để test
  static unsigned long lastToggle = 0;
  if (millis() - lastToggle > 15000) {
    lastToggle = millis();
    if (fakeTemp < 8.0) fakeTemp = 10.5;
    else fakeTemp = 5.0;
  }

  // Edge logic: nếu quá nhiệt và "mất gateway" (gửi fail lâu)
  // (đơn giản: không có send SUCCESS trong 10s)
  bool gatewayLost = (millis() - lastOkSend > 10000);

  if (fakeTemp > 8.0 && gatewayLost) {
    alarmState = true; // local alarm
  }

  digitalWrite(LED_ALARM_PIN, alarmState ? HIGH : LOW);

  // Send telemetry every 5s
  if (millis() - lastSend >= 5000) {
    lastSend = millis();

    outgoing.type = MSG_TELEMETRY;
    outgoing.ts_ms = millis();
    outgoing.temp = fakeTemp;
    outgoing.alarmOn = alarmState;

    esp_now_send(gatewayAddress, (uint8_t*)&outgoing, sizeof(outgoing));

    Serial.print("Send temp=");
    Serial.print(outgoing.temp);
    Serial.print(" alarm=");
    Serial.print(outgoing.alarmOn ? "ON" : "OFF");
    Serial.print(" gatewayLost=");
    Serial.println(gatewayLost ? "YES" : "NO");
  }

  delay(10);
}
