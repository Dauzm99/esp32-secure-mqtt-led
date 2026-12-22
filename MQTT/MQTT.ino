#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <time.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include "nvs_creds.h"
#include "ca_cert.h"
#if __has_include("client_cert.h")
#include "client_cert.h"
#else
#error "Missing MQTT/client_cert.h — run 'cd mosquitto && ./generate_certs.sh <BROKER_LAN_IP>' to generate mTLS certificates."
#endif

// Build mode: 1 = Production (minimal Serial output), 0 = Development (full debug logs)
#ifndef PRODUCTION_MODE
#define PRODUCTION_MODE 1
#endif

#if PRODUCTION_MODE
#define DEV_PRINT(x)    do {} while (0)
#define DEV_PRINTLN(x)  do {} while (0)
#define DEV_PRINTF(...) do {} while (0)
#else
#define DEV_PRINT(x)    Serial.print(x)
#define DEV_PRINTLN(x)  Serial.println(x)
#define DEV_PRINTF(...) Serial.printf(__VA_ARGS__)
#endif

// MQTT over Mutual TLS (mTLS / MQTTS) configuration — connects to the local Mosquitto broker
constexpr uint16_t MQTT_PORT               = 8883;
constexpr uint16_t MQTT_BUFFER_SIZE        = 512;
constexpr uint16_t MQTT_SOCKET_TIMEOUT_S   = 15;
constexpr uint16_t TLS_HANDSHAKE_TIMEOUT_S = 15;
constexpr const char* MQTT_CLIENT_ID       = "esp32-led-subscriber";  // Matches client cert CN & mosquitto/aclfile
constexpr const char* MQTT_CONTROL_TOPIC   = "led/control";    // Subscribe topic for LED commands
constexpr const char* MQTT_STATUS_TOPIC    = "led/status";     // Publish topic for LED/connection status
constexpr const char* MQTT_INTEGRITY_TOPIC = "led/integrity";  // Retained topic for hardware integrity state

// Hardware pin assignments
constexpr int LED_PIN      = 2;   // LED control output (active HIGH)
constexpr int VGND_PIN     = 18;  // Open-drain controllable virtual GND (LOW = sink, HIGH = Hi-Z)
constexpr int SENSE_PIN    = 35;  // ADC1_CH7 input for voltage measurement and indirect current sensing
constexpr int BOOT_BTN_PIN = 0;   // Onboard BOOT button (hold 2s or at startup to enter UART bootloader)
constexpr unsigned long BOOT_BTN_HOLD_MS = 2000;

// Configurable external resistor values (starting defaults for a standard red LED)
constexpr float R1_OHMS = 330.0f;    // Current-limiting resistor (GPIO 2 -> LED anode)
constexpr float R2_OHMS = 220.0f;    // Current-sensing resistor (Node S -> GPIO 18)
constexpr float R3_OHMS = 10000.0f;  // External pull-down resistor (GPIO 35 -> GND)

// ADC sampling, settling, and scheduling settings (total 4-step probe is ~2.5 ms; ON pulse ~0.5 ms)
constexpr int ADC_SAMPLES                           = 4;     // Samples averaged per measurement step
constexpr unsigned int ADC_SETTLE_US                = 300;   // Settling delay after switching GPIO states (0.3 ms)
constexpr unsigned int ADC_SAMPLE_DELAY_US          = 50;    // Delay between consecutive ADC samples (50 us)
constexpr int CONFIRM_COUNT                         = 3;     // Consecutive matching checks to confirm state change
constexpr unsigned long INTEGRITY_CHECK_INTERVAL_MS = 5000;  // Periodic runtime hardware check interval
constexpr unsigned long PUBLISH_RETRY_INTERVAL_MS   = 5000;  // Minimum wait before retrying a failed MQTT publish

// Configurable voltage thresholds in mV (starting calibration for R1=330, R2=220, R3=10k, red LED)
constexpr int THRESH_OFF_MAX_MV     = 220;   // Max expected voltage when GPIO 2 = LOW (ESP32 ADC_11db 0V floor is ~142 mV)
constexpr int THRESH_SINK_MIN_MV    = 250;   // Min expected Node S voltage during ON + sink (~480-630 mV typical)
constexpr int THRESH_SINK_MAX_MV    = 950;   // Max expected Node S voltage during ON + sink
constexpr int THRESH_FLOAT_MIN_MV   = 1000;  // Min expected Node S voltage during ON + Hi-Z (~1450-1750 mV typical)
constexpr int THRESH_DELTA_MIN_MV   = 250;   // Min voltage rise when GPIO 18 switches from LOW to Hi-Z
constexpr int THRESH_SHORT_FLOAT_MV = 2500;  // Float voltage above this indicates missing LED drop (suspected short)

enum HardwareState {
  HW_UNKNOWN,
  HW_OK,
  HW_OPEN_CIRCUIT,
  HW_VGND_OPEN,
  HW_SUSPECTED_SHORT,
  HW_VGND_STUCK_LOW,
  HW_UNEXPECTED_VOLTAGE,
  HW_SUSPECTED_GND,
  HW_UNEXPECTED_RESPONSE
};

Credentials creds;
WiFiClientSecure tlsClient;
PubSubClient mqtt(tlsClient);

bool ledCommandedOn = false;

HardwareState confirmedHwState = HW_UNKNOWN;
HardwareState pendingHwState   = HW_UNKNOWN;
int pendingHwCount             = 0;
bool integrityPublishPending   = false;
unsigned long lastCheckMs      = 0;
unsigned long lastPublishTryMs = 0;

// Restores GPIO 2 and GPIO 18 to the user's commanded LED state
void applyLedState() {
  digitalWrite(VGND_PIN, LOW);
  digitalWrite(LED_PIN, ledCommandedOn ? HIGH : LOW);
}

// Returns the MQTT payload string for a confirmed hardware integrity state
const char* hardwareStateMessage(HardwareState state) {
  switch (state) {
    case HW_OK:
      return "OK: GPIO connections healthy";
    case HW_OPEN_CIRCUIT:
      return "FAULT: open circuit or LED removed (suspected: GPIO 2, GPIO 35, R1, LED, or Node S short to GND)";
    case HW_VGND_OPEN:
      return "FAULT: virtual GND open (suspected: GPIO 18 or R2 disconnected)";
    case HW_SUSPECTED_SHORT:
      return "FAULT: suspected short circuit (suspected: LED, R1, or R2 shorted, or incorrect GPIO mapping)";
    case HW_VGND_STUCK_LOW:
      return "FAULT: virtual GND stuck low (suspected: GPIO 18 or Node S shorted to GND, or incorrect GPIO mapping)";
    case HW_UNEXPECTED_VOLTAGE:
      return "FAULT: unexpected voltage when LOW (suspected: incorrect GPIO mapping or short to 3.3V on GPIO 2/35)";
    case HW_SUSPECTED_GND:
      return "FAULT: suspected GND or pull-down fault (suspected: GND or R3 disconnected, or floating Node S)";
    case HW_UNEXPECTED_RESPONSE:
      return "FAULT: unexpected electrical response (suspected: resistor/LED mismatch or incorrect GPIO mapping)";
    default:
      return "UNKNOWN: hardware check pending";
  }
}

// Averages ADC_SAMPLES calibrated millivolt readings on GPIO 35
int readSenseMilliVolts() {
  long sumMv = 0;
  for (int i = 0; i < ADC_SAMPLES; i++) {
    sumMv += analogReadMilliVolts(SENSE_PIN);
    delayMicroseconds(ADC_SAMPLE_DELAY_US);
  }
  return static_cast<int>(sumMv / ADC_SAMPLES);
}

// Drives GPIO 2 and GPIO 18 to a test state, waits for settling, and reads GPIO 35
int probeStateMilliVolts(uint8_t ledLevel, uint8_t vgndLevel) {
  digitalWrite(LED_PIN, ledLevel);
  digitalWrite(VGND_PIN, vgndLevel);
  delayMicroseconds(ADC_SETTLE_US);
  return readSenseMilliVolts();
}

// Runs the 4-step GPIO integrity probe, restores the LED state, and classifies the result
HardwareState measureHardwareState() {
  int vOffSink  = probeStateMilliVolts(LOW, LOW);
  int vOnSink   = probeStateMilliVolts(HIGH, LOW);
  int vOnFloat  = probeStateMilliVolts(HIGH, HIGH);
  int vOffFloat = probeStateMilliVolts(LOW, HIGH);

  applyLedState();

  int deltaMv = vOnFloat - vOnSink;
  DEV_PRINTF("HW probe (mV) offSink=%d onSink=%d onFloat=%d offFloat=%d delta=%d I~=%.2fmA\n",
             vOffSink, vOnSink, vOnFloat, vOffFloat, deltaMv,
             static_cast<float>(vOnSink) / R2_OHMS);

  if (vOffSink >= THRESH_OFF_MAX_MV) {
    return HW_UNEXPECTED_VOLTAGE;
  }
  if (vOffFloat >= THRESH_OFF_MAX_MV) {
    return HW_SUSPECTED_GND;
  }
  if (vOnFloat >= THRESH_SHORT_FLOAT_MV) {
    return HW_SUSPECTED_SHORT;
  }
  if (vOnSink < THRESH_SINK_MIN_MV && vOnFloat < THRESH_SINK_MIN_MV) {
    return HW_OPEN_CIRCUIT;
  }
  if (vOnSink < THRESH_SINK_MIN_MV && vOnFloat >= THRESH_FLOAT_MIN_MV) {
    return HW_SUSPECTED_SHORT;
  }
  if (vOnSink > THRESH_SINK_MAX_MV && deltaMv < THRESH_DELTA_MIN_MV) {
    return HW_VGND_OPEN;
  }
  if (vOnSink > THRESH_SINK_MAX_MV && deltaMv >= THRESH_DELTA_MIN_MV) {
    return HW_SUSPECTED_SHORT;
  }
  if (vOnSink >= THRESH_SINK_MIN_MV && vOnSink <= THRESH_SINK_MAX_MV &&
      (vOnFloat < THRESH_FLOAT_MIN_MV || deltaMv < THRESH_DELTA_MIN_MV)) {
    return HW_VGND_STUCK_LOW;
  }
  if (vOnSink >= THRESH_SINK_MIN_MV && vOnSink <= THRESH_SINK_MAX_MV &&
      vOnFloat >= THRESH_FLOAT_MIN_MV && deltaMv >= THRESH_DELTA_MIN_MV) {
    return HW_OK;
  }
  return HW_UNEXPECTED_RESPONSE;
}

// Samples hardware integrity and requires CONFIRM_COUNT consecutive matches to update state
void updateHardwareIntegrity() {
  HardwareState measured = measureHardwareState();

  if (measured == pendingHwState) {
    if (pendingHwCount < CONFIRM_COUNT) {
      pendingHwCount++;
    }
  } else {
    pendingHwState = measured;
    pendingHwCount = 1;
  }

  if (pendingHwCount >= CONFIRM_COUNT && confirmedHwState != pendingHwState) {
    confirmedHwState = pendingHwState;
    integrityPublishPending = true;
    lastPublishTryMs = 0;
    DEV_PRINTF("HW state confirmed: %s\n", hardwareStateMessage(confirmedHwState));
  }
}

// Publishes the confirmed hardware integrity state (retained) with retry throttling on failure
void tryPublishIntegrity() {
  if (!integrityPublishPending || confirmedHwState == HW_UNKNOWN || !mqtt.connected()) {
    return;
  }

  unsigned long now = millis();
  if (lastPublishTryMs != 0 && (now - lastPublishTryMs < PUBLISH_RETRY_INTERVAL_MS)) {
    return;
  }
  lastPublishTryMs = now;

  const char* msg = hardwareStateMessage(confirmedHwState);
  if (mqtt.publish(MQTT_INTEGRITY_TOPIC, msg, true)) {
    integrityPublishPending = false;
    lastPublishTryMs = 0;
    DEV_PRINTF("Published [%s]: %s\n", MQTT_INTEGRITY_TOPIC, msg);
  } else {
    DEV_PRINTLN("Failed to publish integrity state; will retry.");
  }
}

// Drains any stale bytes or boot glitches sitting in the Serial RX buffer
void drainSerialInput() {
  delay(50);
  while (Serial.available()) {
    Serial.read();
    delay(2);
  }
}

// Switches active boot partition back to the custom UART bootloader (factory @ 0x10000) and reboots
void enterBootloader() {
  const esp_partition_t* factory = esp_partition_find_first(
      ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
  if (factory == nullptr) {
    Serial.println("Bootloader partition not found.");
    Serial.flush();
    return;
  }
  Serial.println("\nEntering UART bootloader (factory @ 0x10000)...");
  Serial.flush();
  esp_ota_set_boot_partition(factory);
  delay(100);
  esp_restart();
}

// Non-blocking check for RESET or BOOTLOAD/UPDATE typed in Serial Monitor (and BOOT button hold)
void checkSerialReset() {
  static char cmdBuf[32];
  static size_t cmdLen = 0;
  static unsigned long lastRxMs = 0;
  static unsigned long bootBtnPressMs = 0;

  if (digitalRead(BOOT_BTN_PIN) == LOW) {
    if (bootBtnPressMs == 0) {
      bootBtnPressMs = millis();
    } else if (millis() - bootBtnPressMs >= BOOT_BTN_HOLD_MS) {
      enterBootloader();
    }
  } else {
    bootBtnPressMs = 0;
  }

  auto triggerIfReset = []() {
    cmdBuf[cmdLen] = '\0';
    String cmd(cmdBuf);
    cmd.trim();
    cmdLen = 0;
    if (cmd.equalsIgnoreCase("RESET")) {
      Serial.println("\nClearing NVS credentials and restarting...");
      Serial.flush();
      NvsCreds::clear();
      delay(500);
      ESP.restart();
    } else if (cmd.equalsIgnoreCase("BOOTLOAD") || cmd.equalsIgnoreCase("UPDATE")) {
      enterBootloader();
    }
  };

  while (Serial.available()) {
    int raw = Serial.read();
    if (raw < 0) {
      break;
    }
    char c = static_cast<char>(raw);
    if (c == '\r' || c == '\n') {
      if (cmdLen > 0) {
        triggerIfReset();
      }
    } else if (c >= 0x20 && c <= 0x7E) {
      if (cmdLen < sizeof(cmdBuf) - 1) {
        cmdBuf[cmdLen++] = c;
      }
      lastRxMs = millis();
    }
  }

  // Fallback if Serial Monitor is accidentally set to "No line ending"
  if (cmdLen > 0 && (millis() - lastRxMs >= 400)) {
    triggerIfReset();
  }
}

// Reads a single CR/LF/CRLF-terminated line without splitting or leaking paired line endings
String readLineBlocking() {
  String line;
  line.reserve(64);
  unsigned long lastCharMs = 0;
  bool hintedNoLineEnding = false;

  while (true) {
    while (!Serial.available()) {
      if (line.length() > 0 && !hintedNoLineEnding && (millis() - lastCharMs >= 3000)) {
        Serial.println("(Waiting for Enter — set Serial Monitor line ending to 'Newline' or 'Both NL & CR')");
        Serial.flush();
        hintedNoLineEnding = true;
      }
      delay(10);
    }

    int raw = Serial.read();
    if (raw < 0) {
      continue;
    }
    char c = static_cast<char>(raw);

    if (c == '\r' || c == '\n') {
      // Swallow the second character of a CRLF or LFCR pair so it never skips the next prompt
      char pair = (c == '\r') ? '\n' : '\r';
      unsigned long waitStart = millis();
      while (millis() - waitStart < 25) {
        if (Serial.available()) {
          if (Serial.peek() == pair) {
            Serial.read();
          }
          break;
        }
        delay(2);
      }
      line.trim();
      return line;
    }

    if (c >= 0x20 && c <= 0x7E && line.length() < 128) {
      line += c;
      lastCharMs = millis();
      hintedNoLineEnding = false;
    }
  }
}

// Prompts on its own newline (compatible with Arduino IDE 2.x Serial Monitor) without echoing secrets
bool readSerialField(const char* prompt, String& outValue, bool allowEmpty = false, bool rejectSpaces = false) {
  while (true) {
    Serial.println(prompt);
    Serial.flush();

    String line = readLineBlocking();
    if (line.equalsIgnoreCase("BOOTLOAD") || line.equalsIgnoreCase("UPDATE")) {
      enterBootloader();
    }
    if (line.equalsIgnoreCase("RESTART")) {
      Serial.println("-> Restarting setup from step [1/3]...\n");
      Serial.flush();
      return false;
    }

    if (!allowEmpty && line.length() == 0) {
      Serial.println("-> Value cannot be empty. Please try again.");
      Serial.flush();
      continue;
    }

    if (rejectSpaces && line.indexOf(' ') >= 0) {
      Serial.println("-> Value cannot contain spaces. Please try again.");
      Serial.flush();
      continue;
    }

    outValue = line;
    Serial.println(line.length() > 0 ? "-> [received]" : "-> [empty]");
    Serial.flush();
    return true;
  }
}

// Prompts for credentials on first boot and saves them encrypted in NVS
void provisionFromSerial() {
  drainSerialInput();

  Serial.println();
  Serial.println("=== First-Time Credential Setup (Encrypted NVS) ===");
  Serial.println("Set Serial Monitor to 115200 baud and 'Newline' (or 'Both NL & CR').");
  Serial.println("Press Enter (or send START) when ready to enter credentials...");
  Serial.flush();

  // Wait for an actual newline/CR (or START) while repeating the reminder every 4 s;
  // stray non-printable CP2102 port-open bytes are discarded and cannot silence the prompt.
  unsigned long lastRemindMs = millis();
  unsigned long lastPrintableMs = 0;
  bool sawPrintable = false;
  String readyLine;
  while (true) {
    if (digitalRead(BOOT_BTN_PIN) == LOW) {
      enterBootloader();
    }
    if (Serial.available()) {
      int raw = Serial.read();
      if (raw == '\r' || raw == '\n') {
        readyLine.trim();
        if (readyLine.equalsIgnoreCase("BOOTLOAD") || readyLine.equalsIgnoreCase("UPDATE")) {
          enterBootloader();
        }
        drainSerialInput();
        break;
      }
      if (raw >= 0x20 && raw <= 0x7E) {
        if (readyLine.length() < 32) {
          readyLine += static_cast<char>(raw);
        }
        sawPrintable = true;
        lastPrintableMs = millis();
      }
    } else {
      unsigned long now = millis();
      if (sawPrintable && (now - lastPrintableMs >= 1500)) {
        readyLine.trim();
        if (readyLine.equalsIgnoreCase("BOOTLOAD") || readyLine.equalsIgnoreCase("UPDATE")) {
          enterBootloader();
        }
        // Also proceed if user typed START with "No line ending" selected
        Serial.println("(Note: set Serial Monitor line ending to 'Newline' or 'Both NL & CR' for the prompts below.)");
        Serial.flush();
        drainSerialInput();
        break;
      }
      if (now - lastRemindMs >= 4000) {
        Serial.println("Waiting... Press Enter (or send START) to begin setup.");
        Serial.flush();
        lastRemindMs = now;
      }
      delay(20);
    }
  }

  while (true) {
    Serial.println("\nType RESTART at any prompt to start over from [1/3].");
    Serial.flush();

    if (!readSerialField("[1/3] Enter WiFi SSID:", creds.wifiSsid, false)) continue;
    if (!readSerialField("[2/3] Enter WiFi Password (press Enter to leave empty for open WiFi):", creds.wifiPass, true)) continue;
    if (!readSerialField("[3/3] Enter Mosquitto Broker IP (Host LAN IP, e.g. 192.168.1.10):", creds.mqttHost, false, true)) continue;

    if (NvsCreds::save(creds)) {
      Serial.println("Credentials encrypted and saved to NVS!\n");
      Serial.flush();
      return;
    }
    Serial.println("Failed to save credentials to NVS. Retrying setup...\n");
    Serial.flush();
  }
}

// Connects the ESP32 to the Wi-Fi router in Station mode (never displays Wi-Fi SSID)
void setupWiFi() {
  DEV_PRINTLN("Connecting to WiFi...");

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.disconnect(false);
  delay(100);

  const char* pass = creds.wifiPass.length() > 0 ? creds.wifiPass.c_str() : nullptr;
  WiFi.begin(creds.wifiSsid.c_str(), pass);

  int ticks = 0;
#if PRODUCTION_MODE
  bool notifiedOffline = false;
#endif
  while (WiFi.status() != WL_CONNECTED) {
    for (int i = 0; i < 5; i++) {
      checkSerialReset();
      delay(100);
    }
    DEV_PRINT(".");
    ticks++;

    if (ticks % 30 == 0) {
      DEV_PRINTF("\nStill unable to connect (WiFi status=%d). Retrying... (type RESET to re-enter creds)\n",
                 static_cast<int>(WiFi.status()));
#if PRODUCTION_MODE
      if (!notifiedOffline && ticks >= 60) {
        Serial.println("Offline. Type RESET to reconfigure.");
        Serial.flush();
        notifiedOffline = true;
      }
#endif
      WiFi.disconnect(false);
      delay(100);
      WiFi.begin(creds.wifiSsid.c_str(), pass);
    }
  }

  DEV_PRINTLN("\nWiFi connected!");
  DEV_PRINT("ESP32 IP: ");
  DEV_PRINTLN(WiFi.localIP());
}

// Syncs UTC time via NTP so TLS certificate validity dates can be verified
void syncTime() {
  DEV_PRINT("Syncing time via NTP");
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");

  for (int i = 0; i < 20; i++) {
    if (time(nullptr) > 1700000000) {
      DEV_PRINTLN(" done!");
      return;
    }
    checkSerialReset();
    delay(250);
    DEV_PRINT(".");
  }
  DEV_PRINTLN(" skipped (offline LAN).");
}

// Publishes a status message to led/status and logs it in Development mode
void logStatus(const String& msg) {
  DEV_PRINTLN(msg);
  if (mqtt.connected()) {
    mqtt.publish(MQTT_STATUS_TOPIC, msg.c_str());
  }
}

// Callback triggered whenever a message arrives on a subscribed topic
void onMqttMessage(char* topic, byte* payload, unsigned int length) {
  String message;
  message.reserve(length);
  for (unsigned int i = 0; i < length; i++) {
    message += static_cast<char>(payload[i]);
  }
  message.trim();
  message.toUpperCase();

  DEV_PRINTF("Message arrived [%s]: %s\n", topic, message.c_str());

  if (message == "ON" || message == "1" || message == "TRUE") {
    ledCommandedOn = true;
    applyLedState();
    logStatus("LED turned ON");
  } else if (message == "OFF" || message == "0" || message == "FALSE") {
    ledCommandedOn = false;
    applyLedState();
    logStatus("LED turned OFF");
  } else {
    logStatus("Unknown command. Send ON/OFF or 1/0.");
  }
}

// Connects to the Mosquitto broker over Mutual TLS (port 8883) and subscribes
// Client identity is derived by Mosquitto from CLIENT_CERT's Common Name (CN)
void connectMQTT() {
#if PRODUCTION_MODE
  int failedAttempts = 0;
  bool notifiedOffline = false;
#endif

  while (!mqtt.connected()) {
    if (WiFi.status() != WL_CONNECTED) {
      return;
    }

    tlsClient.stop();

    DEV_PRINTF("Connecting to Mosquitto mTLS (%s:%u)...\n",
               creds.mqttHost.c_str(), MQTT_PORT);

    bool ok = mqtt.connect(MQTT_CLIENT_ID);
    if (ok) {
      DEV_PRINTLN("Mosquitto mTLS connected!");
      mqtt.subscribe(MQTT_CONTROL_TOPIC);
      DEV_PRINTF("Subscribed to topic: %s\n", MQTT_CONTROL_TOPIC);
      logStatus("ESP32 connected");

#if PRODUCTION_MODE
      Serial.println("Online.");
      Serial.flush();
#endif

      // Publish the confirmed hardware integrity state on boot and every reconnect
      if (confirmedHwState != HW_UNKNOWN) {
        integrityPublishPending = true;
        lastPublishTryMs = 0;
        tryPublishIntegrity();
      }
    } else {
#if !PRODUCTION_MODE
      char tlsErr[128] = {0};
      int tlsCode = tlsClient.lastError(tlsErr, sizeof(tlsErr));
      if (tlsCode != 0) {
        DEV_PRINTF("failed (rc=%d, tls=%d: %s). Retrying in 3s... (type RESET to re-enter creds)\n",
                   mqtt.state(), tlsCode, tlsErr);
      } else {
        DEV_PRINTF("failed (rc=%d). Retrying in 3s... (type RESET to re-enter creds)\n",
                   mqtt.state());
      }
#else
      failedAttempts++;
      if (!notifiedOffline && failedAttempts >= 5) {
        Serial.println("Offline. Type RESET to reconfigure.");
        Serial.flush();
        notifiedOffline = true;
      }
#endif
      for (int i = 0; i < 30; i++) {
        checkSerialReset();
        delay(100);
      }
    }
  }
}

void setup() {
#if PRODUCTION_MODE
  esp_log_level_set("*", ESP_LOG_NONE);
#endif

  Serial.begin(115200);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  delay(200);
  if (digitalRead(BOOT_BTN_PIN) == LOW) {
    enterBootloader();
  }
  delay(800);
  Serial.flush();
  DEV_PRINTLN("\n=== ESP32 LED Control v4 (mTLS + UART Bootloader - Dev Mode) ===");
#if !PRODUCTION_MODE
  const esp_partition_t* running = esp_ota_get_running_partition();
  if (running != nullptr) {
    DEV_PRINTF("Running partition: %s @ 0x%06X (%u KB)\n",
               running->label, running->address, running->size / 1024U);
  }
#endif
  Serial.flush();

  // Configure LED output, open-drain virtual GND, and ADC1 sensing input (no periman GPIO conflict)
  pinMode(LED_PIN, OUTPUT);
  pinMode(VGND_PIN, OUTPUT_OPEN_DRAIN);
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);
  (void)analogReadMilliVolts(SENSE_PIN);
  applyLedState();

  // Load encrypted credentials from NVS, or run first-time Serial setup
  if (!NvsCreds::load(creds)) {
    provisionFromSerial();
  } else {
    DEV_PRINTLN("Loaded encrypted credentials from NVS.");
    DEV_PRINTLN("Type RESET in Serial Monitor anytime to clear and re-enter them.");
  }

  // Perform initial boot hardware integrity check (CONFIRM_COUNT readings)
  for (int i = 0; i < CONFIRM_COUNT; i++) {
    updateHardwareIntegrity();
    delay(20);
  }
  lastCheckMs = millis();

  setupWiFi();
  syncTime();

  // Configure Mutual TLS (mTLS):
  // 1. Pin Root CA so the ESP32 verifies the Mosquitto TLS server
  // 2. Load ESP32 client certificate & private key so Mosquitto verifies the ESP32
  tlsClient.setCACert(CA_CERT);
  tlsClient.setCertificate(CLIENT_CERT);
  tlsClient.setPrivateKey(CLIENT_KEY);
  tlsClient.setHandshakeTimeout(TLS_HANDSHAKE_TIMEOUT_S);

  mqtt.setBufferSize(MQTT_BUFFER_SIZE);
  mqtt.setSocketTimeout(MQTT_SOCKET_TIMEOUT_S);
  mqtt.setServer(creds.mqttHost.c_str(), MQTT_PORT);
  mqtt.setCallback(onMqttMessage);

  connectMQTT();
}

void loop() {
  checkSerialReset();

  if (WiFi.status() != WL_CONNECTED) {
    setupWiFi();
  }

  if (!mqtt.connected()) {
    connectMQTT();
  }

  mqtt.loop();

  // Non-blocking periodic hardware integrity check
  unsigned long now = millis();
  if (now - lastCheckMs >= INTEGRITY_CHECK_INTERVAL_MS) {
    lastCheckMs = now;
    updateHardwareIntegrity();
  }

  tryPublishIntegrity();
}
