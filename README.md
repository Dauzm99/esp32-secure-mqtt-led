# ESP32 Secure MQTT LED Controller

![Release](https://img.shields.io/badge/Release-v4.1-brightgreen)
![Framework](https://img.shields.io/badge/Framework-Native%20ESP--IDF%20v6.1.1-blue)
![IDE](https://img.shields.io/badge/IDE-Antigravity%20IDE%20%2B%20ESP--IDF%20GUI-indigo)
![Bootloader](https://img.shields.io/badge/Bootloader-A%2FB%20Round--Robin%20%2B%20Rollback-purple)
![Broker](https://img.shields.io/badge/Broker-Local%20Mosquitto%20(mTLS%208883)-orange)
![Security](https://img.shields.io/badge/Security-mTLS%201.2%2B%20%2B%20ACLs%20%2B%20PSA%20AES--128--CTR%20NVS-green)

**100% Native ESP-IDF (`v6.1.1`, zero Arduino dependencies)** ESP32 Secure MQTT LED Controller featuring a **dual-slot A/B round-robin UART bootloader (`app_0` / `app_1`) with RAID-1-style backup preservation, automatic crash rollback, and manual rollback**, pre-configured for **Antigravity IDE** with the official **Espressif ESP-IDF GUI Extension (`espressif.esp-idf-extension`)** and **`esp-clangd`** IntelliSense.

> Looking for the Arduino-ESP32 `v4` version? See the [`v4`](https://github.com/Dauzm99/esp32-secure-mqtt-led/releases/tag/v4) release.

## Antigravity IDE GUI Workflow

Open this repository (or [`esp-idf.code-workspace`](esp-idf.code-workspace) for multi-project switching between Main App, UART Bootloader, and Test App) in **Antigravity IDE**:

- **GUI SDK Configuration Editor (Menuconfig):** Press `Ctrl+Shift+P` → **`ESP-IDF: SDK Configuration Editor (Menuconfig)`** → open **`ESP32 Secure MQTT LED (v4 ESP-IDF)`** to toggle Production/Development mode, MQTT topics/port, GPIO pins, and ADC thresholds visually.
- **GUI Partition Table Editor:** Press `Ctrl+Shift+P` → **`ESP-IDF: Open Partition Table Editor UI`** to edit [`partitions.csv`](partitions.csv) visually.
- **Status Bar Controls:** One-click **Select Port (`/dev/ttyUSB0`)**, **Build**, **Flash**, **Monitor**, and **Size Analysis** buttons at the bottom of Antigravity IDE.
- **One-Click Tasks (`Terminal` → `Run Task`):** Pre-configured in [`.vscode/tasks.json`](.vscode/tasks.json) for building all 3 targets, one-time bootloader install, Python UART A/B flashing, querying A/B slots, manual rollback, and starting Mosquitto.

> **Important (Flashing from Antigravity IDE):** Because `uart_boot` (`factory`) occupies `0x010000` (`384 KB`) and applications alternate round-robin between `app_0` (`ota_0 @ 0x070000`, `1728 KB`) and `app_1` (`ota_1 @ 0x220000`, `1728 KB`), use the ESP-IDF toolbar **Build** button (or `ESP-IDF: Build All`) followed by **`Terminal` → `Run Task` → `UART Flash: Main mTLS MQTT App`** rather than raw `idf.py flash` on the root project (which targets `factory @ 0x10000`).

## Documentation Index

| Document | Description |
| :--- | :--- |
| **[Project Overview](PROJECT_OVERVIEW.md)** | High-level project evolution (`v1` → `v4.1`), version summaries, and feature comparison matrix. |
| **[Master Documentation](MASTER_DOCUMENTATION.md)** | End-to-end engineering documentation and milestone index across releases (`v1` → `v4.1`). |
| **[`v4.1` Technical Documentation](DOCUMENTATION.md)** | Detailed A/B bootloader memory map, UART packet protocol v2, crash-rollback state machine, mTLS PKI & ACLs, electrical circuit analysis, and NVS design. |

---

## Project Evolution (`v1` → `v4.1`)

This repository tracks the incremental progression from a basic public-cloud MQTT subscriber (`v1`) to a locally hosted, **Mutual TLS (mTLS)** authenticated, hardware-fault-detecting IoT node (`v3`), a **custom minimal UART bootloader (`v4`)**, and now **`v4.1` A/B dual-slot round-robin firmware updates with automatic & manual rollback** on native ESP-IDF `v6.1.1`. All milestones are published under GitHub Releases ([`v1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/releases/tag/v1), [`v1.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/releases/tag/v1.1), [`v2`](https://github.com/Dauzm99/esp32-secure-mqtt-led/releases/tag/v2), [`v2.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/releases/tag/v2.1), [`v3`](https://github.com/Dauzm99/esp32-secure-mqtt-led/releases/tag/v3), [`v4`](https://github.com/Dauzm99/esp32-secure-mqtt-led/releases/tag/v4), [`v4.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/releases/tag/v4.1)).

```mermaid
flowchart LR
    V1["v1\nCloud EMQX (1883)\nSubscriber Only\nHardcoded Creds"]
    V11["v1.1\nCloud EMQX (1883)\nBidirectional Pub/Sub\n(esp32/led/status)"]
    V2["v2\nLocal Mosquitto (8883 TLS)\nServer-Side CA + User/Pass\nAES-128-CTR Encrypted NVS"]
    V21["v2.1\n3-Pin GPIO Health Circuit\nRetained led/integrity\nProd / Dev Build Modes"]
    V3["v3\nFull Mutual TLS (mTLS)\nX.509 Client Certs + CN Identity\nPer-CN Topic ACLs"]
    V4["v4\nCustom UART Bootloader\nSeparate Boot/App Regions\nPython Packet Flasher"]
    V41["v4.1 (Native ESP-IDF)\nA/B Round-Robin Slots\nBackup Preservation\nAuto & Manual Rollback"]

    V1 --> V11 --> V2 --> V21 --> V3 --> V4 --> V41
```

### Feature Comparison Matrix

| Capability | `v1` | `v1.1` | `v2` | `v2.1` | `v3` | `v4` | `v4.1` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **MQTT Broker** | Public EMQX | Public EMQX | Local Mosquitto | Local Mosquitto | Local Mosquitto | Local Mosquitto | Local Mosquitto |
| **Transport & Port** | Plain TCP (`1883`) | Plain TCP (`1883`) | TLS 1.2+ (`8883`) | TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) |
| **Broker / Client Auth** | None / Anonymous | None / Anonymous | Pinned CA / User+Pass | Pinned CA / User+Pass | Pinned CA / X.509 mTLS | Pinned CA / X.509 mTLS | Pinned CA / X.509 mTLS |
| **Topic Authorization** | None | None | None | None | Per-CN ACL | Per-CN ACL | Per-CN ACL |
| **Credential Storage** | Hardcoded | Hardcoded | AES-128-CTR NVS | Hardened NVS | Hardened NVS (3 fields) | Preserved across updates | Preserved across A/B updates |
| **GPIO Hardware Probe** | No | No | No | 3-pin, 4-step, 8 states | 3-pin, 4-step, 8 states | 3-pin, 4-step, 8 states | 3-pin, 4-step, 8 states |
| **Prod / Dev Modes** | No | No | No | Yes | Yes | Yes | Yes (Menuconfig GUI) |
| **Custom UART Bootloader** | No | No | No | No | No | Single app (`ota_0`) | **Dual A/B (`app_0` + `app_1`)** |
| **Auto Crash Rollback & Backup** | No | No | No | No | No | No | **Yes (Round-robin + Stage-2 + `CMD_ROLLBACK`)** |

<details>
<summary>Summary of Key Milestones (<code>v1</code> → <code>v4.1</code>)</summary>

- **`v1` — Cloud MQTT Foundation:** Basic Wi-Fi Station connectivity and MQTT 3.1.1 control over `broker.emqx.io:1883`, subscriber-only (`esp32/led`) controlling `GPIO 2`.
- **`v1.1` — Bidirectional Telemetry:** Added `esp32/led/status` with loop-safe topic separation.
- **`v2` — Local TLS Broker & Encrypted NVS:** Self-hosted Mosquitto (`MQTTS:8883`, pinned Root CA, username/password) and AES-128-CTR encrypted NVS provisioned over Serial with runtime `RESET`.
- **`v2.1` — Hardware Integrity Monitoring & Production Hardening:** 3-pin sensing topology (`GPIO 2`, open-drain `GPIO 18`, `ADC1_CH7` `GPIO 35`), ~`2.5 ms` 4-step probe with 3-sample debouncing publishing retained telemetry to `led/integrity`, and Production/Development build modes.
- **`v3` — Full Mutual TLS (mTLS) & Least-Privilege Topic ACLs:** `require_certificate true`, `use_identity_as_username true`, per-CN topic ACLs (`mosquitto/aclfile`), passwordless X.509 auth for ESP32 (`CN=esp32-led-subscriber`) and MQTTX (`CN=mqttx-controller`).
- **`v4` — Minimal Custom UART Bootloader & Python Packet Flasher:** Separate `uart_boot`, `app`, and `boot_meta` regions, CRC-32 stop-and-wait ARQ UART protocol, and 6-layer read-back CRC-32 + SHA-256 validation before execution.
- **`v4.1` — A/B Round-Robin Dual-Slot Firmware Updates & Automatic Rollback (Native ESP-IDF):** Replaces the single app slot with two symmetric `1728 KB` application partitions (`app_0` / `app_1`) in a RAID-1 / backup-style round-robin configuration (`v4.1-ab-1.0`, protocol v2). Every firmware update writes only to the **inactive** slot so the confirmed working firmware stays untouched as a backup. Enables `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` so newly flashed firmware boots in probation (`ESP_OTA_IMG_PENDING_VERIFY`): if it passes self-tests (Wi-Fi + mTLS MQTT for main app, 2 s heartbeat for `test_app`), it confirms itself (`boot_meta_confirm_running_app()`); if it crashes or resets before confirming, ESP-IDF Stage-2 aborts the faulty slot and `uart_boot` automatically reverts to the verified backup slot. Supports instant manual rollback via `uart_flasher.py --rollback` (`CMD_ROLLBACK`) or typing `ROLLBACK` on UART.

</details>

---

## What's New in `v4.1` (A/B Round-Robin Updates & Automatic Rollback)

- **Dual-Slot A/B Partition Table (`partitions.csv`):** Exactly **two** symmetric `1728 KB` application partitions (`app_0` @ `0x070000` and `app_1` @ `0x220000`) alongside `uart_boot` (`factory` @ `0x010000`, `384 KB`), `nvs` (`0x009000`, `20 KB`), `otadata` (`0x00E000`, `8 KB`), and CRC-32-protected `boot_meta` (`0x3D0000`, `64 KB`).
- **Round-Robin Inactive-Slot Flashing (RAID-1 Backup Safety):** `select_round_robin_target()` in [`firmware/bootloader/main/bootloader_main.c`](firmware/bootloader/main/bootloader_main.c) always flashes `last_good_slot ^ 1` (the **inactive** slot). Power loss, cable unplug, CRC errors, or invalid binaries during a flash only affect the inactive target slot — the confirmed working firmware in the backup slot is never erased or modified.
- **Probation & Self-Test Confirmation (`components/boot_protocol/boot_meta.c`):** With `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`, newly flashed firmware boots in `ESP_OTA_IMG_PENDING_VERIFY` probation mode:
  - **Main App (`main/app_main.c`):** Confirms its slot (`boot_meta_confirm_running_app()` → `esp_ota_mark_app_valid_cancel_rollback()` + `boot_meta` update) only after NVS, GPIO init, Wi-Fi, and **Mosquitto mTLS connection (`MQTT_EVENT_CONNECTED`)** all succeed.
  - **Test App (`firmware/test_app/main/test_app_main.c`):** Confirms its slot after 2 s of healthy uptime (or intentionally calls `abort()` without confirming when built with `CONFIG_TEST_APP_SIMULATE_CRASH=y` via `./tools/idf_build_and_install.sh build-crash-test`).
- **Automatic Crash Rollback:** If an unconfirmed firmware crashes, panics, or reboots before confirming, ESP-IDF Stage-2 marks the pending slot `ESP_OTA_IMG_ABORTED` and returns to `uart_boot`. `uart_boot` detects the aborted `pending_slot`, marks it invalid, increments `rollback_count`, verifies the backup slot via full flash read-back CRC-32 + SHA-256, and automatically boots the backup firmware.
- **Instant Manual Rollback (`--rollback` / `ROLLBACK`):** Switch back to the validated backup A/B slot anytime either from the host (`python3 tools/uart_flasher.py --port /dev/ttyUSB0 --rollback`, using `CMD_ROLLBACK = 0x08`) or directly from a running app's UART console by sending `ROLLBACK`.
- **Protocol v2 (`components/boot_protocol/include/boot_protocol.h` & `tools/uart_flasher.py`):** Reports both `app_0` and `app_1` addresses, validity, confirmation state, active/backup/next-target tags, and `rollback_count` via `CMD_PING`/`RESP_PONG` and `CMD_GET_INFO`/`RESP_INFO`.

### Flash Memory Map (4 MB ESP32 — `v4.1` `partitions.csv`)

| Region | Partition Name | Type / SubType | Start Address | Size | Purpose |
| :--- | :--- | :--- | :---: | :---: | :--- |
| **Stage-2 Bootstrap** | *(ESP-IDF v6.1.1)* | — | `0x001000` | `28 KB` | ESP-IDF 2nd-stage bootstrap with `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`. |
| **Partition Table** | *(Custom)* | — | `0x008000` | `4 KB` | Compiled from [`partitions.csv`](partitions.csv). |
| **Credentials** | `nvs` | `data` / `nvs` | `0x009000` | `20 KB` | AES-128-CTR encrypted Wi-Fi & Broker IP (preserved across all A/B updates). |
| **Boot Selector** | `otadata` | `data` / `ota` | `0x00E000` | `8 KB` | Tracks active OTA slot and rollback state (`NEW` / `PENDING_VERIFY` / `VALID` / `ABORTED`). |
| **Bootloader Region** | `uart_boot` | `app` / `factory` | `0x010000` | `384 KB` | Minimal native ESP-IDF A/B UART bootloader (`~186 KB` compiled). |
| **Application Slot A** | `app_0` | `app` / `ota_0` | `0x070000` | `1728 KB` | Round-robin App Slot 0 (holds active or backup firmware). |
| **Application Slot B** | `app_1` | `app` / `ota_1` | `0x220000` | `1728 KB` | Round-robin App Slot 1 (holds backup or next updated firmware). |
| **A/B Metadata** | `boot_meta` | `data` / `0x40` | `0x3D0000` | `64 KB` | CRC-32-protected `boot_ab_metadata_t` (per-slot size, CRC-32, SHA-256, version, confirmed flags, `rollback_count`). |

### UART Packet Frame Format (`115200` baud, 8N1, Protocol `v2`)

```text
+--------+--------+--------+----------+----------+----------------------+-----------+
| SYNC0  | SYNC1  |  TYPE  |   SEQ    |   LEN    |       PAYLOAD        |   CRC32   |
|  0xAA  |  0x55  |  1 B   | 2 B (LE) | 2 B (LE) |    0 .. 1024 bytes   |  4 B (LE) |
+--------+--------+--------+----------+----------+----------------------+-----------+
                  |<------------ IEEE 802.3 CRC-32 coverage ----------->|
```

- **Commands:** `CMD_PING (0x01)` → `RESP_PONG (0x81)`, `CMD_BEGIN (0x02)` → `RESP_ACK (0x80)`, `CMD_DATA (0x03)` → `RESP_ACK`/`RESP_NAK (0x8F)`, `CMD_END (0x04)` → `RESP_ACK` + `boot_verify_result_t`, `CMD_BOOT (0x05)` → `RESP_ACK` + `esp_restart()`, `CMD_ABORT (0x06)`, `CMD_GET_INFO (0x07)` → `RESP_INFO (0x82)`, `CMD_ROLLBACK (0x08)` → `RESP_ACK` + `[new_slot, old_slot]` + `esp_restart()`.

### A/B Round-Robin Boot & Automatic Rollback Flow

```mermaid
flowchart TD
    PWR(["Power On / Reset"]) --> STG2["ESP-IDF Stage-2 Bootstrap (0x001000)\nCONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y\nReads otadata (0x00E000)"]
    STG2 --> CHK_OTA{"Active otadata state?"}

    CHK_OTA -- "NEW -> PENDING_VERIFY\nor VALID (app_0 / app_1)" --> RUN_APP["Boot Active Slot\n(app_0 @ 0x070000 or app_1 @ 0x220000)"]
    CHK_OTA -- "PENDING_VERIFY crashed!\nMarks ABORTED -> factory" --> RUN_BL["Boot uart_boot\n(factory @ 0x010000)"]
    CHK_OTA -- "Blank (0xFF) / factory" --> RUN_BL

    RUN_APP --> SELF{"New unconfirmed app\npasses self-test?"}
    SELF -- "YES (MQTT Connected /\n2s test_app alive)" --> CONF["boot_meta_confirm_running_app()\nMarks VALID + confirmed + last_good_slot"]
    SELF -- "CRASH / Watchdog / Reset\nbefore confirming" --> PWR

    CONF --> RT{"Serial command or\nGPIO 0 hold (2s)?"}
    RT -- "BOOTLOAD / GPIO 0" --> TO_BL["Set otadata -> factory\nesp_restart()"] --> PWR
    RT -- "ROLLBACK" --> TO_BK["Set otadata -> backup slot\nesp_restart()"] --> PWR
    RT -- "Normal run" --> LOOP["Wi-Fi + mTLS MQTT + LED + GPIO Probe"]

    RUN_BL --> AUTO_RB{"pending_slot ABORTED\nin otadata?"}
    AUTO_RB -- "YES" --> REVERT["Invalidate failed slot\nrollback_count++\nVerify backup slot -> boot backup!"] --> PWR
    AUTO_RB -- "NO" --> WAIT["5s Auto-Boot Window (or stay on CMD_PING / GPIO 0)\nNext flash always targets inactive slot (last_good ^ 1)"]
```

> See [`DOCUMENTATION.md`](DOCUMENTATION.md) for the full A/B UART packet transfer sequence diagram, encrypted NVS flow, mTLS handshake/ACL diagram, GPIO debounce state machine, and runtime lifecycle.

---

## Retained `v3` Security & Hardware Features

- **Full Mutual TLS (`mTLS`) Authentication & Per-CN ACLs:** Mosquitto enforces `require_certificate true`, `use_identity_as_username true`, and least-privilege topic ACLs in [`mosquitto/aclfile`](mosquitto/aclfile).
- **Passwordless MQTT & Streamlined Encrypted NVS:** ESP32 authenticates via embedded `ca_cert.pem`, `client_cert.pem`, and `client_key.pem` (gitignored `main/certs/client_*.pem`) with 3-field TF-PSA-Crypto AES-128-CTR encrypted NVS (`WiFi SSID`, `WiFi Password`, `Broker IP`).
- **Active 3-Pin GPIO Integrity Monitoring (`led/integrity`) & Production/Dev Modes:** 4-step ~`2.5 ms` ADC1 oneshot probe with 3-sample debouncing and Menuconfig-selectable Production/Development logging (`CONFIG_APP_PRODUCTION_MODE`).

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

    subgraph ESP32["ESP32 DevKit (Native ESP-IDF Subscriber + Integrity Monitor)"]
        NVS["Hardened Encrypted NVS\n(Wi-Fi + Broker IP | PSA AES-128-CTR)"]
        Client["esp_mqtt_client + esp-tls (mbedTLS)\n(ca_cert.pem + client_cert.pem + client_key.pem\nCN=esp32-led-subscriber)"]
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

> **Wokwi Diagram:** Load [`hardware/diagram.json`](hardware/diagram.json) in [Wokwi](https://wokwi.com/) (paste its contents into `diagram.json` in a Wokwi ESP32 project) to recreate and inspect this circuit diagram interactively.

### Pin Assignments & Component Values (Standard Red LED)

| Pin / Component | Value / Mode | Role |
| :--- | :--- | :--- |
| **`GPIO 2`** (`CONFIG_APP_LED_GPIO`) | `GPIO_MODE_OUTPUT` | Active-`HIGH` LED drive (`3.3 V` ON / `0 V` OFF). |
| **`GPIO 18`** (`CONFIG_APP_VGND_GPIO`) | `GPIO_MODE_OUTPUT_OD` | Controllable virtual GND (`LOW` = sink current; `HIGH` = Hi-Z releases `R2`). |
| **`GPIO 35`** (`CONFIG_APP_SENSE_GPIO`) | `ADC1_CH7` (`12-bit`, `ADC_ATTEN_DB_12`) | Measures calibrated `Node S` voltage in mV (`esp_adc/adc_oneshot` + line-fitting calibration) safely alongside Wi-Fi. |
| **`R1`** | `330 Ω` | Current-limiting resistor (`GPIO 2` → LED anode). |
| **`R2`** | `220 Ω` | Low-side current-sensing resistor (`Node S` → `GPIO 18`, `I_LED ≈ V_onSink / R2`). |
| **`R3`** | `10 kΩ` | External pull-down resistor (`GPIO 35` → physical `GND` on ESP32 side of jumper). |
| **LED** | Standard Red (`Vf ≈ 1.8–2.1 V`) | Anode toward `R1`, cathode toward `Node S`. |

**Electrical Budget:** Normal LED current `~2.5 mA` (`vOnSink ~480–630 mV`, `vOnFloat ~1450–1750 mV`). Worst-case current if LED is shorted: `3.3 V / 550 Ω = 6.0 mA` (safe for ESP32 GPIOs).

---

## Hardware Integrity Monitoring (`led/integrity`)

`gpio_integrity_update()` in [`main/gpio_integrity.c`](main/gpio_integrity.c) runs a 4-step probe (`offSink`, `onSink`, `onFloat`, `offFloat` — `300 µs` settle + `4` averaged samples `50 µs` apart, total `~2.5 ms`) and immediately restores the commanded LED state, preventing visible flicker. After **`3` consecutive matching checks**, the confirmed state is published **retained** to `led/integrity`:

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
- **Non-Red LEDs / Different Resistors:** Blue/white LEDs (`Vf ≈ 2.8–3.2 V`) or different resistor values require checking `HW probe (mV)` in Development Mode (`CONFIG_APP_PRODUCTION_MODE=n`) and tuning `CONFIG_APP_THRESH_*_MV` in Menuconfig ([`main/Kconfig.projbuild`](main/Kconfig.projbuild)).

</details>

---

## Compilation Modes (Production vs. Development)

Configured visually via Antigravity IDE's **ESP-IDF Menuconfig GUI** (`ESP32 Secure MQTT LED (v4 ESP-IDF)` → `Enable Production Mode`) or in [`main/Kconfig.projbuild`](main/Kconfig.projbuild) (`CONFIG_APP_PRODUCTION_MODE`, enabled by default):

- **Production Mode (`CONFIG_APP_PRODUCTION_MODE=y`, default):** Suppresses ESP-IDF internal logs (`esp_log_level_set("*", ESP_LOG_NONE)`), IP address, broker host/port, topic names, payloads, and ADC telemetry on USB Serial Monitor—printing only `Online.` (or `Offline. Type RESET to reconfigure.`). First-boot NVS provisioning, runtime `RESET`, `BOOTLOAD`, `ROLLBACK`, and encrypted MQTT telemetry remain fully active.
- **Development Mode (`CONFIG_APP_PRODUCTION_MODE=n`):** Prints running slot (`app_0 @ 0x070000` or `app_1 @ 0x220000`), Wi-Fi/NTP/mTLS status, A/B slot confirmation, incoming commands, and `HW probe (mV)` readings with estimated `I_LED`. Credentials are **never** printed in either mode.

---

## Project Structure (`v4.1` — Native ESP-IDF)

```text
.
├── CMakeLists.txt                       # Root ESP-IDF project (Main mTLS MQTT LED App)
├── sdkconfig.defaults                   # 4 MB flash, custom partitions.csv, rollback enabled, mTLS defaults
├── partitions.csv                       # Custom 4 MB A/B partition table (uart_boot, app_0, app_1, boot_meta)
├── esp-idf.code-workspace               # Multi-root Antigravity IDE workspace (all 3 ESP-IDF apps)
├── .vscode/
│   ├── settings.json                    # ESP-IDF v6.1.1 + esp-clangd configuration
│   ├── extensions.json                  # Recommends espressif.esp-idf-extension & vscode-clangd
│   └── tasks.json                       # One-click GUI build/install/UART-flash/rollback/broker tasks
├── components/
│   └── boot_protocol/                   # Shared ESP-IDF component (protocol v2, CRC-32, boot_meta A/B helpers)
├── main/
│   ├── CMakeLists.txt                   # Embeds mTLS PEM certs via EMBED_TXTFILES
│   ├── idf_component.yml                # Pulls official espressif/mqtt (^1.0.0)
│   ├── Kconfig.projbuild                # Antigravity IDE Menuconfig GUI options
│   ├── app_main.c                       # Wi-Fi, NTP, mTLS MQTT client, A/B slot self-confirm & main loop
│   ├── nvs_creds.c / .h                 # TF-PSA-Crypto AES-128-CTR encrypted NVS (eFuse MAC key)
│   ├── gpio_integrity.c / .h            # ADC1 oneshot + line-fitting calibration + 4-step probe
│   ├── serial_console.c / .h            # Non-blocking UART0 console (START/RESTART/RESET/BOOTLOAD/ROLLBACK)
│   └── certs/                           # ca_cert.pem + gitignored client_cert.pem / client_key.pem
├── firmware/
│   ├── bootloader/                      # Native ESP-IDF v4.1 A/B UART bootloader (factory @ 0x010000, 384 KB)
│   └── test_app/                        # Native ESP-IDF sample test app + CONFIG_TEST_APP_SIMULATE_CRASH option
├── tools/
│   ├── idf_build_and_install.sh         # Builds all targets (+ build-crash-test) & installs bootloader (no JTAG)
│   ├── uart_flasher.py                  # Python v2 A/B packet flasher, slot inspector & rollback CLI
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
├── MASTER_DOCUMENTATION.md              # Master engineering documentation across releases
├── DOCUMENTATION.md                     # Detailed v4.1 technical documentation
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

### 3. Build All ESP-IDF Targets & One-Time A/B Bootloader Install (No JTAG)
```bash
# Compile native ESP-IDF uart_boot, test_app, and main MQTT application
./tools/idf_build_and_install.sh build-all

# Optional: build deliberately-crashing test_app to demonstrate live automatic rollback
./tools/idf_build_and_install.sh build-crash-test

# One-time USB-UART install of Stage-2 (rollback enabled) + A/B partition table + uart_boot
./tools/idf_build_and_install.sh install-bootloader /dev/ttyUSB0
```
*(Or trigger both directly inside Antigravity IDE via `Terminal` → `Run Task`!)*

### 4. Round-Robin A/B Flashing, Rollback & Crash-Recovery Verification (`tools/uart_flasher.py`)
```bash
# Inspect both A/B slots (app_0 & app_1), confirmation state, next round-robin target & rollback counter
python3 tools/uart_flasher.py --port /dev/ttyUSB0 --info --boot

# 1. Flash main mTLS MQTT app into app_0 (confirms itself after connecting to Mosquitto mTLS)
python3 tools/uart_flasher.py --port /dev/ttyUSB0 \
  --firmware build/esp32_secure_mqtt_led.bin --version mqtt-v4.1 --monitor 15

# 2. Round-robin flash test_app into inactive slot app_1 (app_0 stays untouched as backup!)
python3 tools/uart_flasher.py --port /dev/ttyUSB0 \
  --firmware firmware/test_app/build/esp32_test_app.bin --version test-app-v4.1 --inject-crc-fault 5 --monitor 8

# 3. Manual rollback from app_1 back to backup slot app_0 (or type ROLLBACK in Serial Monitor)
python3 tools/uart_flasher.py --port /dev/ttyUSB0 --rollback --monitor 15

# 4. Live automatic crash-rollback demo: flashes crashing firmware into app_1 -> crashes before confirming
#    -> Stage-2 + uart_boot automatically invalidate app_1, increment Rollbacks, and boot backup app_0!
python3 tools/uart_flasher.py --port /dev/ttyUSB0 \
  --firmware firmware/test_app/build_crash_test/esp32_test_app.bin --version crash-test-v4.1 --monitor 24
```
`uart_flasher.py` automatically sends `BOOTLOAD` if a `v4.1` app is running, handshakes with `uart_boot` (`CMD_PING`/`RESP_PONG`), streams `1024`-byte CRC-32-protected packets to the **inactive** A/B slot (`last_good_slot ^ 1`) with automatic ARQ retries, runs 6-layer on-device validation (`CMD_END`), and boots the new slot in probation mode (`CMD_BOOT`).

### 5. Wire Circuit & Provision ESP32 NVS
1. With USB disconnected, wire the 3-pin sensing circuit per the **Wiring Diagram** above.
2. Open Serial Monitor at **`115200` baud** with **Newline** (or **Both NL & CR**) when running the main app.
3. Press **Enter** (or send `START`) and enter the **3** network settings (`WiFi SSID`, `WiFi Password`, `Mosquitto Broker IP`). Type `RESTART` at any step to start over, `RESET` anytime to wipe NVS, `ROLLBACK` to switch immediately to the backup A/B slot, or `BOOTLOAD` (or hold the `BOOT` button `GPIO 0` for 2 s) to enter the UART bootloader.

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

## Hardware, A/B Rollback & mTLS Verification Checklist

1. **A/B Round-Robin & Backup Preservation:** Flash `esp32_secure_mqtt_led.bin` into `app_0` and verify `Online.` + `CONFIRMED` in `--info`; then flash `test_app` and verify it automatically targets `app_1` while `app_0` remains intact and `CONFIRMED`.
2. **Manual Rollback:** Run `uart_flasher.py --rollback` (or send `ROLLBACK` over UART) and verify instant switching between `app_0` and `app_1`; verify `--rollback` rejects cleanly with `ERR_NO_BACKUP_SLOT` when the inactive slot is empty/invalid.
3. **Automatic Crash Rollback:** Flash `firmware/test_app/build_crash_test/esp32_test_app.bin` into the inactive slot; verify it calls `abort()` before confirming, Stage-2 marks it `ABORTED`, `uart_boot` prints `[BOOT] AUTO-ROLLBACK #...`, increments `rollback_count`, invalidates the faulty slot, and automatically boots the backup `mqtt-v4.1` slot back to `Online.`.
4. **mTLS & ACL Enforcement:** Verify connecting without `--cert`/`--key` is rejected at the TLS layer (`peer did not return a certificate`), and attempting to publish to `led/integrity` using `mqttx.crt` is denied by `mosquitto/aclfile`.
5. **LED Control & GPIO Integrity:** Subscribe to `led/status` and `led/integrity` (expect retained `OK: GPIO connections healthy`), publish `ON` / `OFF` to `led/control`, and verify reversible open/VGND/short fault injection (~15 s = 3 checks per transition).

---

## Troubleshooting

| Symptom / Error | Likely Cause & Fix |
| :--- | :--- |
| CMake error: `Missing main/certs/client_cert.pem or main/certs/client_key.pem` | Client cert/key are gitignored. Run `cd mosquitto && ./generate_certs.sh <BROKER_LAN_IP>` first. |
| Serial Monitor prints only `Online.` (or `Offline. Type RESET to reconfigure.`) | Expected in Production Mode (`CONFIG_APP_PRODUCTION_MODE=y`). Toggle it off in ESP-IDF Menuconfig to view connection, mTLS, A/B slot, and ADC debug logs. |
| `ERR_NO_BACKUP_SLOT` on `--rollback` | Only one valid slot currently exists (e.g., fresh install or after an automatic crash rollback invalidated the faulty slot). |
| Newly flashed main app rolls back before printing `Online.` | In probation mode, the main app confirms itself upon `MQTT_EVENT_CONNECTED`. Verify Wi-Fi, Mosquitto (`./mosquitto/start_broker.sh`), and NVS credentials are reachable before resetting the board during initial probation. |
| MQTTX fails to connect (`peer did not return a certificate` / `unknown ca`) | Load **all three** files in MQTTX: CA (`mosquitto/certs/ca.crt`), Client Certificate (`mosquitto/certs/mqttx.crt`), and Client Key (`mosquitto/certs/mqttx.key`), and leave Username/Password empty. Re-import all three whenever `generate_certs.sh` is re-run. |
| `Denied PUBLISH` / `Not authorized` in Mosquitto log | Expected ACL enforcement: `mqttx-controller` can only publish to `led/control` and read `led/status` & `led/integrity`; `esp32-led-subscriber` can only read `led/control` and write `led/status` & `led/integrity`. |
| `unexpected electrical response` on a working LED | Disable Production Mode in Menuconfig, read `HW probe (mV)` values, and calibrate `CONFIG_APP_THRESH_*_MV` for the target LED/resistors. |

---

## Security Notes

- **Mutual TLS (`mTLS`) Authentication:** Both broker and clients authenticate via CA-signed X.509 certificates (`serverAuth` vs `clientAuth` EKUs) during the TLS 1.2+ handshake; uncertified clients are dropped before MQTT starts.
- **Least-Privilege Topic ACLs:** Mosquitto derives each session's identity from the verified certificate `CN` (`use_identity_as_username true`) and enforces per-topic read/write rules via [`mosquitto/aclfile`](mosquitto/aclfile).
- **Minimal Serial Exposure:** `CONFIG_APP_PRODUCTION_MODE=y` suppresses network topology, IPs, broker host/port, topics, and ADC logs from USB Serial; credentials are never printed in either mode.
- **At-Rest Protection:** TF-PSA-Crypto AES-128-CTR encrypted NVS keyed to the ESP32's hardware eFuse MAC with per-write hardware-TRNG IVs.
- **Never Commit Private Keys:** Keep `mosquitto/certs/*.key`, `mosquitto/certs/*.crt` leaf certs, and `main/certs/client_cert.pem` / `main/certs/client_key.pem` out of version control (all enforced in [`.gitignore`](.gitignore)).
