#include <WiFi.h>
#include <PubSubClient.h>

// WiFi credentials (replace with your network details)
const char* WIFI_SSID     = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";

// MQTT Broker configuration (matches system architecture & MQTTX config)
const char* MQTT_BROKER        = "broker.emqx.io";
const int   MQTT_PORT          = 1883;
const char* MQTT_TOPIC         = "esp32/led";         // Subscribe topic for commands
const char* MQTT_PUBLISH_TOPIC = "esp32/led/status";  // Publish topic for output messages

// Hardware pin for the LED (GPIO 2 is the built-in LED on most ESP32 DevKit boards)
const int LED_PIN = 2;

// Networking and MQTT client instances
WiFiClient espClient;
PubSubClient mqttClient(espClient);

// Prints a message to the Serial Monitor and publishes it over MQTT if connected
void logMessage(const String& msg) {
  Serial.println(msg);
  if (mqttClient.connected()) {
    mqttClient.publish(MQTT_PUBLISH_TOPIC, msg.c_str());
  }
}

// Connects the ESP32 to the configured WiFi network
void setup_wifi() {
  delay(10);
  Serial.println();
  Serial.print("Connecting to WiFi: ");
  Serial.println(WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();
  Serial.println("WiFi connected!");
  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());
}

// Callback triggered whenever a message arrives on a subscribed MQTT topic
void mqtt_callback(char* topic, byte* payload, unsigned int length) {
  String message;
  for (unsigned int i = 0; i < length; i++) {
    message += (char)payload[i];
  }
  message.trim();
  message.toUpperCase();

  logMessage("Message arrived [" + String(topic) + "]: " + message);

  if (message == "ON" || message == "1" || message == "TRUE") {
    digitalWrite(LED_PIN, HIGH);
    logMessage("LED turned ON");
  } else if (message == "OFF" || message == "0" || message == "FALSE") {
    digitalWrite(LED_PIN, LOW);
    logMessage("LED turned OFF");
  } else {
    logMessage("Unknown command. Send ON/OFF or 1/0.");
  }
}

// Reconnects to the EMQX broker if the connection drops
void reconnect() {
  while (!mqttClient.connected()) {
    if (WiFi.status() != WL_CONNECTED) {
      setup_wifi();
    }

    Serial.print("Attempting MQTT connection to ");
    Serial.print(MQTT_BROKER);
    Serial.print("...");

    // Build a unique Client ID using the ESP32 chip ID to avoid collisions on the public broker
    String clientId = "esp32_led_" + String((uint32_t)(ESP.getEfuseMac() & 0xFFFFFFFF), HEX);

    if (mqttClient.connect(clientId.c_str())) {
      Serial.println("connected!");
      logMessage("MQTT connected! Client ID: " + clientId);

      mqttClient.subscribe(MQTT_TOPIC);
      logMessage("Subscribed to topic: " + String(MQTT_TOPIC));
    } else {
      Serial.print("failed, rc=");
      Serial.print(mqttClient.state());
      Serial.println(" — retrying in 4 seconds...");
      delay(4000);
    }
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);

  setup_wifi();

  mqttClient.setServer(MQTT_BROKER, MQTT_PORT);
  mqttClient.setKeepAlive(60);
  mqttClient.setCallback(mqtt_callback);
}

void loop() {
  if (!mqttClient.connected()) {
    reconnect();
  }
  mqttClient.loop();
}
