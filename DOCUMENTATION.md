# ESP32 MQTT LED Control — Version 1 (`v1`) Documentation

## 1. Overview

**Version 1 (`v1`)** establishes the foundational IoT communication pipeline for remotely controlling an LED on an **ESP32** microcontroller over the internet using the **MQTT** (Message Queuing Telemetry Transport) protocol.

In this baseline release, the ESP32 connects to a local 2.4 GHz Wi-Fi network, establishes a plaintext TCP connection to the public **EMQX Cloud Broker** (`broker.emqx.io`), and operates strictly as an **MQTT Subscriber**. A human operator uses a desktop MQTT client (**MQTTX**) on a laptop to publish control commands (`ON` / `OFF`) to a shared topic, which the broker routes to the ESP32 to toggle **GPIO 2**. All diagnostic feedback is output locally over USB to the Arduino **Serial Monitor**.

### Key Characteristics
- **Broker Architecture:** Public Cloud MQTT Broker (`broker.emqx.io`, port `1883`).
- **Communication Direction:** Unidirectional (Laptop/MQTTX → Broker → ESP32).
- **Transport Security:** Plaintext TCP (`mqtt://`), no TLS encryption, anonymous broker authentication.
- **Credential Storage:** Hardcoded directly in `MQTT/MQTT.ino`.
- **Hardware Interface:** Single digital output (`GPIO 2` — ESP32 onboard LED or external LED).

---

## 2. System Architecture

```mermaid
flowchart LR
    subgraph Laptop["Operator Laptop"]
        MQTTX["MQTTX Client\n(Publisher)\nMQTT 5.0"]
    end

    subgraph Cloud["Public Internet"]
        EMQX["EMQX Public Broker\nbroker.emqx.io:1883\n(Plain TCP, Anonymous)"]
    end

    subgraph Local["Local Network & Hardware"]
        Router["Wi-Fi Router\n(2.4 GHz)"]
        ESP32["ESP32 DevKit\n(Subscriber)\nPubSubClient (MQTT 3.1.1)"]
        LED(("LED\nGPIO 2"))
        Serial["USB Serial Monitor\n(115200 baud)"]
    end

    MQTTX -- "Publish 'ON' / 'OFF'\nTopic: esp32/led" --> EMQX
    EMQX -- "Route Message\nTopic: esp32/led" --> Router
    Router --> ESP32
    ESP32 -- "digitalWrite(HIGH/LOW)" --> LED
    ESP32 -. "Local Logs Only" .-> Serial
```

> **Protocol Interoperability Note:** MQTTX connects using MQTT `5.0`, whereas Arduino's `PubSubClient` library implements MQTT `3.1.1`. `broker.emqx.io` transparently bridges messages between MQTT 5.0 publishers and MQTT 3.1.1 subscribers.

---

## 3. Directory & File Structure

```text
v1/
├── MQTT/
│   └── MQTT.ino            # ESP32 Arduino sketch (Wi-Fi + EMQX subscriber + GPIO 2 control)
├── MQTT_Explanation.md     # Line-by-line walkthrough of MQTT.ino
├── sys_architeture.png     # Visual system architecture diagram
├── mqttx.png               # Reference screenshot of MQTTX connection settings
└── DOCUMENTATION.md        # This comprehensive technical documentation
```

---

## 4. Hardware Specification

| Component | Pin / Parameter | Details |
| :--- | :--- | :--- |
| **Microcontroller** | ESP32 DevKit | 2.4 GHz Wi-Fi Station (`WIFI_STA`) mode |
| **LED Output** | `GPIO 2` (`LED_PIN`) | Configured as `OUTPUT`, initialized `LOW` (OFF) on boot. Maps to the built-in blue LED on most ESP32 DevKit boards; can also drive an external LED via a current-limiting resistor to `GND`. |
| **Debug Interface** | USB UART (`Serial`) | `115200` baud |

---

## 5. Configuration & MQTT Protocol Specification

### Network & Broker Constants (`MQTT/MQTT.ino`)

| Constant | Value | Purpose |
| :--- | :--- | :--- |
| `WIFI_SSID` | Hardcoded string | Target 2.4 GHz Wi-Fi network name |
| `WIFI_PASSWORD` | Hardcoded string | Target Wi-Fi network password |
| `MQTT_BROKER` | `"broker.emqx.io"` | Public EMQX broker hostname |
| `MQTT_PORT` | `1883` | Standard unencrypted MQTT TCP port |
| `MQTT_TOPIC` | `"esp32/led"` | Subscribed topic for incoming LED commands |
| `LED_PIN` | `2` | GPIO pin driving the LED |
| Keep-Alive | `60` seconds | Configured via `mqttClient.setKeepAlive(60)` |
| Reconnect Interval | `4000` ms | Delay between failed broker connection retries |

### Client ID Generation
To prevent client ID collisions on the shared public broker (`broker.emqx.io`), the ESP32 derives a unique Client ID from the lower 32 bits of its hardware eFuse MAC address:

```cpp
String clientId = "esp32_led_" + String((uint32_t)(ESP.getEfuseMac() & 0xFFFFFFFF), HEX);
```

### Supported Command Payloads (`esp32/led`)
Incoming payloads are decoded byte-by-byte into an Arduino `String`, stripped of leading/trailing whitespace (`trim()`), and converted to uppercase (`toUpperCase()`):

| Incoming Payload (case-insensitive) | GPIO Action | Serial Monitor Output |
| :--- | :--- | :--- |
| `ON`, `1`, `TRUE` | `digitalWrite(LED_PIN, HIGH)` | `LED turned ON` |
| `OFF`, `0`, `FALSE` | `digitalWrite(LED_PIN, LOW)` | `LED turned OFF` |
| Any other string | No GPIO change | `Unknown command. Send ON/OFF or 1/0.` |

---

## 6. Firmware Architecture & Execution Flow

### Function Breakdown

1. **`setup()`**
   - Initializes UART Serial at `115200` baud.
   - Configures `LED_PIN` (GPIO 2) as `OUTPUT` and sets it `LOW`.
   - Calls `setup_wifi()` to join the local Wi-Fi network.
   - Configures `PubSubClient` with broker address/port (`setServer`), 60 s keep-alive (`setKeepAlive`), and message handler (`setCallback(mqtt_callback)`).

2. **`setup_wifi()`**
   - Switches Wi-Fi to Station mode (`WiFi.mode(WIFI_STA)`) and calls `WiFi.begin(...)`.
   - Blocks in a `while (WiFi.status() != WL_CONNECTED)` polling loop (500 ms intervals) printing `.` until connected, then prints the assigned local IPv4 address.

3. **`reconnect()`**
   - Loops while `!mqttClient.connected()`.
   - Verifies Wi-Fi is still connected (re-running `setup_wifi()` if dropped).
   - Generates the MAC-derived `clientId` and attempts an anonymous `mqttClient.connect(clientId.c_str())`.
   - On success: subscribes to `esp32/led` and logs status to Serial.
   - On failure: prints `mqttClient.state()` error code (`rc=...`) and waits `4000` ms before retrying.

4. **`mqtt_callback(char* topic, byte* payload, unsigned int length)`**
   - Reconstructs, trims, and uppercases the incoming payload.
   - Logs `Message arrived [esp32/led]: <PAYLOAD>` to Serial.
   - Evaluates the command and updates `LED_PIN` accordingly.

5. **`loop()`**
   - Checks `mqttClient.connected()`; invokes `reconnect()` if disconnected.
   - Calls `mqttClient.loop()` on every iteration to process incoming packets and maintain keep-alive pings.

---

## 7. Setup, Flashing & Testing Guide

### Prerequisites
- **Arduino IDE** with the `esp32` board package (by Espressif Systems).
- **Library:** `PubSubClient` by Nick O'Leary (install via Arduino Library Manager).
- **Client Tool:** MQTTX Desktop or CLI on your laptop.

### Deployment Steps
1. Open `v1/MQTT/MQTT.ino` in Arduino IDE.
2. Replace `WIFI_SSID` and `WIFI_PASSWORD` with your 2.4 GHz Wi-Fi credentials.
3. Select your ESP32 board and serial port, click **Upload**, and open Serial Monitor at **`115200` baud**.
4. Confirm Serial Monitor prints `WiFi connected!`, `connected!`, and `Subscribed to topic: esp32/led`.
5. Open **MQTTX** and create a connection:
   - **Protocol / Host / Port:** `mqtt://broker.emqx.io:1883`
   - **SSL/TLS:** Disabled
   - **Username / Password:** Empty
   - **Keep Alive:** `60` s | **Auto Reconnect:** `4000` ms
6. Publish `ON` (or `1`) to topic `esp32/led` → verify GPIO 2 LED turns **ON**.
7. Publish `OFF` (or `0`) to topic `esp32/led` → verify GPIO 2 LED turns **OFF**.

---

## 8. Limitations & Motivation for Next Version (`v1.1`)

- **No Remote Feedback (Blind Control):** The operator using MQTTX has no confirmation that the ESP32 actually received the command, executed it, or is even online—verification requires physically watching the LED or reading the USB Serial Monitor.
- **Public Shared Topic:** Anyone on `broker.emqx.io` publishing to `esp32/led` can toggle the LED.
- **No Encryption or Authentication:** Traffic travels unencrypted over the public internet on port `1883`, and Wi-Fi credentials are hardcoded in plaintext in source code.

These limitations directly motivate **v1.1** (bidirectional MQTT publishing) and **v2** (local TLS Mosquitto broker + encrypted NVS).
