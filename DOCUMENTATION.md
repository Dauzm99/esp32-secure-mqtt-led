# ESP32 MQTT LED Control — Version 1.1 (`v1.1`) Documentation

## 1. Overview

**Version 1.1 (`v1.1`)** upgrades the ESP32 from a unidirectional subscriber into a **bidirectional MQTT client (both Subscriber and Publisher)**.

In `v1`, all operational logs (connection confirmations, received commands, LED state transitions, and invalid command errors) were visible only on the local USB Serial Monitor. In `v1.1`, the ESP32 simultaneously prints every operational log to the Serial Monitor **and** publishes it over MQTT to a dedicated status topic (`esp32/led/status`). This enables remote operators using **MQTTX** to receive real-time acknowledgments and telemetry without needing a USB cable connected to the board.

### What Changed from `v1` → `v1.1`
- Added a dedicated publish topic: `MQTT_PUBLISH_TOPIC = "esp32/led/status"`.
- Introduced a centralized dual-output helper function: `logMessage(const String& msg)`.
- Routed all MQTT connection, subscription, command receipt, LED state change, and error messages through `logMessage()`.

---

## 2. System Architecture

```mermaid
flowchart LR
    subgraph Laptop["Operator Laptop"]
        MQTTX["MQTTX Client\n(Publisher + Subscriber)"]
    end

    subgraph Cloud["Public Internet"]
        EMQX["EMQX Public Broker\nbroker.emqx.io:1883\n(Plain TCP, Anonymous)"]
    end

    subgraph Local["Local Network & Hardware"]
        Router["Wi-Fi Router\n(2.4 GHz)"]
        ESP32["ESP32 DevKit\n(Subscriber + Publisher)\nPubSubClient"]
        LED(("LED\nGPIO 2"))
        Serial["USB Serial Monitor\n(115200 baud)"]
    end

    MQTTX -- "Publish Commands\nTopic: esp32/led" --> EMQX
    EMQX -- "Deliver Commands\nTopic: esp32/led" --> Router
    Router --> ESP32
    ESP32 -- "Publish Status Logs\nTopic: esp32/led/status" --> Router
    Router --> EMQX
    EMQX -- "Deliver Status Logs\nTopic: esp32/led/status" --> MQTTX
    ESP32 -- "digitalWrite(HIGH/LOW)" --> LED
    ESP32 -. "Mirrored Local Logs" .-> Serial
```

---

## 3. Directory & File Structure

```text
v1.1/
├── MQTT/
│   └── MQTT.ino            # ESP32 Arduino sketch (bidirectional EMQX subscriber + publisher)
├── CODE_EXPLANATION.md     # Line-by-line diff explanation of publisher additions
└── DOCUMENTATION.md        # This comprehensive technical documentation
```

---

## 4. MQTT Topic Design & Loop Prevention

### Topic Map

| Direction | Constant | Topic | Purpose |
| :--- | :--- | :--- | :--- |
| **Inbound (ESP32 Subscribes)** | `MQTT_TOPIC` | `esp32/led` | Receives control commands (`ON`, `OFF`, `1`, `0`, `TRUE`, `FALSE`) |
| **Outbound (ESP32 Publishes)** | `MQTT_PUBLISH_TOPIC` | `esp32/led/status` | Broadcasts acknowledgments, connection events, and error logs |

### Why Separate Topics Are Mandatory
If the ESP32 published its status messages back onto `esp32/led` (the same topic it subscribes to), the broker would immediately reflect those messages back to the ESP32:
1. ESP32 publishes `"LED turned ON"` to `esp32/led`.
2. ESP32 receives `"LED turned ON"` in `mqtt_callback()`.
3. `mqtt_callback()` treats it as an unrecognized command and publishes `"Unknown command. Send ON/OFF or 1/0."`.
4. The cycle repeats indefinitely, creating a **publish-subscribe feedback storm**.

Separating command input (`esp32/led`) from telemetry output (`esp32/led/status`) cleanly eliminates self-triggering loops.

---

## 5. Firmware Design & Key Additions

### 5.1 Centralized Dual-Output Helper: `logMessage()`
```cpp
void logMessage(const String& msg) {
  Serial.println(msg);
  if (mqttClient.connected()) {
    mqttClient.publish(MQTT_PUBLISH_TOPIC, msg.c_str());
  }
}
```
- **Pass-by-const-reference (`const String&`):** Avoids unnecessary heap allocations and string copies on the ESP32.
- **Connection Guard (`mqttClient.connected()`):** Ensures `publish()` is only attempted when an active broker session exists, preventing silent failures or dropped packets during reconnects.
- **C-string Conversion (`msg.c_str()`):** Adapts Arduino `String` to the `const char*` signature required by `PubSubClient::publish()`.

### 5.2 Outbound Status Events Published to `esp32/led/status`

| Trigger Location | Published Payload | Description |
| :--- | :--- | :--- |
| `reconnect()` (on connect) | `MQTT connected! Client ID: esp32_led_<hex>` | Announces ESP32 online presence and unique MAC-derived Client ID |
| `reconnect()` (on subscribe) | `Subscribed to topic: esp32/led` | Confirms the ESP32 is ready to accept commands |
| `mqtt_callback()` (on receive) | `Message arrived [esp32/led]: <CMD>` | Echoes normalized incoming command for remote auditability |
| `mqtt_callback()` (`ON`/`1`/`TRUE`) | `LED turned ON` | Confirms `GPIO 2` driven `HIGH` |
| `mqtt_callback()` (`OFF`/`0`/`FALSE`) | `LED turned OFF` | Confirms `GPIO 2` driven `LOW` |
| `mqtt_callback()` (other) | `Unknown command. Send ON/OFF or 1/0.` | Reports malformed or unsupported payload |

> **Note:** Early boot and Wi-Fi connection logs inside `setup_wifi()` and pre-connect retry logs inside `reconnect()` remain `Serial`-only because the MQTT session is not yet established at those stages.

---

## 6. Setup, Flashing & Testing Guide

### Deployment Steps
1. Open `v1.1/MQTT/MQTT.ino` in Arduino IDE.
2. Update `WIFI_SSID` and `WIFI_PASSWORD` for your 2.4 GHz Wi-Fi network.
3. Upload to the ESP32 and optionally open Serial Monitor at **`115200` baud**.
4. In **MQTTX**, connect to `mqtt://broker.emqx.io:1883`.
5. **Subscribe** in MQTTX to `esp32/led/status`.
6. Reset the ESP32 (or reconnect) and observe the live status messages arriving in MQTTX:
   - `MQTT connected! Client ID: esp32_led_...`
   - `Subscribed to topic: esp32/led`
7. **Publish** commands to `esp32/led`:
   - Send `ON` → MQTTX receives `Message arrived [esp32/led]: ON` and `LED turned ON`.
   - Send `OFF` → MQTTX receives `Message arrived [esp32/led]: OFF` and `LED turned OFF`.
   - Send `HELLO` → MQTTX receives `Message arrived [esp32/led]: HELLO` and `Unknown command. Send ON/OFF or 1/0.`.

---

## 7. Limitations & Motivation for Next Version (`v2`)

While `v1.1` solves remote observability, all major security and infrastructure limitations from `v1` remain:
- **Public Cloud Dependency:** Relies on `broker.emqx.io` over the public internet; anyone can subscribe to `esp32/led/status` or publish to `esp32/led`.
- **Unencrypted Transport:** Plaintext MQTT on port `1883` exposes all traffic.
- **No Access Control:** Anonymous connections are allowed with no username/password verification.
- **Hardcoded Secrets:** Wi-Fi credentials remain embedded in plaintext inside `MQTT.ino`.

**Version 2 (`v2`)** addresses all four issues by migrating to a local TLS-encrypted Mosquitto broker with password authentication and AES-128-CTR encrypted NVS credential storage.
