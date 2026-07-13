#include <RadioLib.h>
#include <SPI.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>

// LoRa pins
#define LORA_NSS   41
#define LORA_DIO1  39
#define LORA_RST   42
#define LORA_BUSY  40
#define SCK_PIN    7
#define MISO_PIN   8
#define MOSI_PIN   9

// HC-SR04 pins
#define TRIG_PIN   1   // D0
#define ECHO_PIN   2   // D1

// WiFi Access Point credentials
#define AP_SSID  "WaterTank-Config"
#define AP_PASS  "12345678"

// ================================================================
SX1262 radio = new Module(LORA_NSS, LORA_DIO1, LORA_RST, LORA_BUSY);
WebServer server(80);
Preferences prefs;

// Settings (loaded from flash)
float tankHeightCM    = 100.0;
float motorOnPercent  = 20.0;
float motorOffPercent = 80.0;
int   sendInterval    = 5000;

// Live status for web page
float currentDistanceCM = 0.0;
float currentPercent    = 0.0;
String currentAutoCmd   = "HOLD";
uint32_t seqNumber      = 1;
unsigned long lastSendTime = 0;

volatile bool packetReceived = false;

void IRAM_ATTR onPacketReceived() {
  packetReceived = true;
}

// ================================================================
//   FLASH MEMORY
// ================================================================
void loadSettings() {
  prefs.begin("watertank", false);
  tankHeightCM    = prefs.getFloat("height",  100.0);
  motorOnPercent  = prefs.getFloat("motorOn",  20.0);
  motorOffPercent = prefs.getFloat("motorOff", 80.0);
  sendInterval    = prefs.getInt("interval",  5000);
  prefs.end();

  Serial.println("================================================");
  Serial.println("  Settings loaded from flash:");
  Serial.print("  Tank Height   : "); Serial.print(tankHeightCM);   Serial.println(" cm");
  Serial.print("  Motor ON  at  : "); Serial.print(motorOnPercent);  Serial.println(" %");
  Serial.print("  Motor OFF at  : "); Serial.print(motorOffPercent); Serial.println(" %");
  Serial.print("  Send Interval : "); Serial.print(sendInterval);    Serial.println(" ms");
  Serial.println("================================================");
  Serial.println();
}

void saveSettings(float height, float onPct, float offPct, int interval) {
  prefs.begin("watertank", false);
  prefs.putFloat("height",  height);
  prefs.putFloat("motorOn",  onPct);
  prefs.putFloat("motorOff", offPct);
  prefs.putInt("interval",  interval);
  prefs.end();
  Serial.println("  Settings saved to flash!");
}

// ================================================================
//   WEB SERVER — Config + Live Status page
// ================================================================
void handleRoot() {
  // Water level bar color
  String barColor = "#1a73e8";
  if (currentPercent <= motorOnPercent)  barColor = "#e53935"; // red — low
  if (currentPercent >= motorOffPercent) barColor = "#2e7d32"; // green — full

  String motorStatus = "HOLD";
  String motorColor  = "#888";
  if (currentAutoCmd == "ON")  { motorStatus = "ON";   motorColor = "#e53935"; }
  if (currentAutoCmd == "OFF") { motorStatus = "OFF";  motorColor = "#2e7d32"; }

  String html = R"rawhtml(
<!DOCTYPE html>
<html>
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <meta http-equiv="refresh" content="5">
  <title>Water Tank</title>
  <style>
    * { box-sizing: border-box; margin: 0; padding: 0; }
    body {
      font-family: Arial, sans-serif;
      background: #f0f4f8;
      display: flex;
      justify-content: center;
      padding: 20px;
    }
    .card {
      background: white;
      border-radius: 12px;
      padding: 24px;
      width: 100%;
      max-width: 400px;
      box-shadow: 0 4px 12px rgba(0,0,0,0.1);
      margin-bottom: 16px;
    }
    h2 { color: #1a73e8; margin-bottom: 6px; font-size: 20px; }
    h3 { color: #333; margin-bottom: 14px; font-size: 16px; }
    .subtitle { color: #666; font-size: 12px; margin-bottom: 16px; }
    .status-row {
      display: flex;
      justify-content: space-between;
      align-items: center;
      margin-bottom: 10px;
      font-size: 14px;
    }
    .status-label { color: #555; }
    .status-value { font-weight: bold; color: #222; }
    .bar-bg {
      width: 100%;
      height: 28px;
      background: #eee;
      border-radius: 14px;
      overflow: hidden;
      margin: 12px 0;
    }
    .bar-fill {
      height: 100%;
      border-radius: 14px;
      transition: width 0.5s;
      display: flex;
      align-items: center;
      justify-content: center;
      color: white;
      font-size: 13px;
      font-weight: bold;
    }
    .motor-badge {
      display: inline-block;
      padding: 4px 14px;
      border-radius: 20px;
      color: white;
      font-weight: bold;
      font-size: 14px;
    }
    .divider { border: none; border-top: 1px solid #eee; margin: 16px 0; }
    .group { margin-bottom: 16px; }
    label { display: block; font-size: 13px; font-weight: bold; color: #333; margin-bottom: 5px; }
    input {
      width: 100%;
      padding: 10px 12px;
      border: 1.5px solid #ddd;
      border-radius: 8px;
      font-size: 15px;
    }
    input:focus { outline: none; border-color: #1a73e8; }
    .hint { font-size: 11px; color: #888; margin-top: 3px; }
    .btn {
      width: 100%;
      padding: 13px;
      background: #1a73e8;
      color: white;
      border: none;
      border-radius: 8px;
      font-size: 16px;
      font-weight: bold;
      cursor: pointer;
      margin-top: 8px;
    }
    .btn:hover { background: #1558b0; }
    .note {
      background: #e8f5e9;
      border-radius: 8px;
      padding: 10px 12px;
      font-size: 12px;
      color: #2e7d32;
      margin-top: 12px;
    }
    .wrapper { width: 100%; max-width: 400px; }
  </style>
</head>
<body>
<div class="wrapper">

  <!-- LIVE STATUS CARD -->
  <div class="card">
    <h2>🪣 Water Tank Status</h2>
    <p class="subtitle">Auto-refreshes every 5 seconds</p>

    <div class="status-row">
      <span class="status-label">Water Level</span>
      <span class="status-value">)rawhtml" + String(currentPercent, 1) + R"rawhtml( %</span>
    </div>

    <div class="bar-bg">
      <div class="bar-fill" style="width:)rawhtml" + String(currentPercent, 0) + R"rawhtml(%; background:)rawhtml" + barColor + R"rawhtml(;">
        )rawhtml" + String(currentPercent, 0) + R"rawhtml(%
      </div>
    </div>

    <div class="status-row">
      <span class="status-label">Distance from sensor</span>
      <span class="status-value">)rawhtml" + String(currentDistanceCM, 1) + R"rawhtml( cm</span>
    </div>

    <div class="status-row">
      <span class="status-label">Motor Command</span>
      <span class="motor-badge" style="background:)rawhtml" + motorColor + R"rawhtml(;">)rawhtml" + motorStatus + R"rawhtml(</span>
    </div>

    <div class="status-row">
      <span class="status-label">Last SEQ</span>
      <span class="status-value">#)rawhtml" + String(seqNumber - 1) + R"rawhtml(</span>
    </div>
  </div>

  <!-- SETTINGS CARD -->
  <div class="card">
    <h3>⚙️ Settings</h3>

    <form action="/save" method="POST">
      <div class="group">
        <label>Tank Height (cm)</label>
        <input type="number" name="height" value=")rawhtml" + String(tankHeightCM) + R"rawhtml(" min="10" max="500" step="1" required>
        <div class="hint">Inside height of your tank</div>
      </div>

      <hr class="divider">

      <div class="group">
        <label>Motor ON when water below (%)</label>
        <input type="number" name="motorOn" value=")rawhtml" + String(motorOnPercent) + R"rawhtml(" min="5" max="50" step="1" required>
        <div class="hint">Recommended: 20%</div>
      </div>

      <div class="group">
        <label>Motor OFF when water above (%)</label>
        <input type="number" name="motorOff" value=")rawhtml" + String(motorOffPercent) + R"rawhtml(" min="50" max="95" step="1" required>
        <div class="hint">Recommended: 80%</div>
      </div>

      <hr class="divider">

      <div class="group">
        <label>Send Interval (seconds)</label>
        <input type="number" name="interval" value=")rawhtml" + String(sendInterval / 1000) + R"rawhtml(" min="1" max="60" step="1" required>
        <div class="hint">How often to send water level (1-60 sec)</div>
      </div>

      <button class="btn" type="submit">💾 Save Settings</button>
    </form>

    <div class="note">
      ✅ Changes apply instantly — no restart needed!
    </div>
  </div>

</div>
</body>
</html>
)rawhtml";

  server.send(200, "text/html", html);
}

void handleSave() {
  float newHeight   = server.arg("height").toFloat();
  float newMotorOn  = server.arg("motorOn").toFloat();
  float newMotorOff = server.arg("motorOff").toFloat();
  int   newInterval = server.arg("interval").toInt() * 1000;

  if (newHeight < 10 || newHeight > 500 ||
      newMotorOn < 5  || newMotorOn > 50  ||
      newMotorOff < 50 || newMotorOff > 95 ||
      newMotorOn >= newMotorOff ||
      newInterval < 1000 || newInterval > 60000) {

    server.send(200, "text/html", R"rawhtml(
      <!DOCTYPE html><html><head>
      <meta charset="UTF-8">
      <meta name="viewport" content="width=device-width, initial-scale=1">
      <meta http-equiv="refresh" content="2;url=/">
      <style>body{font-family:Arial;display:flex;justify-content:center;padding:40px;background:#fff0f0;}
      .card{background:white;border-radius:12px;padding:24px;max-width:400px;text-align:center;box-shadow:0 4px 12px rgba(0,0,0,0.1);}
      h2{color:#e53935;}p{color:#555;margin-top:10px;}</style>
      </head><body><div class="card">
      <h2>❌ Invalid Values!</h2>
      <p>Motor ON must be less than Motor OFF.</p>
      <p>Redirecting back...</p>
      </div></body></html>
    )rawhtml");
    return;
  }

  // Save to flash
  saveSettings(newHeight, newMotorOn, newMotorOff, newInterval);

  // Apply instantly to running system
  tankHeightCM    = newHeight;
  motorOnPercent  = newMotorOn;
  motorOffPercent = newMotorOff;
  sendInterval    = newInterval;
  lastSendTime    = 0; // reset timer so new interval applies immediately

  Serial.println("================================================");
  Serial.println("  Settings updated by user!");
  Serial.print("  Tank Height   : "); Serial.print(tankHeightCM);   Serial.println(" cm");
  Serial.print("  Motor ON  at  : "); Serial.print(motorOnPercent);  Serial.println(" %");
  Serial.print("  Motor OFF at  : "); Serial.print(motorOffPercent); Serial.println(" %");
  Serial.print("  Send Interval : "); Serial.print(sendInterval);    Serial.println(" ms");
  Serial.println("================================================");
  Serial.println();

  // Redirect back to main page
  server.sendHeader("Location", "/");
  server.send(302, "text/plain", "");
}

// ================================================================
//   HC-SR04
// ================================================================
float measureDistanceCM() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  long duration = pulseIn(ECHO_PIN, HIGH, 30000);
  if (duration == 0) return -1.0;
  return (duration * 0.0343) / 2.0;
}

float calculatePercent(float distanceCM) {
  if (distanceCM < 0) return -1.0;
  if (distanceCM > tankHeightCM) distanceCM = tankHeightCM;
  if (distanceCM < 0) distanceCM = 0;
  float waterLevelCM = tankHeightCM - distanceCM;
  return (waterLevelCM / tankHeightCM) * 100.0;
}

// ================================================================
//   SETUP
// ================================================================
void setup() {
  Serial.begin(115200);
  delay(2000);

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);

  // Load saved settings from flash
  loadSettings();

  // Start WiFi AP
  Serial.println("================================================");
  Serial.println("  Starting WiFi AP...");
  Serial.print("  SSID: "); Serial.println(AP_SSID);
  Serial.print("  Pass: "); Serial.println(AP_PASS);
  Serial.println("  Open: 192.168.4.1");
  Serial.println("================================================");
  Serial.println();

  WiFi.softAP(AP_SSID, AP_PASS);
  delay(500);

  server.on("/",     handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.begin();

  Serial.println("  WiFi AP started!");

  // Start LoRa simultaneously
  SPI.begin(SCK_PIN, MISO_PIN, MOSI_PIN, LORA_NSS);

  Serial.print("[SX1262] Initializing... ");
  int state = radio.begin(923.0, 125.0, 7, 5, 0x34, 10, 8);

  if (state == RADIOLIB_ERR_NONE) {
    radio.setDio2AsRfSwitch(true);
    radio.setTCXO(1.8);
    Serial.println("Success!");
    Serial.println("================================================");
    Serial.println("  ROOF NODE — Running!                         ");
    Serial.println("  WiFi config always available at 192.168.4.1 ");
    Serial.println("================================================");
    Serial.println();
  } else {
    Serial.print("Failed, code: ");
    Serial.println(state);
    while (true);
  }

  radio.setDio1Action(onPacketReceived);
  radio.startReceive();
}

// ================================================================
//   LOOP
// ================================================================
void loop() {
  // Always handle web requests
  server.handleClient();

  // Check for incoming command from ground floor
  if (packetReceived) {
    packetReceived = false;
    String received = "";
    int state = radio.readData(received);
    if (state == RADIOLIB_ERR_NONE) {
      Serial.print("  Command from ground: "); Serial.println(received);
    }
    radio.startReceive();
  }

  // Send water level every sendInterval
  if (millis() - lastSendTime >= (unsigned long)sendInterval) {
    lastSendTime = millis();

    float distance = measureDistanceCM();
    float percent  = calculatePercent(distance);

    if (percent < 0) {
      Serial.println("!! Sensor error — check HC-SR04 wiring");
      seqNumber++;
      return;
    }

    // Update live status for web page
    currentDistanceCM = distance;
    currentPercent    = percent;

    String autoCmd = "HOLD";
    if (percent <= motorOnPercent)  autoCmd = "ON";
    if (percent >= motorOffPercent) autoCmd = "OFF";

    currentAutoCmd = autoCmd;

    String payload = "SEQ#"    + String(seqNumber)  +
                     "|LEVEL#" + String(percent, 1) +
                     "|AUTO#"  + autoCmd;

    int txState = radio.transmit(payload);

    if (txState == RADIOLIB_ERR_NONE) {
      Serial.println("------------------------------------------------");
      Serial.print("  SEQ #       : "); Serial.println(seqNumber);
      Serial.print("  Distance    : "); Serial.print(distance, 1); Serial.println(" cm");
      Serial.print("  Water Level : "); Serial.print(percent, 1);  Serial.println(" %");
      Serial.print("  Auto CMD    : "); Serial.println(autoCmd);
      Serial.println("------------------------------------------------");
      Serial.println();
    } else {
      Serial.print("  TX FAILED, code: "); Serial.println(txState);
    }

    seqNumber++;
    radio.startReceive();
  }
}