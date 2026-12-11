# ESP32 MQTT LED Control — TLS Mosquitto, Encrypted NVS, GPIO Health Detection & Prod/Dev Modes (`v2.1`)

![Version](https://img.shields.io/badge/Version-v2.1-blue)
![Broker](https://img.shields.io/badge/Broker-Local%20Mosquitto%20(8883)-orange)
![Security](https://img.shields.io/badge/Security-TLS%201.2%2B%20%2B%20Encrypted%20NVS-green)
![Hardware](https://img.shields.io/badge/Diagnostics-GPIO%20Integrity%20Monitor-red)

Production-hardened ESP32 LED controller running against a **local server-side Mosquitto TLS broker (`MQTTS:8883`)** with **AES-128-CTR encrypted NVS**, **active 3-pin GPIO connection health detection** (published as retained messages on `led/integrity`), a **redesigned electrical sensing circuit**, and compile-time **Production vs. Development modes (`PRODUCTION_MODE`)**.

## Documentation Index

| Document | Description |
| :--- | :--- |
| **[Project Overview](PROJECT_OVERVIEW.md)** | High-level project evolution (`v1` → `v2.1`), version summaries, and feature comparison matrix. |
| **[Master Documentation](MASTER_DOCUMENTATION.md)** | End-to-end engineering documentation and milestone index across all four releases (`v1`, `v1.1`, `v2`, `v2.1`). |
| **[`v2.1` Technical Documentation](DOCUMENTATION.md)** | Detailed architecture, electrical circuit analysis, TLS/NVS design, and integrity state machine for `v2.1`. |
| **[Line-by-Line Code Explanation](CODE_EXPLANATION.md)** | Complete walkthrough of `MQTT.ino`, `nvs_creds.h`, `ca_cert.h`, `mosquitto.conf`, `generate_certs.sh`, and `diagram.json`. |

---

## Project Evolution (`v1` → `v2.1`)

This repository tracks the incremental progression from a basic public-cloud MQTT subscriber (`v1`) to a locally hosted, TLS-encrypted, NVS-secured, hardware-fault-detecting IoT node (`v2.1`). Each milestone is preserved via Git tags ([`v1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1), [`v1.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1.1), [`v2`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2), [`v2.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2.1)). See [`PROJECT_OVERVIEW.md`](PROJECT_OVERVIEW.md) and [`MASTER_DOCUMENTATION.md`](MASTER_DOCUMENTATION.md) for the standalone overview and master index.

```mermaid
flowchart LR
    V1["v1\nCloud EMQX (1883)\nSubscriber Only\nHardcoded Creds"]
    V11["v1.1\nCloud EMQX (1883)\nBidirectional Pub/Sub\n(esp32/led/status)"]
    V2["v2\nLocal Mosquitto (8883 TLS)\nServer-Side CA + User/Pass\nAES-128-CTR Encrypted NVS"]
    V21["v2.1\n3-Pin GPIO Health Circuit\nRetained led/integrity\nProd / Dev Build Modes"]

    V1 --> V11 --> V2 --> V21
```

### Feature Comparison Matrix

| Capability | `v1` | `v1.1` | `v2` | `v2.1` |
| :--- | :---: | :---: | :---: | :---: |
| **MQTT Broker** | Public EMQX (`broker.emqx.io`) | Public EMQX (`broker.emqx.io`) | Local Mosquitto (Arch Linux) | Local Mosquitto (Arch Linux) |
| **Transport & Port** | Plain TCP (`1883`) | Plain TCP (`1883`) | TLS 1.2+ / MQTTS (`8883`) | TLS 1.2+ / MQTTS (`8883`) |
| **Broker Verification** | None | None | Pinned Root CA (`ca_cert.h`) | Pinned Root CA (`ca_cert.h`) |
| **Broker Authentication** | Anonymous | Anonymous | Username + Password (`passwd`) | Username + Password (`passwd`) |
| **ESP32 MQTT Role** | Subscriber only | Subscriber + Publisher | Subscriber + Publisher | Subscriber + Publisher + Health Monitor |
| **Subscribe / Publish Topics** | `esp32/led` / *(Serial only)* | `esp32/led` / `esp32/led/status` | `led/control` / `led/status` | `led/control` / `led/status`, `led/integrity` (retained) |
| **Credential Storage** | Hardcoded plaintext | Hardcoded plaintext | AES-128-CTR Encrypted NVS | Hardened AES-128-CTR NVS + ASCII validation |
| **Provisioning & `RESET`** | Edit source & reflash | Edit source & reflash | First-boot Serial + `RESET` | Hardened Serial (`START`/`RESTART`) + non-blocking `RESET` |
| **GPIO Hardware Health Probe** | No | No | No | 3-pin sensing circuit, 4-step ~2.5 ms probe, 8 states |
| **Production / Dev Modes** | No | No | No | Yes (`PRODUCTION_MODE 1` / `0`) |

<details>
<summary>Summary of Key Milestones (<code>v1</code> → <code>v2.1</code>)</summary>

- **`v1` — Cloud MQTT Foundation:** Basic Wi-Fi Station connectivity and MQTT 3.1.1 control (`PubSubClient`) over `broker.emqx.io:1883`, MAC-derived Client ID (`esp32_led_<hex>`), `ON`/`OFF` payloads on `esp32/led` controlling `GPIO 2`, Serial Monitor logging only.
- **`v1.1` — Bidirectional Telemetry:** Added `esp32/led/status` and a `logMessage()` helper so connection events, subscriptions, received commands, LED state changes, and errors are published over MQTT alongside Serial logging, with loop-safe topic separation.
- **`v2` — Local TLS Broker & Encrypted NVS:** Migrated to a self-hosted Mosquitto broker (`mosquitto.conf`, `generate_certs.sh`, `passwd`) with Server-Side TLS 1.2+ (`MQTTS:8883`, pinned Root CA, username/password auth) and replaced hardcoded secrets with AES-128-CTR encrypted NVS (`nvs_creds.h`) provisioned interactively over Serial with runtime `RESET`.
- **`v2.1` — Hardware Integrity Monitoring & Production Hardening:** Redesigned the LED circuit into a 3-pin sensing topology (`GPIO 2`, open-drain `GPIO 18`, `ADC1_CH7` `GPIO 35`), added the ~`2.5 ms` 4-step probe with 3-sample debouncing publishing retained telemetry to `led/integrity`, and introduced `PRODUCTION_MODE` (`1` = Production, `0` = Development).

</details>

---

## What's New in `v2.1`

- **Active GPIO Connection Health Detection (`led/integrity`):** Runs a non-invasive ~`2.5 ms` 4-step electrical probe at boot and every `5000 ms` (non-blocking `millis()`), debounced across `3` consecutive matching checks (`CONFIRM_COUNT = 3`), and publishes confirmed health/fault states as **retained** MQTT messages.
- **Redesigned 3-Pin Sensing Circuit:** Uses **`GPIO 2`** (LED drive), **`GPIO 18`** (open-drain virtual GND), and **`GPIO 35`** (`ADC1_CH7` voltage/current sense) with `R1 = 330 Ω`, `R2 = 220 Ω`, and `R3 = 10 kΩ`.
- **Production & Development Build Modes (`PRODUCTION_MODE`):**
  - `PRODUCTION_MODE 1` *(current default in `MQTT/MQTT.ino`)*: Suppresses ESP-IDF logs and sensitive Serial telemetry, printing only `Online.` (or `Offline. Type RESET to reconfigure.`) while keeping first-boot NVS setup, runtime `RESET`, and encrypted MQTT active.
  - `PRODUCTION_MODE 0`: Full debug logs including mbedTLS error strings and per-probe `HW probe (mV)` ADC readings, while still never printing credentials.
- **Hardened NVS, Serial & Networking:** Printable-ASCII + null-byte NVS validation, `START`/`RESTART` provisioning prompts, line-ending-agnostic non-blocking `RESET`, `512`-byte MQTT packet buffer, and explicit `15 s` TLS/socket timeouts.

---

## System Architecture

```mermaid
flowchart TD
    subgraph Laptop["Your Arch Linux Laptop (<LAPTOP_LAN_IP>)"]
        MQTTX["MQTTX\n(Publisher / Subscriber)"]
        Mosquitto["Mosquitto Broker\n(TLS Port 8883 + Username/Password)"]
        MQTTX -- "MQTTS (TLS 1.2+)\nlocalhost:8883" --> Mosquitto
    end

    Router["Wi-Fi Router (LAN)"]

    subgraph ESP32["ESP32 DevKit (Subscriber + Integrity Monitor)"]
        NVS["Hardened Encrypted NVS\n(AES-128-CTR + ASCII Check)"]
        Client["WiFiClientSecure + PubSubClient\n(Verifies CA_CERT | 512B Buffer)"]
        GPIO["GPIO 2 (LED) + GPIO 18 (Open-Drain)\n+ GPIO 35 (ADC1_CH7 Sense)"]
        NVS -- "Decrypts Wi-Fi & MQTT creds\non boot" --> Client
        Client --> GPIO
    end

    LED(("External LED Circuit\nR1=330Ω | R2=220Ω | R3=10kΩ"))

    Mosquitto -- "Wi-Fi / TLS TCP\nled/control : ON / OFF" --> Router
    Router --> Client
    Client -. "led/status : LED turned ON/OFF\nled/integrity (retained) : OK / FAULT" .-> Router
    Router -.-> Mosquitto
    Mosquitto -.-> MQTTX
    GPIO <--> LED
```

---

## Hardware Wiring & Circuit Design

### Wiring Diagram

> **Important:** `GPIO 18` is an **open-drain virtual GND** sink and must **NOT** be connected directly to physical `GND`. Place `R3 (10 kΩ)` directly between `GPIO 35` and physical `GND` on the **ESP32 side** of the sensing jumper so unplugging the jumper pulls `GPIO 35` cleanly to `0 V`.

```text
ESP32                                         External LED Circuit
┌──────────────────────────┐
│ GPIO 2  (LED Output)     ├────[ R1: 330 Ω ]────|>|────┐
│                          │                     LED    │
│ GPIO 18 (Open-Drain      ├────[ R2: 220 Ω ]───────────┼── (Node S)
│          Virtual GND)    │  (isolated from GND)       │
│                          │                            │
│ GPIO 35 (ADC1 Input)     ├───┬────(sensing jumper)────┘
│                          │   │
│                          │ [ R3: 10 kΩ ]  (on ESP32 side of jumper)
│                          │   │
│ GND     (Physical GND)   ├───┴─── Physical GND
└──────────────────────────┘
```

![Suggested Circuit Schematic](suggested_circuit.png)

> **Drawing Note:** In [`suggested_circuit.png`](suggested_circuit.png), the horizontal wire from `GPIO 18` crosses over the `R3` symbol without a junction dot (no electrical connection). Follow the non-crossing diagram above on your breadboard, or open [`MQTT/diagram.json`](MQTT/diagram.json) in Wokwi.

### Pin Assignments & Component Values (Standard Red LED)

| Pin / Component | Value / Mode | Role |
| :--- | :--- | :--- |
| **`GPIO 2`** (`LED_PIN`) | `OUTPUT` | Active-`HIGH` LED drive (`3.3 V` ON / `0 V` OFF). |
| **`GPIO 18`** (`VGND_PIN`) | `OUTPUT_OPEN_DRAIN` | Controllable virtual GND (`LOW` = sink current; `HIGH` = Hi-Z releases `R2`). |
| **`GPIO 35`** (`SENSE_PIN`) | `ADC1_CH7` (`12-bit`, `ADC_11db`) | Measures `Node S` voltage in mV (`analogReadMilliVolts`) safely alongside Wi-Fi. No `pinMode()` call to avoid `periman` conflict. |
| **`R1`** (`R1_OHMS`) | `330 Ω` | Current-limiting resistor (`GPIO 2` → LED anode). |
| **`R2`** (`R2_OHMS`) | `220 Ω` | Low-side current-sensing resistor (`Node S` → `GPIO 18`, `I_LED ≈ V_onSink / R2`). |
| **`R3`** (`R3_OHMS`) | `10 kΩ` | External pull-down resistor (`GPIO 35` → physical `GND` on ESP32 side of jumper). |
| **LED** | Standard Red (`Vf ≈ 1.8–2.1 V`) | Anode toward `R1`, cathode toward `Node S`. |

**Electrical Budget:** Normal LED current `~2.5 mA` (`vOnSink ~480–630 mV`, `vOnFloat ~1450–1750 mV`). Worst-case current if LED is shorted: `3.3 V / 550 Ω = 6.0 mA` (safe for ESP32 GPIOs).

---

## Hardware Integrity Monitoring (`led/integrity`)

`measureHardwareState()` runs a 4-step probe (`offSink`, `onSink`, `onFloat`, `offFloat` — `300 µs` settle + `4` averaged samples `50 µs` apart, total `~2.5 ms`) and immediately restores the commanded LED state (`applyLedState()`), preventing visible flicker. After **`3` consecutive matching checks**, the confirmed state is published **retained** to `led/integrity`:

| Confirmed State | Retained Payload on `led/integrity` |
| :--- | :--- |
| Healthy | `OK: GPIO connections healthy` |
| Open circuit / LED removed | `FAULT: open circuit or LED removed (suspected: GPIO 2, GPIO 35, R1, LED, or Node S short to GND)` |
| Virtual GND open | `FAULT: virtual GND open (suspected: GPIO 18 or R2 disconnected)` |
| Suspected short circuit | `FAULT: suspected short circuit (suspected: LED, R1, or R2 shorted, or incorrect GPIO mapping)` |
| Virtual GND stuck low | `FAULT: virtual GND stuck low (suspected: GPIO 18 or Node S shorted to GND, or incorrect GPIO mapping)` |
| Unexpected voltage when LOW | `FAULT: unexpected voltage when LOW (suspected: incorrect GPIO mapping or short to 3.3V on GPIO 2/35)` |
| Suspected GND / pull-down fault | `FAULT: suspected GND or pull-down fault (suspected: GND or R3 disconnected, or floating Node S)` |
| Unexpected electrical response | `FAULT: unexpected electrical response (suspected: resistor/LED mismatch or incorrect GPIO mapping)` |

<details>
<summary>Fault-Detection Limitations & Calibration Notes</summary>

- **Indistinguishable Open Faults:** Unplugging `GPIO 2`, unplugging the `GPIO 35` jumper, opening `R1`, removing/reversing the LED, or shorting `Node S` to `GND` all produce `~0 V` at `GPIO 35` and are reported as suspected causes under `HW_OPEN_CIRCUIT`.
- **Multiple Simultaneous Faults:** With a single ADC sense node, concurrent disconnections report the electrically dominant fault.
- **Physical `GND` / `R3` Disconnection:** Breadboard parasitic capacitance/leakage varies; elevated `vOffFloat` is reported as a *suspected* pull-down/GND fault.
- **Non-Red LEDs / Different Resistors:** Blue/white LEDs (`Vf ≈ 2.8–3.2 V`) or different resistor values require checking `HW probe (mV)` in Development Mode (`PRODUCTION_MODE 0`) and tuning `THRESH_*_MV` in `MQTT/MQTT.ino`.

</details>

---

## Compilation Modes (Production vs. Development)

Configured at the top of [`MQTT/MQTT.ino`](MQTT/MQTT.ino):

```cpp
#ifndef PRODUCTION_MODE
#define PRODUCTION_MODE 1   // 1 = Production (minimal Serial), 0 = Development (full debug logs)
#endif
```

- **Production Mode (`PRODUCTION_MODE 1`, default):** Suppresses ESP-IDF internal logs (`esp_log_level_set("*", ESP_LOG_NONE)`), IP address, broker host/port, topic names, payloads, and ADC telemetry on USB Serial Monitor—printing only `Online.` (or `Offline. Type RESET to reconfigure.`). First-boot NVS provisioning, runtime `RESET`, and encrypted MQTT telemetry remain fully active.
- **Development Mode (`PRODUCTION_MODE 0`):** Prints full Wi-Fi/NTP/TLS progress, `tlsClient.lastError()` diagnostics, incoming commands, and `HW probe (mV)` readings with estimated `I_LED`. Credentials are **never** printed in either mode.

---

## Project Structure

```text
.
├── MQTT/
│   ├── MQTT.ino                # ESP32 MQTTS subscriber, LED controller, GPIO integrity monitor & Prod/Dev modes
│   ├── nvs_creds.h             # Hardened AES-128-CTR encrypted NVS helper
│   ├── ca_cert.h               # Root CA certificate header (auto-updated by generate_certs.sh)
│   └── diagram.json            # Wokwi breadboard wiring diagram
├── mosquitto/
│   ├── mosquitto.conf          # Mosquitto TLS broker config (port 8883 + password auth)
│   └── generate_certs.sh       # Generates Root CA + SAN server cert and exports MQTT/ca_cert.h
├── suggested_circuit.png       # Reference sensing circuit schematic
├── sys_architerture.png        # System architecture diagram
├── PROJECT_OVERVIEW.md         # High-level project evolution & version matrix
├── MASTER_DOCUMENTATION.md     # Master engineering documentation across v1 → v2.1
├── DOCUMENTATION.md            # Extensive v2.1 technical documentation
├── CODE_EXPLANATION.md         # Line-by-line code explanation
├── versions.txt                # Original version notes
└── README.md                   # This guide
```

---

## Step-by-Step Setup

### 1. Prerequisites
- **Arch Linux Laptop:** `sudo pacman -S mosquitto openssl` + **MQTTX**
- **Arduino IDE:** `esp32` board package + **PubSubClient** library

### 2. Generate Certs, Password File & Start Mosquitto
```bash
cd mosquitto
./generate_certs.sh <LAPTOP_LAN_IP>
mosquitto_passwd -c passwd esp32user
chmod 600 passwd
# Open port 8883/tcp in UFW/firewalld if active
mosquitto -c mosquitto.conf -v
```

### 3. Wire Circuit, Upload & Provision ESP32
1. With USB disconnected, wire the 3-pin sensing circuit per the **Wiring Diagram** above.
2. Open [`MQTT/MQTT.ino`](MQTT/MQTT.ino) in Arduino IDE.
   - *(Recommended for first-time bench calibration: temporarily set `#define PRODUCTION_MODE 0` to view `HW probe (mV)` readings, then switch back to `1` for deployment.)*
3. Upload to the ESP32 and open Serial Monitor at **`115200` baud** with **Newline** (or **Both NL & CR**).
4. Press **Enter** (or send `START`) and enter all 5 credentials (type `RESTART` at any step to start over; type `RESET` anytime at runtime to wipe NVS).

### 4. Configure MQTTX

| Setting | Value |
| :--- | :--- |
| **Protocol / Host / Port** | `mqtts://localhost:8883` (or `<LAPTOP_LAN_IP>`) |
| **Username / Password** | Your Mosquitto credentials |
| **SSL/TLS & SSL Secure** | **ON** / **ON** |
| **Certificate / CA File** | **Self signed** / `mosquitto/certs/ca.crt` |
| **Client Cert / Key** | *(leave empty)* |
| **Publish Topic** | `led/control` (`ON` / `OFF`, `1` / `0`, `TRUE` / `FALSE`) |
| **Subscribe Topics** | `led/status` and `led/integrity` |

---

## Hardware Verification Checklist

1. **Calibration (`PRODUCTION_MODE 0`):** Subscribe to `led/#` via MQTTX or `mosquitto_sub` and verify `HW probe (mV)` shows `offSink < 150`, `onSink ~480–630`, `onFloat ~1450–1750`, `offFloat < 150`, and `led/integrity` receives retained `OK: GPIO connections healthy`.
2. **LED Control:** Publish `ON` / `OFF` to `led/control` and verify the LED holds its commanded state across periodic 5-second probes.
3. **Reversible Fault Injection (~15 s = 3 checks per transition):**
   - Unplug LED (or `GPIO 2` / `GPIO 35` jumper) → `FAULT: open circuit or LED removed (...)` → reconnect → `OK`.
   - Unplug `GPIO 18` (or `R2`) → `FAULT: virtual GND open (...)` → reconnect → `OK`.
   - Briefly jumper across LED anode-cathode (`~6 mA` safe) → `FAULT: suspected short circuit (...)` → remove → `OK`.
4. **Production Mode Verification (`PRODUCTION_MODE 1`):** Re-upload, press reset, and confirm Serial Monitor prints **only** `Online.` while MQTT topics operate normally.

---

## Troubleshooting

| Symptom / Error | Likely Cause & Fix |
| :--- | :--- |
| Serial Monitor prints only `Online.` (or `Offline. Type RESET to reconfigure.`) | Expected in `PRODUCTION_MODE 1`. Set `#define PRODUCTION_MODE 0` temporarily to view connection, TLS, and ADC debug logs. |
| Garbled characters on boot | Confirm baud rate is **`115200`**. (ESP32 boards with a 26 MHz crystal output brief ROM boot messages at 74880 baud before `setup()` starts.) |
| MQTTX fails to connect | Each `generate_certs.sh` run creates a new Root CA—point MQTTX's **CA File** specifically to `mosquitto/certs/ca.crt`, leave Client Cert/Key blank, and check `mosquitto/passwd`. |
| `unexpected electrical response` on a working LED | Switch to `PRODUCTION_MODE 0`, read `HW probe (mV)` values, and calibrate `THRESH_*_MV` for your LED/resistors. |
| `failed (rc=-2, tls=...)` in Dev mode | Inspect the printed `tls=` error; check Mosquitto is running, port `8883/tcp` is open, cert SAN matches current LAN IP, and `MQTT.ino` was re-uploaded after `ca_cert.h` updated. |

---

## Security Notes

- **Minimal Serial Exposure:** `PRODUCTION_MODE 1` suppresses network topology, IPs, broker host/port, topics, and ADC logs from USB Serial; credentials are never printed in either mode.
- **In-Transit Protection:** End-to-end TLS 1.2+ with pinned Root CA (`CA_CERT`) and password authentication.
- **At-Rest Protection:** AES-128-CTR encrypted NVS keyed to the ESP32's hardware eFuse MAC with per-write hardware-TRNG IVs.
- **Never Commit Private Keys:** Keep `mosquitto/certs/ca.key`, `mosquitto/certs/server.key`, and `mosquitto/passwd` out of version control.
