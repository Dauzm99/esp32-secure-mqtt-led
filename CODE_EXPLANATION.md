# Line-by-Line Explanation of MQTT Publisher Changes (`MQTT.ino`)

This document explains every line of code added or modified in `MQTT.ino` to turn the ESP32 into an MQTT publisher (sending output messages to MQTTX in addition to the Serial Monitor).

---

## 1. MQTT Topic Configuration (Lines 9–12)

```cpp
const char* MQTT_BROKER        = "broker.emqx.io";
const int   MQTT_PORT          = 1883;
const char* MQTT_TOPIC         = "esp32/led";         // Subscribe topic for commands
const char* MQTT_PUBLISH_TOPIC = "esp32/led/status";  // Publish topic for output messages
```

- **Line 9–10 (`MQTT_BROKER`, `MQTT_PORT`)**: Kept the existing broker address (`broker.emqx.io`) and standard unencrypted MQTT port (`1883`), aligned with the added spacing.
- **Line 11 (`MQTT_TOPIC`)**: Kept `"esp32/led"` as the **subscribe** topic where the ESP32 listens for incoming LED commands (`ON`, `OFF`, `1`, `0`, etc.).
- **Line 12 (`MQTT_PUBLISH_TOPIC`)**: Added a separate **publish** topic `"esp32/led/status"` for outgoing status/log messages.
  - **Why a separate topic?** If the ESP32 published its output to `"esp32/led"` (the same topic it subscribes to), it would receive its own output messages, treat them as unknown commands, publish `"Unknown command..."`, receive that again, and enter an infinite loop.

---

## 2. Helper Function `logMessage` (Lines 21–27)

```cpp
// Prints a message to the Serial Monitor and publishes it over MQTT if connected
void logMessage(const String& msg) {
  Serial.println(msg);
  if (mqttClient.connected()) {
    mqttClient.publish(MQTT_PUBLISH_TOPIC, msg.c_str());
  }
}
```

- **Line 21**: Comment describing the purpose of the helper function.
- **Line 22 (`void logMessage(const String& msg)`)**: Defines a function that takes a message string by constant reference (`const String&`) so it does not copy the string unnecessarily in memory.
- **Line 23 (`Serial.println(msg);`)**: Prints the message followed by a newline to the USB Serial Monitor, preserving the original serial logging behavior.
- **Line 24 (`if (mqttClient.connected()) {`)**: Checks whether the ESP32 currently has an active connection to the MQTT broker before attempting to publish.
- **Line 25 (`mqttClient.publish(MQTT_PUBLISH_TOPIC, msg.c_str());`)**: Publishes the message to `"esp32/led/status"`. `msg.c_str()` converts the Arduino `String` object into a C-style character array (`const char*`), which is the format `PubSubClient::publish()` expects.
- **Line 26–27 (`}` / `}`)**: Closes the `if` block and the `logMessage` function.

---

## 3. Publishing Incoming Command & LED State Logs in `mqtt_callback` (Lines 59–69)

```cpp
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
```

- **Line 59**: Replaces four separate `Serial.print` / `Serial.println` calls with a single `logMessage(...)` call. `String(topic)` converts the C-string `topic` into an Arduino `String` so it can be concatenated into `"Message arrived [esp32/led]: <message>"`, which is then printed to Serial and published to `"esp32/led/status"`.
- **Line 63 (`logMessage("LED turned ON");`)**: Replaces `Serial.println("LED turned ON");` so both the Serial Monitor and MQTTX receive confirmation when the LED is turned on.
- **Line 66 (`logMessage("LED turned OFF");`)**: Replaces `Serial.println("LED turned OFF");` so both the Serial Monitor and MQTTX receive confirmation when the LED is turned off.
- **Line 68 (`logMessage("Unknown command. Send ON/OFF or 1/0.");`)**: Replaces `Serial.println(...)` so invalid payloads are also reported over MQTT.

---

## 4. Publishing Connection & Subscription Status in `reconnect` (Lines 86–92)

```cpp
    if (mqttClient.connect(clientId.c_str())) {
      Serial.println("connected!");
      logMessage("MQTT connected! Client ID: " + clientId);

      mqttClient.subscribe(MQTT_TOPIC);
      logMessage("Subscribed to topic: " + String(MQTT_TOPIC));
    } else {
```

- **Line 88 (`logMessage("MQTT connected! Client ID: " + clientId);`)**: Replaces the two-line `Serial.print("Client ID: "); Serial.println(clientId);` with `logMessage(...)`. Now that `mqttClient.connect(...)` has succeeded, the ESP32 announces its connection and unique `clientId` on both Serial and `"esp32/led/status"`.
- **Line 91 (`logMessage("Subscribed to topic: " + String(MQTT_TOPIC));`)**: Replaces `Serial.print("Subscribed to topic: "); Serial.println(MQTT_TOPIC);` with `logMessage(...)`, confirming over Serial and MQTTX that the ESP32 is actively subscribed to `"esp32/led"`.
