# ESP32 MQTT LED Control — Native ESP-IDF `v6.1.1` Edition (`esp-idf` Branch)

![Version](https://img.shields.io/badge/Framework-Native%20ESP--IDF%20v6.1.1-blue)
![IDE](https://img.shields.io/badge/IDE-Antigravity%20IDE%20%2B%20ESP--IDF%20GUI-indigo)
![Bootloader](https://img.shields.io/badge/Bootloader-Custom%20UART%20Packet%20Bootloader-purple)
![Broker](https://img.shields.io/badge/Broker-Local%20Mosquitto%20(mTLS%208883)-orange)
![Security](https://img.shields.io/badge/Security-mTLS%201.2%2B%20%2B%20ACLs%20%2B%20PSA%20AES--128--CTR%20NVS-green)

**100% Native ESP-IDF (`v6.1.1`, zero Arduino dependencies)** port of the `v4` ESP32 Secure MQTT LED Controller & Custom Minimal UART Bootloader, pre-configured for **Antigravity IDE** with the official **Espressif ESP-IDF GUI Extension (`espressif.esp-idf-extension`)** and **`esp-clangd`** IntelliSense.

> Looking for the Arduino-ESP32 version? Switch to the [`main`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/main) branch.

## Antigravity IDE GUI Workflow

Open this repository (or [`esp-idf.code-workspace`](esp-idf.code-workspace) for multi-project switching between Main App, UART Bootloader, and Test App) in **Antigravity IDE**:

- **GUI SDK Configuration Editor (Menuconfig):** Press `Ctrl+Shift+P` → **`ESP-IDF: SDK Configuration Editor (Menuconfig)`** → open **`ESP32 Secure MQTT LED (v4 ESP-IDF)`** to toggle Production/Development mode, MQTT topics/port, GPIO pins, and ADC thresholds visually.
- **GUI Partition Table Editor:** Press `Ctrl+Shift+P` → **`ESP-IDF: Open Partition Table Editor UI`** to edit [`partitions.csv`](partitions.csv) visually.
- **Status Bar Controls:** One-click **Select Port (`/dev/ttyUSB0`)**, **Build**, **Flash**, **Monitor**, and **Size Analysis** buttons at the bottom of Antigravity IDE.
- **One-Click Tasks (`Terminal` → `Run Task`):** Pre-configured in [`.vscode/tasks.json`](.vscode/tasks.json) for building all 3 targets, one-time bootloader install, Python UART packet flashing, and starting Mosquitto.

> **Important (Flashing from Antigravity IDE):** Because `uart_boot` (`factory`) occupies `0x010000` (512 KB) and the main app runs from `app` (`ota_0 @ 0x090000`, 2048 KB), use the ESP-IDF toolbar **Build** button (or `ESP-IDF: Build All`) followed by **`Terminal` → `Run Task` → `UART Flash: Main mTLS MQTT App`** rather than raw `idf.py flash` on the root project (which targets `factory @ 0x10000`).

## Documentation Index

| Document | Description |
| :--- | :--- |
| **[Project Overview](PROJECT_OVERVIEW.md)** | High-level project evolution (`v1` → `v4`), version summaries, and feature comparison matrix. |
| **[Master Documentation](MASTER_DOCUMENTATION.md)** | End-to-end engineering documentation and milestone index across all six releases (`v1`, `v1.1`, `v2`, `v2.1`, `v3`, `v4`). |
| **[`v4` Technical Documentation](DOCUMENTATION.md)** | Detailed bootloader memory map, UART packet protocol, flash validation pipeline, mTLS PKI & ACLs, electrical circuit analysis, and NVS design. |

---

## Project Evolution (`v1` → `v4`)

This repository tracks the incremental progression from a basic public-cloud MQTT subscriber (`v1`) to a locally hosted, **Mutual TLS (mTLS)** authenticated, hardware-fault-detecting IoT node (`v3`) with a **custom minimal UART bootloader and Python packet flasher (`v4`)**. Previous milestones are preserved via Git tags ([`v1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1), [`v1.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1.1), [`v2`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2), [`v2.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2.1), [`v3`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v3)). See [`PROJECT_OVERVIEW.md`](PROJECT_OVERVIEW.md) and [`MASTER_DOCUMENTATION.md`](MASTER_DOCUMENTATION.md) for the standalone overview and master index.

```mermaid
flowchart LR
    V1["v1\nCloud EMQX (1883)\nSubscriber Only\nHardcoded Creds"]
    V11["v1.1\nCloud EMQX (1883)\nBidirectional Pub/Sub\n(esp32/led/status)"]
    V2["v2\nLocal Mosquitto (8883 TLS)\nServer-Side CA + User/Pass\nAES-128-CTR Encrypted NVS"]
    V21["v2.1\n3-Pin GPIO Health Circuit\nRetained led/integrity\nProd / Dev Build Modes"]
    V3["v3\nFull Mutual TLS (mTLS)\nX.509 Client Certs + CN Identity\nPer-CN Topic ACLs"]
    V4["v4\nCustom UART Bootloader\nSeparate Boot/App Regions\nPython Packet Flasher + Verify"]

    V1 --> V11 --> V2 --> V21 --> V3 --> V4
```

### Feature Comparison Matrix

| Capability | `v1` | `v1.1` | `v2` | `v2.1` | `v3` | `v4` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **MQTT Broker** | Public EMQX | Public EMQX | Local Mosquitto | Local Mosquitto | Local Mosquitto | Local Mosquitto |
| **Transport & Port** | Plain TCP (`1883`) | Plain TCP (`1883`) | TLS 1.2+ (`8883`) | TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) |
| **Broker / Client Auth** | None / Anonymous | None / Anonymous | Pinned CA / User+Pass | Pinned CA / User+Pass | Pinned CA / X.509 mTLS | Pinned CA / X.509 mTLS |
| **Topic Authorization** | None | None | None | None | Per-CN ACL (`mosquitto/aclfile`) | Per-CN ACL (`mosquitto/aclfile`) |
| **Credential Storage** | Hardcoded | Hardcoded | AES-128-CTR NVS | Hardened NVS | Hardened NVS (3 fields) + `client_cert.h` | Hardened NVS (preserved across updates) |
| **GPIO Hardware Probe** | No | No | No | 3-pin, 4-step, 8 states | 3-pin, 4-step, 8 states | 3-pin, 4-step, 8 states |
| **Prod / Dev Modes** | No | No | No | Yes (`PRODUCTION_MODE`) | Yes (`PRODUCTION_MODE`) | Yes (`PRODUCTION_MODE`) |
| **Separate Boot/App Regions** | No | No | No | No | No | **Yes (`0x10000` / `0x90000` / `0x290000`)** |
| **Python UART Packet Flasher** | No | No | No | No | No | **Yes (`tools/uart_flasher.py`, CRC-32 + SHA-256)** |

<details>
<summary>Summary of Key Milestones (<code>v1</code> → <code>v4</code>)</summary>

- **`v1` — Cloud MQTT Foundation:** Basic Wi-Fi Station connectivity and MQTT 3.1.1 control (`PubSubClient`) over `broker.emqx.io:1883`, MAC-derived Client ID (`esp32_led_<hex>`), `ON`/`OFF` payloads on `esp32/led` controlling `GPIO 2`, Serial Monitor logging only.
- **`v1.1` — Bidirectional Telemetry:** Added `esp32/led/status` and a `logMessage()` helper so connection events, subscriptions, received commands, LED state changes, and errors are published over MQTT alongside Serial logging, with loop-safe topic separation.
- **`v2` — Local TLS Broker & Encrypted NVS:** Migrated to a self-hosted Mosquitto broker (`mosquitto.conf`, `generate_certs.sh`, `passwd`) with Server-Side TLS 1.2+ (`MQTTS:8883`, pinned Root CA, username/password auth) and replaced hardcoded secrets with AES-128-CTR encrypted NVS (`nvs_creds.h`) provisioned interactively over Serial with runtime `RESET`.
- **`v2.1` — Hardware Integrity Monitoring & Production Hardening:** Redesigned the LED circuit into a 3-pin sensing topology (`GPIO 2`, open-drain `GPIO 18`, `ADC1_CH7` `GPIO 35`), added the ~`2.5 ms` 4-step probe with 3-sample debouncing publishing retained telemetry to `led/integrity`, and introduced `PRODUCTION_MODE` (`1` = Production, `0` = Development).
- **`v3` — Full Mutual TLS (mTLS) & Least-Privilege Topic ACLs:** Enabled `require_certificate true`, `use_identity_as_username true`, and per-CN topic ACLs (`mosquitto/aclfile`) on Mosquitto; generated dedicated `clientAuth` X.509 certificates for the ESP32 (`CN=esp32-led-subscriber`) and MQTTX (`CN=mqttx-controller`); loaded `CLIENT_CERT`/`CLIENT_KEY` on `WiFiClientSecure` from gitignored `MQTT/client_cert.h`; removed MQTT passwords completely and streamlined NVS provisioning to 3 network fields.
- **`v4` — Minimal Custom UART Bootloader & Python Packet Flasher:** Partitioned 4 MB flash into strictly separate `uart_boot` (`factory @ 0x10000`, 512 KB), `app` (`ota_0 @ 0x90000`, 2048 KB), and `boot_meta` (`0x290000`, 64 KB) regions; implemented a framed CRC-32 stop-and-wait ARQ UART bootloader (`bootloader/bootloader.ino`) and Python flasher (`tools/uart_flasher.py`); added multi-layer post-write validation (`esp_ota_end` + flash read-back CRC-32 & SHA-256 + `BootMetadata`) before switching boot targets and executing the validated application without JTAG.

</details>

---

## What's New in `v4` (Custom UART Bootloader)

- **Functioning Minimal Bootloader (`bootloader/bootloader.ino`):** Self-contained, zero-Wi-Fi/zero-TLS UART bootloader (~273 KB) residing permanently in the `uart_boot` (`factory @ 0x10000`) flash region.
- **Strictly Separate Memory Regions (`partitions.csv`):** Isolates the bootloader (`0x010000`–`0x08FFFF`), application (`0x090000`–`0x28FFFF`), encrypted `nvs` credentials (`0x009000`–`0x00DFFF`), and CRC-32-protected `boot_meta` validation record (`0x290000`–`0x29FFFF`). Interrupted or corrupt flashes never touch the bootloader or NVS.
- **Packet-Based UART Firmware Transfer (`bootloader/protocol.h` & `tools/uart_flasher.py`):** Streams compiled `.bin` files from a PC in framed packets (`0xAA 0x55 | TYPE | SEQ | LEN | PAYLOAD (≤1024 B) | CRC32`) with stop-and-wait ARQ retries (`ACK`/`NAK`), idempotent duplicate handling, and sequential sector erase (`OTA_WITH_SEQUENTIAL_WRITES`).
- **JTAG-Free Flashing & Seamless Re-Entry:** One-time bootloader installation uses standard USB-UART (`./tools/build_and_install.sh install-bootloader`). Every subsequent application update runs purely through `tools/uart_flasher.py`: running apps (`MQTT/MQTT.ino` and `test_app/test_app.ino`) accept `BOOTLOAD` / `UPDATE` over UART (or holding the onboard `BOOT` button `GPIO 0` for 2 s) to jump back into `uart_boot` automatically.
- **Application Execution Only After Full Validation:** On `CMD_END` (and every bootloader auto-boot), the bootloader verifies exact size, ESP32 binary image structure (`esp_ota_end` / `0xE9` header), **full flash read-back IEEE CRC-32 and SHA-256** directly from the `app` partition, and persists `BootMetadata` before updating `otadata` and rebooting into the application.
- **Sample Test App Included (`test_app/test_app.ino`):** Lightweight blinking/heartbeat application for rapidly verifying UART packet flashing, CRC fault recovery, and switching between `test_app` and `MQTT`.

### Flash Memory Map (4 MB ESP32 — `partitions.csv`)

| Region | Partition Name | Type / SubType | Start Address | Size | Purpose |
| :--- | :--- | :--- | :---: | :---: | :--- |
| **Stage-2 Bootstrap** | *(ESP32 ROM/IDF)* | — | `0x001000` | `28 KB` | ESP32 2nd-stage bootstrap (reads `otadata` → boots `uart_boot` or `app`). |
| **Partition Table** | *(Custom)* | — | `0x008000` | `4 KB` | Compiled from [`partitions.csv`](partitions.csv). |
| **Credentials** | `nvs` | `data` / `nvs` | `0x009000` | `20 KB` | AES-128-CTR encrypted Wi-Fi & Broker IP (preserved across app updates). |
| **Boot Selector** | `otadata` | `data` / `ota` | `0x00E000` | `8 KB` | Erased (`0xFF`) → boots `uart_boot`; set after validation → boots `app`. |
| **Bootloader Region** | `uart_boot` | `app` / `factory` | `0x010000` | `512 KB` | Minimal custom UART bootloader (`bootloader/bootloader.ino`). |
| **Application Region** | `app` | `app` / `ota_0` | `0x090000` | `2048 KB` | Flashed application firmware (`MQTT/MQTT.ino` or `test_app/test_app.ino`). |
| **Validation Metadata** | `boot_meta` | `data` / `0x40` | `0x290000` | `64 KB` | CRC-32-protected `BootMetadata` (size, CRC-32, SHA-256, version, valid flag). |

### UART Packet Frame Format (`115200` baud, 8N1)

```text
+--------+--------+--------+----------+----------+----------------------+-----------+
| SYNC0  | SYNC1  |  TYPE  |   SEQ    |   LEN    |       PAYLOAD        |   CRC32   |
|  0xAA  |  0x55  |  1 B   | 2 B (LE) | 2 B (LE) |    0 .. 1024 bytes   |  4 B (LE) |
+--------+--------+--------+----------+----------+----------------------+-----------+
                  |<------------ IEEE 802.3 CRC-32 coverage ----------->|
```

- **Commands:** `CMD_PING (0x01)` → `RESP_PONG (0x81)`, `CMD_BEGIN (0x02)` → `RESP_ACK (0x80)`, `CMD_DATA (0x03)` → `RESP_ACK`/`RESP_NAK (0x8F)`, `CMD_END (0x04)` → `RESP_ACK` + `VerifyResultPayload`, `CMD_BOOT (0x05)` → `RESP_ACK` + `esp_restart()`, `CMD_ABORT (0x06)`, `CMD_GET_INFO (0x07)` → `RESP_INFO (0x82)`.

### Boot Sequence (`uart_boot` ↔ `app`)

```mermaid
flowchart TD
    PWR(["Power On / Reset"]) --> ROM["1. Silicon ROM Bootloader\n(Hardwired inside ESP32 chip)\nLoads 0x001000 from Flash"]
    ROM --> STG2["2. ESP32 Stage-2 Bootstrap (0x001000)\nReads Partition Table (0x008000)\nand otadata (0x00E000)"]
    STG2 --> CHK_OTA{"What does otadata\npoint to?"}

    CHK_OTA -- "Points to app (ota_0)" --> RUN_APP["Maps 0x090000 via MMU\nExecutes Application\n(MQTT.ino or test_app.ino)"]
    CHK_OTA -- "Blank (0xFF) / factory" --> RUN_BL["Maps 0x010000 via MMU\nExecutes uart_boot\n(bootloader/bootloader.ino)"]

    RUN_BL --> VAL_START["Reads boot_meta (0x290000)\nRe-verifies app flash:\nMagic 0xE9 + CRC-32 + SHA-256"]
    VAL_START --> CHK_BTN{"GPIO 0 held LOW\nOR app invalid?"}

    CHK_BTN -- "YES" --> STAY["Stay in UART Update Mode\nindefinitely (LED blinks 500 ms)\nWait for Python CMD_PING"]
    CHK_BTN -- "NO (Valid app exists)" --> WAIT5["5-second Auto-Boot Window\n(LED blinks fast 150 ms)\nListen for CMD_PING or GPIO 0"]

    WAIT5 --> PING_IN{"Did Python send\nCMD_PING in 5s?"}
    PING_IN -- "YES" --> STAY
    PING_IN -- "NO (5s expired)" --> SET_APP["Set otadata -> app (0x090000)\ncall esp_restart()"]
    SET_APP --> PWR

    RUN_APP --> TRIGGER{"User/Python sends BOOTLOAD\nOR holds GPIO 0 for 2s?"}
    TRIGGER -- "YES" --> SET_FAC["Set otadata -> factory (0xFF)\ncall esp_restart()"]
    SET_FAC --> PWR
    TRIGGER -- "NO" --> LOOP["Normal Application Operation\n(Wi-Fi + mTLS + LED + GPIO Probe)"]
```

> See [`DOCUMENTATION.md`](DOCUMENTATION.md) for the full UART packet transfer sequence diagram, encrypted NVS flow, mTLS handshake/ACL diagram, GPIO debounce state machine, and `MQTT.ino` runtime lifecycle.

---

## Retained `v3` Security & Hardware Features

- **Full Mutual TLS (`mTLS`) Authentication & Per-CN ACLs:** Mosquitto enforces `require_certificate true`, `use_identity_as_username true`, and least-privilege topic ACLs in [`mosquitto/aclfile`](mosquitto/aclfile).
- **Passwordless MQTT & Streamlined Encrypted NVS:** ESP32 authenticates via `CLIENT_CERT`/`CLIENT_KEY` (gitignored `MQTT/client_cert.h`) with 3-field encrypted NVS (`WiFi SSID`, `WiFi Password`, `Broker IP`).
- **Active 3-Pin GPIO Integrity Monitoring (`led/integrity`) & `PRODUCTION_MODE`:** 4-step ~`2.5 ms` probe with 3-sample debouncing and compile-time Production/Development logging control.

---

## System Architecture

```mermaid
flowchart TD
    subgraph Host["MQTT Broker Host (<BROKER_LAN_IP>)"]
        MQTTX["MQTTX Client\n(mqttx.crt + mqttx.key\nCN=mqttx-controller)"]
        Mosquitto["Mosquitto Broker (mTLS :8883)\nrequire_certificate true\nuse_identity_as_username true\nacl_file aclfile"]
        MQTTX -- "mTLS 1.2+ (Client Cert Verified)\nlocalhost:8883" --> Mosquitto
    end

    Router["Wi-Fi Router (LAN)"]

    subgraph ESP32["ESP32 DevKit (Subscriber + Integrity Monitor)"]
        NVS["Hardened Encrypted NVS\n(Wi-Fi + Broker IP | AES-128-CTR)"]
        Client["WiFiClientSecure + PubSubClient\n(CA_CERT + CLIENT_CERT + CLIENT_KEY\nCN=esp32-led-subscriber)"]
        GPIO["GPIO 2 (LED) + GPIO 18 (Open-Drain)\n+ GPIO 35 (ADC1_CH7 Sense)"]
        NVS -- "Decrypts network creds\non boot" --> Client
        Client --> GPIO
    end

    LED(("External LED Circuit\nR1=330Ω | R2=220Ω | R3=10kΩ"))

    Mosquitto -- "Wi-Fi / mTLS TCP\nled/control : ON / OFF (ACL: read)" --> Router
    Router --> Client
    Client -. "led/status : LED turned ON/OFF\nled/integrity (retained) : OK / FAULT (ACL: write)" .-> Router
    Router -.-> Mosquitto
    Mosquitto -.-> MQTTX
    GPIO <--> LED
```

---

## Hardware Wiring & Circuit Design

### Wiring Diagram

> **Important:** `GPIO 18` is an **open-drain virtual GND** sink and must **NOT** be connected directly to physical `GND`. Place `R3 (10 kΩ)` directly between `GPIO 35` and physical `GND` on the **ESP32 side** of the sensing jumper so unplugging the jumper pulls `GPIO 35` cleanly to `0 V`.

![Wokwi Circuit Diagram](wowki_diagram.png)

> **Wokwi Diagram:** Load [`MQTT/diagram.json`](MQTT/diagram.json) in [Wokwi](https://wokwi.com/) (paste its contents into `diagram.json` in a Wokwi ESP32 project) to recreate and inspect this circuit diagram interactively.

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

Configured visually via Antigravity IDE's **ESP-IDF Menuconfig GUI** (`ESP32 Secure MQTT LED (v4 ESP-IDF)` → `Enable Production Mode`) or in [`main/Kconfig.projbuild`](main/Kconfig.projbuild) (`CONFIG_APP_PRODUCTION_MODE`, enabled by default):

- **Production Mode (`CONFIG_APP_PRODUCTION_MODE=y`, default):** Suppresses ESP-IDF internal logs (`esp_log_level_set("*", ESP_LOG_NONE)`), IP address, broker host/port, topic names, payloads, and ADC telemetry on USB Serial Monitor—printing only `Online.` (or `Offline. Type RESET to reconfigure.`). First-boot NVS provisioning, runtime `RESET`, `BOOTLOAD`, and encrypted MQTT telemetry remain fully active.
- **Development Mode (`CONFIG_APP_PRODUCTION_MODE=n`):** Prints running partition (`app @ 0x090000`), Wi-Fi/NTP/mTLS status, incoming commands, and `HW probe (mV)` readings with estimated `I_LED`. Credentials are **never** printed in either mode.

---

## Project Structure (`esp-idf` Branch)

```text
.
├── CMakeLists.txt                       # Root ESP-IDF project (Main mTLS MQTT LED App)
├── sdkconfig.defaults                   # 4 MB flash, custom partitions.csv, mTLS defaults
├── partitions.csv                       # Custom 4 MB partition table (uart_boot, app, boot_meta)
├── esp-idf.code-workspace               # Multi-root Antigravity IDE workspace (all 3 ESP-IDF apps)
├── .vscode/
│   ├── settings.json                    # ESP-IDF v6.1.1 + esp-clangd configuration
│   ├── extensions.json                  # Recommends espressif.esp-idf-extension & vscode-clangd
│   └── tasks.json                       # One-click GUI build/install/UART-flash/broker tasks
├── components/
│   └── boot_protocol/                   # Shared ESP-IDF component (binary UART frame + CRC-32)
├── main/
│   ├── CMakeLists.txt                   # Embeds mTLS PEM certs via EMBED_TXTFILES
│   ├── idf_component.yml                # Pulls official espressif/mqtt (^1.0.0)
│   ├── Kconfig.projbuild                # Antigravity IDE Menuconfig GUI options
│   ├── app_main.c                       # Wi-Fi, NTP, mTLS MQTT client, LED & main loop
│   ├── nvs_creds.c / .h                 # TF-PSA-Crypto AES-128-CTR encrypted NVS (eFuse MAC key)
│   ├── gpio_integrity.c / .h            # ADC1 oneshot + line-fitting calibration + 4-step probe
│   ├── serial_console.c / .h            # Non-blocking UART0 console (START/RESTART/RESET/BOOTLOAD)
│   └── certs/                           # ca_cert.pem + gitignored client_cert.pem / client_key.pem
├── firmware/
│   ├── bootloader/                      # Native ESP-IDF minimal UART bootloader (factory @ 0x10000)
│   └── test_app/                        # Native ESP-IDF sample test app (app @ 0x90000)
├── tools/
│   ├── idf_build_and_install.sh         # Builds all 3 ESP-IDF targets & installs bootloader (no JTAG)
│   ├── uart_flasher.py                  # Python packet-based UART firmware flasher & verifier
│   └── requirements.txt                 # Python dependencies (pyserial)
├── hardware/
│   └── diagram.json                     # Wokwi 3-pin breadboard wiring diagram
├── mosquitto/
│   ├── mosquitto.conf                   # Mosquitto mTLS broker config (port 8883 + CN identity + ACL)
│   ├── aclfile                          # Per-certificate-CN least-privilege topic ACLs
│   ├── generate_certs.sh                # Generates 4-cert mTLS PKI & exports PEMs to main/certs/
│   └── start_broker.sh                  # Starts Mosquitto from mosquitto/ directory
├── wowki_diagram.png                    # Wokwi breadboard circuit diagram
├── PROJECT_OVERVIEW.md                  # High-level project evolution & version matrix
├── MASTER_DOCUMENTATION.md              # Master engineering documentation across v1 → v4
├── DOCUMENTATION.md                     # Detailed technical documentation
└── README.md                            # Project README
```

---

## Step-by-Step Setup

### 1. Prerequisites
- **Host (Linux):** **ESP-IDF `v6.1.1`** (installed via EIM at `~/.espressif/v6.1.1/esp-idf`), **Antigravity IDE** with **`espressif.esp-idf-extension`** + **`llvm-vs-code-extensions.vscode-clangd`**, `mosquitto`, `openssl`, `python3` + `pyserial` (`pip install -r tools/requirements.txt`), and **MQTTX**

### 2. Generate mTLS Certificates & Start Mosquitto
```bash
cd mosquitto
./generate_certs.sh <BROKER_LAN_IP>
# Open port 8883/tcp in UFW/firewalld if active
./start_broker.sh
```
`generate_certs.sh` generates the Root CA, server cert, ESP32 client cert (`CN=esp32-led-subscriber`), and MQTTX client cert (`CN=mqttx-controller`), exports `main/certs/ca_cert.pem` and gitignored `main/certs/client_cert.pem` + `main/certs/client_key.pem`, locks private keys (`chmod 600`), and verifies all certificate chains and X.509 purposes.

### 3. Build All ESP-IDF Targets & One-Time Bootloader Install (No JTAG)
```bash
# Compile native ESP-IDF uart_boot, test_app, and main MQTT application
./tools/idf_build_and_install.sh build-all

# One-time USB-UART install of ESP-IDF stage-2 + custom partition table + minimal UART bootloader
./tools/idf_build_and_install.sh install-bootloader /dev/ttyUSB0
```
*(Or trigger both directly inside Antigravity IDE via `Terminal` → `Run Task`!)*

### 4. Flash Applications Over UART Using Python (`tools/uart_flasher.py`)
```bash
# Inspect bootloader memory regions & stored application metadata
python3 tools/uart_flasher.py --port /dev/ttyUSB0 --info

# Flash the lightweight native ESP-IDF test_app and monitor boot
python3 tools/uart_flasher.py --port /dev/ttyUSB0 \
  --firmware firmware/test_app/build/esp32_test_app.bin --version test-app-idf --monitor 6

# Seamlessly switch back into the bootloader and flash the main native ESP-IDF MQTT app
python3 tools/uart_flasher.py --port /dev/ttyUSB0 \
  --firmware build/esp32_secure_mqtt_led.bin --version mqtt-v4-idf --monitor 10
```
`uart_flasher.py` automatically sends `BOOTLOAD` if a `v4` app is already running, handshakes with the bootloader (`CMD_PING`/`RESP_PONG`), transfers the binary in `1024`-byte CRC-32-protected UART packets with automatic ARQ retries, runs on-device flash read-back CRC-32 + SHA-256 + ESP32 image validation (`CMD_END`), and executes the validated application (`CMD_BOOT`).

### 5. Wire Circuit & Provision ESP32 NVS
1. With USB disconnected, wire the 3-pin sensing circuit per the **Wiring Diagram** above.
2. Open Serial Monitor at **`115200` baud** with **Newline** (or **Both NL & CR**) when running `MQTT/MQTT.ino`.
3. Press **Enter** (or send `START`) and enter the **3** network settings (`WiFi SSID`, `WiFi Password`, `Mosquitto Broker IP`). Type `RESTART` at any step to start over, `RESET` anytime to wipe NVS, or `BOOTLOAD` (or hold the `BOOT` button `GPIO 0` for 2 s) to enter the UART bootloader.

### 6. Configure MQTTX (mTLS)

| Setting | Value |
| :--- | :--- |
| **Protocol / Host / Port** | `mqtts://localhost:8883` (or `<BROKER_LAN_IP>`) |
| **Username / Password** | *(leave empty — identity comes from `mqttx.crt` CN `mqttx-controller`)* |
| **SSL/TLS & SSL Secure** | **ON** / **ON** |
| **Certificate / CA File** | **Self signed** / `mosquitto/certs/ca.crt` |
| **Client Certificate File** | `mosquitto/certs/mqttx.crt` |
| **Client Key File** | `mosquitto/certs/mqttx.key` |
| **Publish Topic** | `led/control` (`ON` / `OFF`, `1` / `0`, `TRUE` / `FALSE`) |
| **Subscribe Topics** | `led/status` and `led/integrity` |

---

## Hardware & mTLS Verification Checklist

1. **mTLS & ACL Enforcement:** Verify connecting without `--cert`/`--key` is rejected at the TLS layer (`peer did not return a certificate`), and attempting to publish to `led/integrity` using `mqttx.crt` is denied by `mosquitto/aclfile`.
2. **Calibration (`PRODUCTION_MODE 0`):** Subscribe to `led/status` and `led/integrity` via MQTTX (with `mqttx.crt`/`mqttx.key`) and verify `HW probe (mV)` shows `offSink < 220`, `onSink ~480–680`, `onFloat ~1450–1750`, `offFloat < 220`, and `led/integrity` receives retained `OK: GPIO connections healthy`.
3. **LED Control:** Publish `ON` / `OFF` to `led/control` and verify the LED holds its commanded state across periodic 5-second probes.
4. **Reversible Fault Injection (~15 s = 3 checks per transition):**
   - Unplug LED (or `GPIO 2` / `GPIO 35` jumper) → `FAULT: open circuit or LED removed (...)` → reconnect → `OK`.
   - Unplug `GPIO 18` (or `R2`) → `FAULT: virtual GND open (...)` → reconnect → `OK`.
   - Briefly jumper across LED anode-cathode (`~6 mA` safe) → `FAULT: suspected short circuit (...)` → remove → `OK`.
5. **Production Mode Verification (`PRODUCTION_MODE 1`):** Re-upload, press reset, and confirm Serial Monitor prints **only** `Online.` while MQTT topics operate normally.

---

## Troubleshooting

| Symptom / Error | Likely Cause & Fix |
| :--- | :--- |
| Compile error: `Missing MQTT/client_cert.h` | `MQTT/client_cert.h` is gitignored because it contains the ESP32 private key. Run `cd mosquitto && ./generate_certs.sh <BROKER_LAN_IP>` first. |
| Serial Monitor prints only `Online.` (or `Offline. Type RESET to reconfigure.`) | Expected in `PRODUCTION_MODE 1`. Set `#define PRODUCTION_MODE 0` temporarily to view connection, mTLS, and ADC debug logs. |
| Garbled characters on boot | Confirm baud rate is **`115200`**. (ESP32 boards with a 26 MHz crystal output brief ROM boot messages at 74880 baud before `setup()` starts.) |
| MQTTX fails to connect (`peer did not return a certificate` / `unknown ca`) | Load **all three** files in MQTTX: CA (`mosquitto/certs/ca.crt`), Client Certificate (`mosquitto/certs/mqttx.crt`), and Client Key (`mosquitto/certs/mqttx.key`), and leave Username/Password empty. Re-import all three whenever `generate_certs.sh` is re-run. |
| `Denied PUBLISH` / `Not authorized` in Mosquitto log | Expected ACL enforcement: `mqttx-controller` can only publish to `led/control` and read `led/status` & `led/integrity`; `esp32-led-subscriber` can only read `led/control` and write `led/status` & `led/integrity`. |
| `unexpected electrical response` on a working LED | Switch to `PRODUCTION_MODE 0`, read `HW probe (mV)` values, and calibrate `THRESH_*_MV` for the target LED/resistors. |
| `failed (rc=-2, tls=...)` in Dev mode | Inspect the printed `tls=` error; check Mosquitto is running, port `8883/tcp` is open, cert SAN matches current LAN IP, and `MQTT.ino` was re-uploaded after `ca_cert.h` and `client_cert.h` updated. |

---

## Security Notes

- **Mutual TLS (`mTLS`) Authentication:** Both broker and clients authenticate via CA-signed X.509 certificates (`serverAuth` vs `clientAuth` EKUs) during the TLS 1.2+ handshake; uncertified clients are dropped before MQTT starts.
- **Least-Privilege Topic ACLs:** Mosquitto derives each session's identity from the verified certificate `CN` (`use_identity_as_username true`) and enforces per-topic read/write rules via [`mosquitto/aclfile`](mosquitto/aclfile).
- **Minimal Serial Exposure:** `PRODUCTION_MODE 1` suppresses network topology, IPs, broker host/port, topics, and ADC logs from USB Serial; credentials are never printed in either mode.
- **At-Rest Protection:** AES-128-CTR encrypted NVS keyed to the ESP32's hardware eFuse MAC with per-write hardware-TRNG IVs.
- **Never Commit Private Keys:** Keep `mosquitto/certs/*.key`, `mosquitto/certs/*.crt` leaf certs, and especially **`MQTT/client_cert.h`** out of version control (all enforced in [`.gitignore`](.gitignore)).
