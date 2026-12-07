#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <time.h>
#include "nvs_creds.h"
#include "ca_cert.h"

// MQTT over TLS (MQTTS) configuration — connects to Mosquitto on your laptop
constexpr uint16_t MQTT_PORT             = 8883;
constexpr const char* MQTT_CLIENT_ID     = "esp32-led-subscriber";
constexpr const char* MQTT_CONTROL_TOPIC = "led/control";  // Subscribe topic for LED commands
constexpr const char* MQTT_STATUS_TOPIC  = "led/status";   // Publish topic for status messages

// Hardware pin for the LED (GPIO 2 is the built-in LED on most ESP32 DevKit boards)
constexpr int LED_PIN = 2;

Credentials creds;
WiFiClientSecure tlsClient;
PubSubClient mqtt(tlsClient);

// Checks if the user typed RESET in Serial Monitor to wipe NVS and restart
void checkSerialReset() {
  if (!Serial.available()) {
    return;
  }
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  if (cmd.equalsIgnoreCase("RESET")) {
    Serial.println("Clearing NVS credentials and restarting...");
    NvsCreds::clear();
    delay(500);
    ESP.restart();
  }
}

// Reads a single line from the Serial Monitor (set line ending to Newline)
String readSerialLine(const char* prompt, bool allowEmpty = false) {
  while (true) {
    Serial.print(prompt);
    while (!Serial.available()) {
      delay(10);
    }
    String line = Serial.readStringUntil('\n');
    line.trim();
    Serial.println(line.length() > 0 ? "[received]" : "[empty]");
    if (allowEmpty || line.length() > 0) {
      return line;
    }
    Serial.println("Value cannot be empty. Please try again.");
  }
}

// Prompts for credentials on first boot and saves them encrypted in NVS
void provisionFromSerial() {
  Serial.println("\n=== First-Time Credential Setup (Encrypted NVS) ===");
  Serial.println("Make sure Serial Monitor line ending is set to 'Newline'.");

  creds.wifiSsid = readSerialLine("WiFi SSID: ");
  creds.wifiPass = readSerialLine("WiFi Password: ", true);
  creds.mqttHost = readSerialLine("Mosquitto Broker IP (Laptop LAN IP): ");
  creds.mqttUser = readSerialLine("MQTT Username: ");
  creds.mqttPass = readSerialLine("MQTT Password: ");

  NvsCreds::save(creds);
  Serial.println("Credentials encrypted and saved to NVS!\n");
}

// Connects the ESP32 to the Wi-Fi router in Station mode
void setupWiFi() {
  Serial.print("Connecting to WiFi: ");
  Serial.println(creds.wifiSsid);

  WiFi.mode(WIFI_STA);
  WiFi.begin(creds.wifiSsid.c_str(), creds.wifiPass.c_str());

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
    if (++attempts == 30) {
      Serial.println("\nStill unable to connect. Type RESET in Serial Monitor to re-enter credentials.");
    }
    checkSerialReset();
  }

  Serial.println("\nWiFi connected!");
  Serial.print("ESP32 IP: ");
  Serial.println(WiFi.localIP());
}

// Syncs UTC time via NTP so TLS certificate validity dates can be verified
void syncTime() {
  Serial.print("Syncing time via NTP");
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");

  for (int i = 0; i < 20; i++) {
    if (time(nullptr) > 1700000000) {
      Serial.println(" done!");
      return;
    }
    delay(250);
    Serial.print(".");
  }
  Serial.println(" skipped (offline LAN).");
}

// Prints a message to Serial and publishes it to the status topic
void logStatus(const String& msg) {
  Serial.println(msg);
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

  Serial.printf("Message arrived [%s]: %s\n", topic, message.c_str());

  if (message == "ON" || message == "1" || message == "TRUE") {
    digitalWrite(LED_PIN, HIGH);
    logStatus("LED turned ON");
  } else if (message == "OFF" || message == "0" || message == "FALSE") {
    digitalWrite(LED_PIN, LOW);
    logStatus("LED turned OFF");
  } else {
    logStatus("Unknown command. Send ON/OFF or 1/0.");
  }
}

// Connects to the laptop's Mosquitto broker over TLS (port 8883) and subscribes
void connectMQTT() {
  while (!mqtt.connected()) {
    if (WiFi.status() != WL_CONNECTED) {
      return;
    }

    Serial.printf("Connecting to Mosquitto TLS (%s:%u)... ",
                  creds.mqttHost.c_str(), MQTT_PORT);

    bool ok = mqtt.connect(MQTT_CLIENT_ID,
                           creds.mqttUser.c_str(),
                           creds.mqttPass.c_str());
    if (ok) {
      Serial.println("connected!");
      mqtt.subscribe(MQTT_CONTROL_TOPIC);
      Serial.printf("Subscribed to topic: %s\n", MQTT_CONTROL_TOPIC);
      logStatus("ESP32 connected");
    } else {
      Serial.printf("failed (rc=%d). Retrying in 3s... (type RESET to re-enter creds)\n",
                    mqtt.state());
      for (int i = 0; i < 30; i++) {
        checkSerialReset();
        delay(100);
      }
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  // Load encrypted credentials from NVS, or run first-time Serial setup
  if (!NvsCreds::load(creds)) {
    provisionFromSerial();
  } else {
    Serial.println("Loaded encrypted credentials from NVS.");
    Serial.println("Type RESET in Serial Monitor anytime to clear and re-enter them.");
  }

  setupWiFi();
  syncTime();

  // Pin our Root CA certificate so the ESP32 verifies the Mosquitto TLS server
  tlsClient.setCACert(CA_CERT);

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
}
