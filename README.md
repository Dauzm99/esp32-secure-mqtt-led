# ESP32 MQTT LED Control — Cloud EMQX Subscriber (`v1`)

![Version](https://img.shields.io/badge/Version-v1-blue)
![Broker](https://img.shields.io/badge/Broker-EMQX%20Cloud%20(1883)-orange)
![Role](https://img.shields.io/badge/ESP32%20Role-Subscriber-lightgrey)

Baseline ESP32 IoT project for controlling an LED remotely over Wi-Fi using the **MQTT** protocol and the public **EMQX Cloud Broker** (`broker.emqx.io`). Commands (`ON` / `OFF`) are published from **MQTTX** on a laptop and received by the ESP32 to toggle **GPIO 2**, with diagnostic output printed to the USB Serial Monitor.

> For deep technical details, see [`DOCUMENTATION.md`](DOCUMENTATION.md) and the line-by-line walkthrough in [`MQTT_Explanation.md`](MQTT_Explanation.md).

---

## Features

- **Cloud MQTT Communication:** Connects to the public EMQX broker (`broker.emqx.io`) on standard TCP port `1883`.
- **Flexible Command Parsing:** Case-insensitive, whitespace-trimmed handling for `ON` / `1` / `TRUE` and `OFF` / `0` / `FALSE`.
- **Collision-Free Client ID:** Generates a unique MQTT Client ID (`esp32_led_<mac_hex>`) from the ESP32's hardware eFuse MAC address.
- **Automatic Recovery:** Reconnects automatically to Wi-Fi and EMQX every `4` seconds if either connection drops, with a `60`-second MQTT keep-alive interval.

---

## System Architecture

```mermaid
flowchart LR
    subgraph Laptop["Operator Laptop"]
        MQTTX["MQTTX Client\n(Publisher — MQTT 5.0)"]
    end

    EMQX["EMQX Public Broker\nbroker.emqx.io:1883\n(Plain TCP, Anonymous)"]

    subgraph Local["Local Network & Hardware"]
        Router["2.4 GHz Wi-Fi Router"]
        ESP32["ESP32 DevKit\n(Subscriber — MQTT 3.1.1)"]
        LED(("LED\nGPIO 2"))
        Serial["USB Serial Monitor\n(115200 baud)"]
    end

    MQTTX -- "Publish ON / OFF\nTopic: esp32/led" --> EMQX
    EMQX -- "Deliver\nTopic: esp32/led" --> Router
    Router --> ESP32
    ESP32 -- "digitalWrite(HIGH/LOW)" --> LED
    ESP32 -. "Local Logs Only" .-> Serial
```

![System Architecture](sys_architeture.png)

> **MQTT Protocol Note:** MQTTX uses MQTT `5.0` while `PubSubClient` uses MQTT `3.1.1`. `broker.emqx.io` bridges both versions transparently.

---

## Project Structure

```text
v1/
├── MQTT/
│   └── MQTT.ino            # ESP32 Arduino sketch (Wi-Fi + EMQX subscriber + GPIO 2 control)
├── MQTT_Explanation.md     # Line-by-line explanation of MQTT.ino
├── DOCUMENTATION.md        # Detailed technical documentation
├── sys_architeture.png     # System architecture diagram
├── mqttx.png               # Reference MQTTX configuration screenshot
└── README.md               # This file
```

---

## Hardware Requirements

- **ESP32 DevKit** board (connected via USB)
- **LED:** Uses the built-in LED on **`GPIO 2`** by default (or an external LED + current-limiting resistor wired between `GPIO 2` and `GND`)

---

## Prerequisites

1. **Arduino IDE** with the **ESP32** board package (`esp32` by Espressif Systems) installed via **Boards Manager**.
2. **PubSubClient** library (by Nick O'Leary) installed via **Library Manager**.
3. **MQTTX** (Desktop or CLI) installed on your laptop.

---

## Setup & Usage

### 1. Configure & Flash the ESP32
1. Open [`MQTT/MQTT.ino`](MQTT/MQTT.ino) in Arduino IDE.
2. Update the Wi-Fi credentials at the top of the file:
   ```cpp
   const char* WIFI_SSID     = "YOUR_WIFI_SSID";
   const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
   ```
3. Select your ESP32 board and serial port, then click **Upload**.
4. Open **Serial Monitor** at **`115200` baud** and verify:
   ```text
   WiFi connected!
   IP address: 192.168.x.x
   Attempting MQTT connection to broker.emqx.io...connected!
   Client ID: esp32_led_xxxxxxxx
   Subscribed to topic: esp32/led
   ```

### 2. Configure MQTTX
Create a connection matching [`mqttx.png`](mqttx.png):

| Setting | Value |
| :--- | :--- |
| **Protocol** | `mqtt://` |
| **Host** | `broker.emqx.io` |
| **Port** | `1883` |
| **SSL / TLS** | Off |
| **Username / Password** | *(leave empty)* |
| **Keep Alive** | `60` s |
| **Auto Reconnect** | `4000` ms |
| **Publish Topic** | `esp32/led` |

### 3. Test LED Control

| Publish to `esp32/led` | ESP32 GPIO 2 Action | Serial Monitor Output |
| :--- | :--- | :--- |
| `ON`, `1`, or `TRUE` | `HIGH` (LED ON) | `LED turned ON` |
| `OFF`, `0`, or `FALSE` | `LOW` (LED OFF) | `LED turned OFF` |
| Any other payload | Unchanged | `Unknown command. Send ON/OFF or 1/0.` |

---

## Troubleshooting

| Issue | Fix |
| :--- | :--- |
| ESP32 stuck printing `.` during Wi-Fi connect | ESP32 only supports **2.4 GHz** Wi-Fi (not 5 GHz). Double-check `WIFI_SSID` and `WIFI_PASSWORD`. |
| `failed, rc=-2` | Network connection to `broker.emqx.io:1883` failed. Confirm internet access and that port `1883` isn't blocked by your network firewall. |
| LED toggles unexpectedly | `broker.emqx.io` is a public broker—anyone publishing to `esp32/led` can trigger your board. Customize the topic or upgrade to [`v2`](../v2/README.md). |

---

## Limitations & Next Version

- **Unidirectional Only:** MQTTX receives no confirmation from the ESP32 (resolved in **[`v1.1`](../v1.1/README.md)**).
- **No Encryption / Hardcoded Secrets:** Plaintext TCP on a public broker with Wi-Fi credentials in source code (resolved in **[`v2`](../v2/README.md)**).
