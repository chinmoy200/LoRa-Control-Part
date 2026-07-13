#include <RadioLib.h>
#include <SPI.h>

// LoRa pins
#define LORA_NSS   41
#define LORA_DIO1  39
#define LORA_RST   42
#define LORA_BUSY  40
#define SCK_PIN    7
#define MISO_PIN   8
#define MOSI_PIN   9

// Relay and Button pins
#define RELAY_PIN   1   // D0
#define BUTTON_PIN  2   // D1

SX1262 radio = new Module(LORA_NSS, LORA_DIO1, LORA_RST, LORA_BUSY);

volatile bool packetReceived = false;

// Motor and mode state
bool motorState  = false;  // false = OFF, true = ON
bool autoMode    = true;   // true = AUTO, false = MANUAL
int  pressCount  = 0;      // 0=AUTO, 1=MANUAL ON, 2=MANUAL OFF

// Button debounce
unsigned long lastButtonPress = 0;
#define DEBOUNCE_MS 300

// Packet loss tracking
bool     firstPacket   = true;
uint32_t expectedSeq   = 0;
uint32_t totalReceived = 0;
uint32_t totalLost     = 0;

// Last known auto command from sensor
String lastAutoCmd = "HOLD";

void IRAM_ATTR onPacketReceived() {
  packetReceived = true;
}

void setMotor(bool state, String reason) {
  motorState = state;
  digitalWrite(RELAY_PIN, state ? HIGH : LOW);
  Serial.println("================================================");
  Serial.print("  MOTOR       : "); Serial.println(state ? "ON" : "OFF");
  Serial.print("  Reason      : "); Serial.println(reason);
  Serial.println("================================================");
  Serial.println();
}

void printMode() {
  Serial.println("------------------------------------------------");
  if (autoMode) {
    Serial.println("  MODE        : AUTO");
    Serial.println("  Sensor controls motor automatically");
  } else if (pressCount == 1) {
    Serial.println("  MODE        : MANUAL ON");
    Serial.println("  Press again to turn motor OFF");
    Serial.println("  Press 3rd time to return to AUTO");
  } else if (pressCount == 2) {
    Serial.println("  MODE        : MANUAL OFF");
    Serial.println("  Press again to return to AUTO");
  }
  Serial.println("------------------------------------------------");
  Serial.println();
}

void applyAutoCommand() {
  // Apply last known sensor command immediately when returning to AUTO
  if (lastAutoCmd == "ON" && !motorState) {
    setMotor(true,  "Auto restored — water below threshold");
  } else if (lastAutoCmd == "OFF" && motorState) {
    setMotor(false, "Auto restored — water above threshold");
  } else {
    Serial.println("  AUTO mode active — waiting for next sensor packet");
    Serial.println();
  }
}

void handleButtonPress() {
  pressCount++;

  if (pressCount == 1) {
    // First press — switch to MANUAL and turn motor ON
    autoMode = false;
    setMotor(true, "Manual — Press 1 — Motor ON");
    printMode();

  } else if (pressCount == 2) {
    // Second press — stay MANUAL, turn motor OFF
    autoMode = false;
    setMotor(false, "Manual — Press 2 — Motor OFF");
    printMode();

  } else if (pressCount >= 3) {
    // Third press — back to AUTO
    pressCount = 0;
    autoMode   = true;

    Serial.println("================================================");
    Serial.println("  Switched back to AUTO mode                   ");
    Serial.println("================================================");
    Serial.println();

    // Immediately apply last known sensor command
    applyAutoCommand();
    printMode();
  }
}

void printStats(uint32_t receivedSeq, float percent, float rssi, float snr) {
  uint32_t totalExpected = totalReceived + totalLost;
  float lossRate = (totalExpected > 0) ? (100.0 * totalLost / totalExpected) : 0.0;

  Serial.println("------------------------------------------------");
  Serial.print("  SEQ #       : "); Serial.println(receivedSeq);
  Serial.print("  Water Level : "); Serial.print(percent, 1); Serial.println(" %");
  Serial.print("  RSSI        : "); Serial.print(rssi, 1);    Serial.println(" dBm");
  Serial.print("  SNR         : "); Serial.print(snr, 1);     Serial.println(" dB");
  Serial.print("  Motor       : "); Serial.println(motorState ? "ON" : "OFF");
  Serial.print("  Mode        : "); Serial.println(autoMode ? "AUTO" : "MANUAL");
  Serial.println("  ------- PACKET STATS -------");
  Serial.print("  Received    : "); Serial.println(totalReceived);
  Serial.print("  Lost        : "); Serial.println(totalLost);
  Serial.print("  Loss Rate   : "); Serial.print(lossRate, 2); Serial.println(" %");
  Serial.println("------------------------------------------------");
  Serial.println();
}

void setup() {
  Serial.begin(115200);
  delay(2000);

  pinMode(RELAY_PIN,  OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  // Motor starts OFF
  digitalWrite(RELAY_PIN, LOW);

  SPI.begin(SCK_PIN, MISO_PIN, MOSI_PIN, LORA_NSS);

  Serial.print("[SX1262] Initializing... ");
  int state = radio.begin(923.0, 125.0, 7, 5, 0x34, 10, 8);

  if (state == RADIOLIB_ERR_NONE) {
    radio.setDio2AsRfSwitch(true);
    radio.setTCXO(1.8);
    Serial.println("Success!");
    Serial.println("================================================");
    Serial.println("  GROUND FLOOR NODE — Motor Controller          ");
    Serial.println("  Press 1 → MANUAL ON                          ");
    Serial.println("  Press 2 → MANUAL OFF                         ");
    Serial.println("  Press 3 → AUTO mode                          ");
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

void loop() {
  // ---- Button press detection ----
  if (digitalRead(BUTTON_PIN) == LOW) {
    unsigned long now = millis();
    if (now - lastButtonPress > DEBOUNCE_MS) {
      lastButtonPress = now;
      handleButtonPress();
    }
  }

  // ---- Check for incoming LoRa packet ----
  if (packetReceived) {
    packetReceived = false;

    String received = "";
    int state = radio.readData(received);

    if (state == RADIOLIB_ERR_NONE) {

      // Parse payload
      uint32_t receivedSeq = 0;
      float    percent     = -1.0;
      String   autoCmd     = "HOLD";

      int seqStart = received.indexOf("SEQ#");
      if (seqStart >= 0) {
        receivedSeq = received.substring(
          seqStart + 4,
          received.indexOf("|", seqStart)
        ).toInt();
      }

      int levelStart = received.indexOf("LEVEL#");
      if (levelStart >= 0) {
        percent = received.substring(
          levelStart + 6,
          received.indexOf("|", levelStart)
        ).toFloat();
      }

      int autoStart = received.indexOf("AUTO#");
      if (autoStart >= 0) {
        autoCmd = received.substring(autoStart + 5);
        autoCmd.trim();
      }

      // Always store latest auto command
      // so AUTO mode can apply it immediately when restored
      lastAutoCmd = autoCmd;

      float rssi = radio.getRSSI();
      float snr  = radio.getSNR();

      // ---- Packet loss tracking ----
      if (firstPacket) {
        expectedSeq = receivedSeq;
        firstPacket = false;
        Serial.println("  (First packet — syncing sequence)");
      }

      if (receivedSeq > expectedSeq) {
        uint32_t lost = receivedSeq - expectedSeq;
        totalLost += lost;
        Serial.print("  !! PACKET LOSS: ");
        Serial.print(lost);
        Serial.print(" missing (expected #");
        Serial.print(expectedSeq);
        Serial.print(", got #");
        Serial.print(receivedSeq);
        Serial.println(")");
      } else if (receivedSeq < expectedSeq) {
        Serial.println("  !! SEQ backwards — sender reset, resyncing");
        expectedSeq = receivedSeq;
        // Sender rebooted — restore AUTO mode
        pressCount = 0;
        autoMode   = true;
        Serial.println("  AUTO mode restored after sender reset");
      }

      expectedSeq = receivedSeq + 1;
      totalReceived++;

      // ---- AUTO mode — sensor controls motor ----
      if (autoMode) {
        if (autoCmd == "ON" && !motorState) {
          setMotor(true,  "Auto — water below threshold");
        } else if (autoCmd == "OFF" && motorState) {
          setMotor(false, "Auto — water above threshold");
        }
      }
      // MANUAL mode — ignore sensor, motor stays as user set

      printStats(receivedSeq, percent, rssi, snr);

    } else if (state == RADIOLIB_ERR_CRC_MISMATCH) {
      Serial.println("================================================");
      Serial.println("  CRC Error — packet corrupted");
      Serial.println("================================================");
      Serial.println();
    } else {
      Serial.print("  Read error, code: "); Serial.println(state);
    }

    radio.startReceive();
  }
}