# ESP32 MQTT LED Control — Bidirectional Publisher & Subscriber (`v1.1`)

![Version](https://img.shields.io/badge/Version-v1.1-blue)
![Broker](https://img.shields.io/badge/Broker-EMQX%20Cloud%20(1883)-orange)
![Role](https://img.shields.io/badge/ESP32%20Role-Subscriber%20%2B%20Publisher-green)

Upgrade to `v1` that turns the ESP32 into a **bidirectional MQTT client**—acting as both a **Subscriber** (receiving LED commands) and a **Publisher** (sending real-time acknowledgments, connection events, and error messages back over MQTT in addition to the USB Serial Monitor).

> For detailed technical documentation, see [`DOCUMENTATION.md`](DOCUMENTATION.md) and the line-by-line diff walkthrough in [`CODE_EXPLANATION.md`](CODE_EXPLANATION.md).

---

## What's New in `v1.1`

- **ESP32 as an MQTT Publisher:** Added a dedicated outbound status topic (`esp32/led/status`) so remote clients (MQTTX) see live feedback without needing a USB connection.
- **Dual-Output Logging Helper (`logMessage`):** Simultaneously prints operational logs to `Serial` and publishes them to `esp32/led/status` whenever the MQTT session is active.
- **Echo-Loop Prevention:** Separates command input (`esp32/led`) from status output (`esp32/led/status`) so the ESP32 never subscribes to its own published logs.

---

## System Architecture

```mermaid
flowchart LR
    subgraph Laptop["Operator Laptop"]
        MQTTX["MQTTX Client\n(Publisher + Subscriber)"]
    end

    EMQX["EMQX Public Broker\nbroker.emqx.io:1883\n(Plain TCP, Anonymous)"]

    subgraph Local["Local Network & Hardware"]
        Router["2.4 GHz Wi-Fi Router"]
        ESP32["ESP32 DevKit\n(Subscriber + Publisher)"]
        LED(("LED\nGPIO 2"))
        Serial["USB Serial Monitor\n(115200 baud)"]
    end

    MQTTX -- "Publish Commands\nesp32/led" --> EMQX
    EMQX -- "Deliver Commands\nesp32/led" --> Router
    Router --> ESP32
    ESP32 -- "Publish Status Logs\nesp32/led/status" --> Router
    Router --> EMQX
    EMQX -- "Deliver Status Logs\nesp32/led/status" --> MQTTX
    ESP32 -- "digitalWrite(HIGH/LOW)" --> LED
    ESP32 -. "Mirrored Local Logs" .-> Serial
```

---

## Project Structure

```text
v1.1/
├── MQTT/
│   └── MQTT.ino            # ESP32 Arduino sketch (bidirectional EMQX subscriber + publisher)
├── CODE_EXPLANATION.md     # Line-by-line explanation of publisher additions
├── DOCUMENTATION.md        # Comprehensive technical documentation
└── README.md               # This file
```

---

## MQTT Topics & Published Events

| Direction | Topic | Payloads |
| :--- | :--- | :--- |
| **Subscribe (Commands)** | `esp32/led` | `ON` / `1` / `TRUE`, `OFF` / `0` / `FALSE` |
| **Publish (Status / Logs)** | `esp32/led/status` | Connection announcements, received command echoes, LED state confirmations, invalid command errors |

### Messages Published to `esp32/led/status`

| Event | Published Payload |
| :--- | :--- |
| Broker connected | `MQTT connected! Client ID: esp32_led_<hex>` |
| Topic subscribed | `Subscribed to topic: esp32/led` |
| Message received | `Message arrived [esp32/led]: <COMMAND>` |
| LED turned ON | `LED turned ON` |
| LED turned OFF | `LED turned OFF` |
| Invalid command | `Unknown command. Send ON/OFF or 1/0.` |

---

## Prerequisites

1. **Arduino IDE** with the **ESP32** board package (`esp32` by Espressif Systems).
2. **PubSubClient** library (by Nick O'Leary).
3. **MQTTX** (Desktop or CLI) on your laptop.

---

## Setup & Testing

### 1. Configure & Flash the ESP32
1. Open [`MQTT/MQTT.ino`](MQTT/MQTT.ino) in Arduino IDE.
2. Set your 2.4 GHz `WIFI_SSID` and `WIFI_PASSWORD`.
3. Upload to your ESP32 (Serial Monitor at **`115200` baud** is now optional for monitoring).

### 2. Subscribe & Control in MQTTX
1. Connect MQTTX to `mqtt://broker.emqx.io:1883` (no TLS, no username/password).
2. **Add a Subscription** in MQTTX for **`esp32/led/status`**.
3. **Publish** to **`esp32/led`**:
   - Send `ON` → LED turns **ON**, and MQTTX receives:
     - `Message arrived [esp32/led]: ON`
     - `LED turned ON`
   - Send `OFF` → LED turns **OFF**, and MQTTX receives:
     - `Message arrived [esp32/led]: OFF`
     - `LED turned OFF`
   - Send `TEST` → MQTTX receives `Unknown command. Send ON/OFF or 1/0.`.

---

## Troubleshooting

| Issue | Fix |
| :--- | :--- |
| No status messages appear in MQTTX | Verify MQTTX is subscribed to **`esp32/led/status`** (not just publishing to `esp32/led`). |
| Infinite message loop if topics are edited | Keep `MQTT_TOPIC` and `MQTT_PUBLISH_TOPIC` distinct; never publish to the same topic the ESP32 subscribes to. |
| `failed, rc=-2` on Serial Monitor | Check 2.4 GHz Wi-Fi connectivity and ensure outbound TCP port `1883` is open. |

---

## Limitations & Next Version

- Still uses an unencrypted public cloud broker (`broker.emqx.io:1883`) with anonymous access and hardcoded Wi-Fi credentials.
- See **[`v2`](../v2/README.md)** for local Mosquitto hosting, TLS 1.2+ encryption, username/password auth, and AES-128-CTR encrypted NVS storage.
