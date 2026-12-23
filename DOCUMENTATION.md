# ESP32 MQTT LED Control — Version 4.1 (`v4.1` — A/B Round-Robin UART Bootloader & mTLS, Native ESP-IDF) Documentation

## 1. Overview

**Version 4.1 (`v4.1` on the `esp-idf` branch)** upgrades the native ESP-IDF `v6.1.1` firmware architecture with **two symmetric application partitions (`app_0` and `app_1`)** in a **RAID-1 / backup-style round-robin** configuration, **probation self-test confirmation**, **automatic crash rollback**, and **instant manual rollback**:

1. **Minimal Custom A/B UART Bootloader (`firmware/bootloader/main/bootloader_main.c`):** Self-contained, zero-Wi-Fi/zero-TLS bootloader (`~186 KB`, `v4.1-ab-1.0`) installed once via USB-UART (no JTAG) into `uart_boot` (`factory @ 0x010000`, `384 KB`).
2. **Dual-Slot A/B Round-Robin Partition Table (`partitions.csv`):** Isolates `nvs` (`0x009000`, `20 KB`), `otadata` (`0x00E000`, `8 KB`), `uart_boot` (`0x010000`, `384 KB`), **`app_0` (`ota_0 @ 0x070000`, `1728 KB`)**, **`app_1` (`ota_1 @ 0x220000`, `1728 KB`)**, and `boot_meta` (`0x3D0000`, `64 KB`). Every firmware update writes exclusively to the **inactive** slot (`last_good_slot ^ 1`), leaving the confirmed working firmware untouched as a hot backup.
3. **Packet-Based UART Protocol v2 (`components/boot_protocol/` + `tools/uart_flasher.py`):** Transfers compiled `.bin` firmwares over `115200` baud UART in CRC-32-protected framed packets (`≤1024 B` payload) with stop-and-wait ARQ retries (`ACK`/`NAK`), idempotent duplicate packet handling, lazy sector erase (`OTA_WITH_SEQUENTIAL_WRITES`), dual-slot inspection (`CMD_GET_INFO`), and host-triggered rollback (`CMD_ROLLBACK = 0x08`).
4. **6-Layer Validation + Probation & Automatic Crash Rollback:** On `CMD_END`, the bootloader verifies exact byte length, ESP32 image integrity (`esp_ota_end`), **full flash read-back IEEE CRC-32 and TF-PSA-Crypto SHA-256**, persists CRC-32-protected `boot_ab_metadata_t` in `boot_meta`, and sets `otadata` to the new slot in `ESP_OTA_IMG_NEW` → `ESP_OTA_IMG_PENDING_VERIFY` state (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`). Newly booted apps must pass their self-test and call `boot_meta_confirm_running_app()` (main app: upon `MQTT_EVENT_CONNECTED`; `test_app`: after 2 s alive). If an unconfirmed firmware crashes or resets before confirming, Stage-2 marks it `ESP_OTA_IMG_ABORTED` and returns to `uart_boot`, which invalidates the failed slot, increments `rollback_count`, verifies the backup slot, and boots the backup automatically.
5. **JTAG-Free Re-Entry, Manual Rollback & Full `v3` Features Preserved:** Running applications (`main/app_main.c`, `main/serial_console.c`, and `firmware/test_app/main/test_app_main.c`) accept `BOOTLOAD` / `UPDATE` (or 2 s `GPIO 0` hold) to enter `uart_boot`, and `ROLLBACK` to switch immediately to the backup A/B slot, while retaining all `v3` mTLS, per-CN ACL, TF-PSA-Crypto AES-128-CTR encrypted NVS, 3-pin GPIO integrity, and Production/Development mode features.

---

## 1.5 A/B Bootloader Architecture, Memory Map & UART Packet Protocol `v2` (`v4.1`)

### Flash Partition Layout (`partitions.csv`, 4 MB Flash)

```text
0x001000 ┌──────────────────────────────────────────────────────────┐
         │ ESP-IDF Stage-2 Bootstrap (28 KB, rollback enabled)      │
0x008000 ├──────────────────────────────────────────────────────────┤
         │ Custom Partition Table (4 KB)                            │
0x009000 ├──────────────────────────────────────────────────────────┤
         │ nvs (20 KB) — Encrypted Wi-Fi & Broker IP (preserved)    │
0x00E000 ├──────────────────────────────────────────────────────────┤
         │ otadata (8 KB) — Active Slot & Rollback State Machine    │
0x010000 ├──────────────────────────────────────────────────────────┤
         │ uart_boot [factory] (384 KB)                             │
         │   Native ESP-IDF Minimal A/B UART Bootloader (~186 KB)   │
0x070000 ├──────────────────────────────────────────────────────────┤
         │ app_0 [ota_0] (1728 KB)                                  │
         │   Application Slot A (Active or Untouched Backup)        │
0x220000 ├──────────────────────────────────────────────────────────┤
         │ app_1 [ota_1] (1728 KB)                                  │
         │   Application Slot B (Inactive Target or Backup)         │
0x3D0000 ├──────────────────────────────────────────────────────────┤
         │ boot_meta [data/0x40] (64 KB)                            │
         │   CRC-32-Protected boot_ab_metadata_t (v2 A/B records)   │
0x3E0000 └──────────────────────────────────────────────────────────┘
```

### Binary UART Frame Format (`115200` baud, 8N1, Protocol `v2`)

| Field | Offset | Size | Description |
| :--- | :---: | :---: | :--- |
| `SYNC0`, `SYNC1` | `0` | `2 B` | Fixed frame preamble `0xAA`, `0x55`. |
| `TYPE` | `2` | `1 B` | Command or response code (`CMD_PING`..`CMD_ROLLBACK`, `RESP_ACK`/`PONG`/`INFO`/`NAK`). |
| `SEQ` | `3` | `2 B LE` | Packet sequence number (`0..N-1` for `CMD_DATA`; `0xFFFB..0xFFFF` for control commands). |
| `LEN` | `5` | `2 B LE` | Payload byte length (`0..1024`). |
| `PAYLOAD` | `7` | `LEN B` | Packed little-endian payload struct (`boot_pong_payload_t`, `boot_info_payload_t`, etc.) or raw firmware chunk. |
| `CRC32` | `7 + LEN` | `4 B LE` | Standard IEEE 802.3 CRC-32 (`0xEDB88320`) over `[TYPE | SEQ | LEN | PAYLOAD]`. |

### Round-Robin Transfer, Probation & Rollback Flow

1. **Bootloader Entry:** `tools/uart_flasher.py` sends `BOOTLOAD\r\n` (if an app is running, it switches `otadata` back to `factory` and restarts) and polls `CMD_PING` until `RESP_PONG` returns both slot regions (`app_0`, `app_1`), `active_slot`, `last_good_slot`, `target_slot` (`last_good_slot ^ 1`), and `rollback_count`.
2. **Session Init (`CMD_BEGIN`):** Host sends `image_size`, `image_crc32`, `image_sha256[32]`, and `fw_version[32]`. Bootloader selects the **inactive** `target_slot`, invalidates *only* that target slot in `boot_meta` (keeping the backup slot 100% untouched), and opens `esp_ota_begin(s_slot_parts[target_slot], OTA_WITH_SEQUENTIAL_WRITES)`.
3. **Packet Stream (`CMD_DATA`):** Host sends sequential `1024`-byte chunks; bootloader checks frame CRC-32 and `SEQ`, writes to flash via `esp_ota_write`, and replies `RESP_ACK` (or `RESP_NAK` on CRC error, triggering automatic host retry; duplicate retries are handled idempotently).
4. **6-Layer Validation (`CMD_END`):** Bootloader verifies exact byte count, runs `esp_ota_end()`, reads back every written byte from `target_slot` to recompute IEEE CRC-32 + TF-PSA-Crypto SHA-256, writes `boot_ab_metadata_t` with `slots[target_slot].valid = 1`, `confirmed = 0`, `pending_slot = target_slot`, and selects `target_slot` in `otadata` (`ESP_OTA_IMG_NEW`).
5. **Probation Execution (`CMD_BOOT`):** Host sends `CMD_BOOT`; bootloader acknowledges and calls `esp_restart()`. Stage-2 transitions `target_slot` to `ESP_OTA_IMG_PENDING_VERIFY` and executes it.
6. **Self-Test Confirmation or Automatic Crash Rollback:**
   - **Healthy App:** Main app confirms on `MQTT_EVENT_CONNECTED` (and `test_app` after 2 s alive) via `boot_meta_confirm_running_app()`, calling `esp_ota_mark_app_valid_cancel_rollback()` and promoting `last_good_slot = running_slot` with `confirmed = 1` and `pending_slot = BOOT_SLOT_NONE`.
   - **Crashing / Faulty App:** If the unconfirmed app calls `abort()`, panics, or resets before confirming, Stage-2 marks `target_slot` as `ESP_OTA_IMG_ABORTED` and falls back to `uart_boot`. On startup, `uart_boot` detects `pending_slot` is aborted, marks it invalid, increments `rollback_count`, verifies `last_good_slot` from flash, and immediately boots the untouched backup slot.
7. **Manual Rollback (`CMD_ROLLBACK` / Serial `ROLLBACK`):** Either `python3 tools/uart_flasher.py --port /dev/ttyUSB0 --rollback` (via `uart_boot`, which performs full flash read-back verification of the backup slot first) or sending `ROLLBACK` on the running app's UART console switches `otadata` and `boot_meta` to the other valid A/B slot and reboots. Previously confirmed backup slots cancel Stage-2's probation timer immediately on startup so offline rollbacks never trigger false rollbacks.

### Fault Tolerance Comparison (`v4` Single-Slot vs. `v4.1` Dual-Slot A/B)

| Scenario | Single-App Layout (`v4`) | Dual-Slot A/B Round-Robin (`v4.1`) |
| :--- | :--- | :--- |
| **USB disconnected / power lost mid-flash** | Active app erased; board stays in `uart_boot` until re-flashed | Only the **inactive** slot is touched; `uart_boot` automatically boots the untouched confirmed backup slot after 5 s |
| **Corrupted `.bin` transmitted** | Rejected on `CMD_END`; previous app already overwritten | Rejected on `CMD_END`; confirmed backup slot remains intact and bootable |
| **Valid `.bin` that crashes or hangs after boot** | Crash-loops until manual intervention | Stage-2 marks slot `ABORTED` → `uart_boot` automatically rolls back to the verified backup slot and increments `rollback_count` |
| **Bad release discovered after deployment** | Must re-flash previous `.bin` over UART | Instant 1-second rollback via `--rollback` or UART `ROLLBACK` |
| **NVS Wi-Fi & broker credentials** | Preserved across updates | Preserved across all A/B updates and rollbacks |

### A/B Round-Robin Transfer & Crash-Rollback Sequence

```mermaid
sequenceDiagram
    participant PY as Python Flasher (tools/uart_flasher.py)
    participant A0 as Slot app_0 (Confirmed Backup)
    participant BL as uart_boot (0x010000)
    participant A1 as Slot app_1 (Inactive Target)

    Note over PY,A0: Step 1: Enter bootloader from confirmed app_0
    PY->>A0: "BOOTLOAD\r\n" (115200 baud)
    A0->>BL: Set otadata -> factory, esp_restart()

    Note over PY,BL: Step 2: Handshake & round-robin target selection
    PY->>BL: CMD_PING (seq=0)
    BL-->>PY: RESP_PONG (v4.1-ab-1.0, active=app_0, last_good=app_0, target=app_1)

    Note over PY,A1: Step 3: Flash ONLY inactive slot app_1 (app_0 untouched!)
    PY->>BL: CMD_BEGIN (size, CRC32, SHA-256, version)
    BL->>A1: Invalidate app_1 metadata only + esp_ota_begin(app_1)
    BL-->>PY: RESP_ACK (seq=0xFFFE)
    PY->>BL: CMD_DATA (seq=0..N-1, 1024 B chunks, CRC32 ARQ)
    BL->>A1: esp_ota_write(1024 B)
    BL-->>PY: RESP_ACK / RESP_NAK (retry on CRC error)

    Note over PY,A1: Step 4: 6-Layer Validation & Probation Boot
    PY->>BL: CMD_END (seq=0xFFFF)
    BL->>A1: Size + esp_ota_end + Read-back CRC32 & SHA-256 + boot_meta (pending=app_1)
    BL-->>PY: RESP_ACK (VerifyResult: target=app_1, backup=app_0)
    PY->>BL: CMD_BOOT (seq=0xFFFD)
    BL->>A1: Reboot into app_1 (ESP_OTA_IMG_PENDING_VERIFY)

    alt Healthy Firmware
        A1->>A1: Passes self-test (MQTT connected / 2s test_app)
        A1->>A1: boot_meta_confirm_running_app() -> VALID, last_good=app_1
    else Faulty / Crashing Firmware (e.g. build_crash_test)
        A1--xBL: abort() / panic before confirming -> Stage-2 marks app_1 ABORTED
        BL->>A0: Detects aborted pending_slot -> invalidates app_1, rollbacks++, verifies app_0
        BL->>A0: Automatically boots untouched backup app_0 -> Online!
    end
```

---

## 2. System Architecture

```mermaid
flowchart TD
    subgraph Host["MQTT Broker Host (<BROKER_LAN_IP>)"]
        MQTTX["MQTTX Client\nmqttx.crt + mqttx.key\n(CN=mqttx-controller)"]
        Mosquitto["Eclipse Mosquitto Broker\nPort 8883 (mTLS 1.2+)\nrequire_certificate true\nuse_identity_as_username true\nacl_file aclfile"]
        MQTTX -- "mTLS 1.2+ (Client Cert Verified)\nlocalhost:8883" --> Mosquitto
    end

    Router["Wi-Fi Router (Local LAN)"]

    subgraph ESP32["ESP32 DevKit (Native ESP-IDF mTLS Client + Integrity Monitor)"]
        NVS["Hardened Encrypted NVS\nWi-Fi + Broker IP (PSA AES-128-CTR)\n(main/nvs_creds.c)"]
        TLS["esp_mqtt_client + esp-tls (mbedTLS)\n1024 B Buffer | 15s Timeout\nca_cert.pem + client_cert.pem + client_key.pem\n(CN=esp32-led-subscriber)"]
        Mode["Menuconfig Mode Gate\nCONFIG_APP_PRODUCTION_MODE (y=Prod / n=Dev)"]
        Probe["4-Step GPIO Integrity Engine\nBoot + Periodic 5s esp_timer\n3-Count Debounce"]
        Pins["GPIO 2 (LED Drive)\nGPIO 18 (Open-Drain VGND)\nGPIO 35 (ADC1_CH7 Sense)"]
        NVS --> TLS
        TLS --> Probe
        Probe --> Pins
        Mode -. "Controls Serial & ESP-IDF Logs" .-> TLS
    end

    Circuit(("External LED Circuit\nR1=330Ω | LED | R2=220Ω | R3=10kΩ"))

    Mosquitto -- "led/control : ON / OFF (ACL: read)" --> Router
    Router --> TLS
    TLS -. "led/status : LED turned ON/OFF\nled/integrity (retained) : OK / FAULT (ACL: write)" .-> Router
    Router -.-> Mosquitto
    Mosquitto -.-> MQTTX
    Pins <--> Circuit
```

---

## 3. Directory & File Structure (`esp-idf` Branch — `v4.1`)

```text
.
├── CMakeLists.txt                   # Root ESP-IDF project (Main mTLS MQTT LED App)
├── sdkconfig.defaults               # 4 MB flash, custom partitions.csv, rollback enabled, mTLS defaults
├── partitions.csv                   # Custom 4 MB A/B partition table (uart_boot @ 0x10000, app_0 @ 0x70000, app_1 @ 0x220000, boot_meta @ 0x3D0000)
├── esp-idf.code-workspace           # Multi-root Antigravity IDE workspace (Main App, Bootloader, Test App)
├── components/
│   └── boot_protocol/               # Shared ESP-IDF component (boot_protocol.h v2, boot_meta.h / boot_meta.c)
├── main/
│   ├── CMakeLists.txt               # Embeds mTLS PEM certs via EMBED_TXTFILES
│   ├── idf_component.yml            # Managed dependency: espressif/mqtt
│   ├── Kconfig.projbuild            # Menuconfig GUI options (Prod/Dev mode, MQTT, GPIO, thresholds)
│   ├── app_main.c                   # Wi-Fi, NTP, mTLS MQTT client, A/B self-confirmation & main loop
│   ├── nvs_creds.c / .h             # TF-PSA-Crypto AES-128-CTR encrypted NVS (eFuse MAC key)
│   ├── gpio_integrity.c / .h        # ADC1 oneshot + line-fitting calibration + 4-step fault probe
│   ├── serial_console.c / .h        # Non-blocking UART0 console (START/RESTART/RESET/BOOTLOAD/ROLLBACK)
│   └── certs/                       # Tracked ca_cert.pem + gitignored client_cert.pem / client_key.pem
├── firmware/
│   ├── bootloader/                  # Native ESP-IDF v4.1 A/B UART bootloader (factory @ 0x010000)
│   └── test_app/                    # Native ESP-IDF sample test app (+ CONFIG_TEST_APP_SIMULATE_CRASH)
├── tools/
│   ├── uart_flasher.py              # Python v2 A/B UART firmware flasher, slot inspector & rollback CLI
│   ├── idf_build_and_install.sh     # Builds all targets (+ build-crash-test) & one-time bootloader installer
│   └── requirements.txt             # Python dependency (pyserial)
├── hardware/
│   └── diagram.json                 # Wokwi breadboard circuit definition for the 3-pin sensing hardware
├── mosquitto/
│   ├── mosquitto.conf               # Mosquitto mTLS 1.2+, CN identity & ACL broker config
│   ├── aclfile                      # Per-certificate-CN least-privilege topic ACLs
│   ├── generate_certs.sh            # OpenSSL 4-cert mTLS PKI & PEM exporter (main/certs/)
│   ├── start_broker.sh              # Starts Mosquitto from mosquitto/ directory
│   └── certs/                       # Generated ca.crt + gitignored keys & leaf certs (server, esp32, mqttx)
├── wowki_diagram.png                # Wokwi breadboard circuit diagram
├── README.md                        # Setup, A/B UART bootloader workflow, wiring & verification guide
└── DOCUMENTATION.md                 # This comprehensive technical documentation
```

---

## 3.5 Mutual TLS (mTLS) PKI & ACL Architecture

| Certificate / File | Subject `CN` | Key Usage / EKU | Role | Tracked in Git? |
| :--- | :--- | :--- | :--- | :---: |
| `mosquitto/certs/ca.crt` & `main/certs/ca_cert.pem` | `ESP32-LED-MQTT-CA` | `CA:TRUE`, `keyCertSign`, `cRLSign` | Root CA pinned on ESP32, Mosquitto, and MQTTX | Yes *(public cert)* |
| `mosquitto/certs/server.crt` + `server.key` | `<BROKER_LAN_IP>` | `CA:FALSE`, `serverAuth`, SAN (`<IP>`, `127.0.0.1`, `localhost`) | Authenticates Mosquitto to clients | **No** *(gitignored)* |
| `mosquitto/certs/esp32.crt` + `esp32.key` | `esp32-led-subscriber` | `CA:FALSE`, `clientAuth` | Authenticates ESP32 to Mosquitto (exported to `main/certs/client_cert.pem` & `client_key.pem`) | **No** *(gitignored)* |
| `mosquitto/certs/mqttx.crt` + `mqttx.key` | `mqttx-controller` | `CA:FALSE`, `clientAuth` | Authenticates MQTTX / CLI operator to Mosquitto | **No** *(gitignored)* |

**Topic ACL Matrix (`mosquitto/aclfile`):**
- `user esp32-led-subscriber`: `topic read led/control`, `topic write led/status`, `topic write led/integrity`
- `user mqttx-controller`: `topic write led/control`, `topic read led/status`, `topic read led/integrity`
- Uncertified clients are dropped at the TLS handshake (`peer did not return a certificate`); certified clients with unlisted CNs receive zero topic permissions.

### Encrypted NVS Credential Flow (`main/nvs_creds.c`)

```mermaid
flowchart LR
    USER["3 Serial Monitor Prompts\n[1/3] WiFi SSID\n[2/3] WiFi Password\n[3/3] Mosquitto Broker IP"]
    MAC["ESP32 Hardware eFuse MAC\n(Unique 64-bit chip ID)\nXORed with salt"]
    TRNG["ESP32 Hardware TRNG\nesp_random()\nFresh 16-byte random IV"]
    AES["TF-PSA-Crypto AES-128-CTR\nEncrypts each field"]
    NVS["nvs Flash Partition (0x009000)\nStores [16B IV | Ciphertext]\nunder namespace 'creds'"]

    USER --> AES
    MAC -- "16-byte Device Key" --> AES
    TRNG -- "Random IV per write" --> AES
    AES --> NVS
```

### Mutual TLS (`mTLS`) Handshake & ACL Enforcement

```mermaid
sequenceDiagram
    participant ESP as ESP32 (main/app_main.c)
    participant MOS as Mosquitto Broker (:8883)
    participant MX as MQTTX / CLI Controller

    Note over ESP: 1. Decrypt Wi-Fi & Broker IP from NVS<br/>2. Connect Wi-Fi & sync UTC clock via NTP

    ESP->>MOS: TCP connect to <BROKER_LAN_IP>:8883
    MOS-->>ESP: Sends server.crt (signed by Root CA)
    Note over ESP: Verifies server.crt against embedded ca_cert.pem
    ESP->>MOS: Sends client_cert.pem (esp32.crt) + proves client_key.pem
    Note over MOS: require_certificate true:<br/>Verifies esp32.crt against ca.crt<br/>use_identity_as_username true:<br/>Identity = "esp32-led-subscriber"

    Note over ESP,MOS: Encrypted mTLS 1.2+ session established (passwordless)
    Note over ESP: MQTT_EVENT_CONNECTED -> boot_meta_confirm_running_app()<br/>Marks running A/B slot VALID & confirmed!

    ESP->>MOS: SUBSCRIBE led/control
    Note over MOS: aclfile: esp32-led-subscriber read led/control (ALLOWED)

    ESP->>MOS: PUBLISH led/integrity (retained): "OK: GPIO connections healthy"
    Note over MOS: aclfile: esp32-led-subscriber write led/integrity (ALLOWED)

    MX->>MOS: Connect with mqttx.crt + mqttx.key (CN = mqttx-controller)
    MX->>MOS: PUBLISH led/control: "ON"
    Note over MOS: aclfile: mqttx-controller write led/control (ALLOWED)
    MOS->>ESP: Forward "ON" on led/control
    ESP->>MOS: PUBLISH led/status: "LED turned ON"
    MOS->>MX: Forward "LED turned ON"
```

---

## 4. Circuit Redesign for GPIO Health Detection

### 4.1 Schematic & Topology
To detect open circuits, disconnected pins, virtual-ground disconnects, short circuits, and pull-down faults without adding an external current-sense IC, `v2.1` introduces a **controllable open-drain virtual ground (`GPIO 18`)** and an **ADC1 voltage sense node (`GPIO 35`)** at the LED cathode (`Node S`):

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

### 4.2 Critical Wiring Rules
- **Isolate `GPIO 18` from Physical `GND`:** `GPIO 18` acts as a switchable low-side sink (`OUTPUT_OPEN_DRAIN`). Connecting it directly to physical `GND` disables the `onFloat` test and triggers `HW_VGND_STUCK_LOW`. *(Note: In `suggested_circuit.png`, the horizontal wire from `GPIO 18` crosses over the `R3` symbol without a junction dot—do **not** tie them together on a breadboard.)*
- **Place `R3 (10 kΩ)` on the ESP32 Side of the Sensing Jumper:** Tying `R3` directly between `GPIO 35` and physical `GND` ensures that if the jumper wire from `Node S` to `GPIO 35` is unplugged, `GPIO 35` is pulled cleanly to `0 V` rather than floating.
- **Use `ADC1` (`GPIO 35`), Never `ADC2`:** On ESP32, `ADC2` shares hardware with the Wi-Fi radio and cannot be read reliably while Wi-Fi is active. `GPIO 35` is on `ADC1_CH7` (input-only).
- **Native ESP-IDF ADC1 Oneshot + Calibration:** [`main/gpio_integrity.c`](main/gpio_integrity.c) configures `ADC_UNIT_1` / `ADC_CHANNEL_7` with `ADC_BITWIDTH_12` and `ADC_ATTEN_DB_12` plus `adc_cali_create_scheme_line_fitting()` for calibrated millivolt readings.

### 4.3 Component & Electrical Budget (Standard Red LED, 3.3 V Logic)

| Component / Pin | Value / Configuration | Role & Electrical Behavior |
| :--- | :--- | :--- |
| **`GPIO 2` (`CONFIG_APP_LED_GPIO`)** | `GPIO_MODE_OUTPUT` | Active-`HIGH` drive (`3.3 V` ON, `0 V` OFF). |
| **`GPIO 18` (`CONFIG_APP_VGND_GPIO`)** | `GPIO_MODE_OUTPUT_OD` | `LOW` = sinks current through `R2`; `HIGH` = Hi-Z (releases `R2`). |
| **`GPIO 35` (`CONFIG_APP_SENSE_GPIO`)** | `ADC1_CH7`, 12-bit, `ADC_ATTEN_DB_12` | Reads calibrated millivolts at `Node S` via `adc_oneshot_read()` + `adc_cali_raw_to_voltage()`. |
| **`R1`** | `330 Ω` | High-side current-limiting resistor (`GPIO 2` → LED anode). |
| **`R2`** | `220 Ω` | Low-side current-sense resistor (`Node S` → `GPIO 18`). Gives `I_LED ≈ V_onSink / R2`. |
| **`R3`** | `10 kΩ` | External pull-down resistor (`GPIO 35` → physical `GND`). |
| **LED** | Standard Red (`Vf ≈ 1.8–2.1 V`) | Anode to `R1`, cathode to `Node S`. |

**Expected Operating Points:**
- **Normal LED Current (`onSink`):** `I_LED ≈ (3.3 V - 1.9 V) / (330 Ω + 220 Ω) ≈ 2.5 mA` (safe for ESP32 GPIOs).
- **Typical `vOnSink`:** `~480–680 mV` (well above ESP32 `ADC1` / `12 dB` zero-volt floor of `~142 mV`).
- **Typical `vOnFloat` (`GPIO 18 = Hi-Z`):** `~1450–1750 mV` (current flows through `R3 = 10 kΩ`, `I ≈ 0.16 mA`, raising `Node S` voltage significantly).
- **Short-Circuit Safety:** Even if the LED is dead-shorted, `I_max = 3.3 V / 550 Ω = 6.0 mA`, protecting both `GPIO 2` and `GPIO 18`.

---

## 5. GPIO Hardware Integrity Detection Engine

### 5.1 The 4-Step Non-Invasive Electrical Probe (`main/gpio_integrity.c`)
At boot (`3` initial checks) and every **`5000 ms`** during the main loop (`esp_timer_get_time()`), the ESP32 executes a 4-state measurement sequence:

| Step | `GPIO 2` (`LED`) | `GPIO 18` (`VGND`) | Variable | What It Tests |
| :--- | :--- | :--- | :--- | :--- |
| **1** | `LOW` | `LOW` (sink) | `vOffSink` | Verifies `Node S` is near `0 V` when LED is OFF (detects shorts to `3.3 V` or wrong pin mapping). |
| **2** | `HIGH` | `LOW` (sink) | `vOnSink` | Drives normal LED current through `R1 → LED → R2`; measures `I_LED × R2`. |
| **3** | `HIGH` | `HIGH` (Hi-Z) | `vOnFloat` | Releases `R2` so current diverts through `R3 (10 kΩ)`; verifies `Node S` rises by `deltaMv = vOnFloat - vOnSink` while still showing the LED's forward voltage drop (`< 2500 mV`). |
| **4** | `LOW` | `HIGH` (Hi-Z) | `vOffFloat` | Verifies `R3` pulls `Node S` cleanly back to `0 V` when `GPIO 18` is Hi-Z (detects disconnected `R3` / `GND`). |

**Timing & Flicker Prevention:**
- Each step waits `300 µs` (>500× the circuit's `< 0.5 µs` RC settling time), then averages `4` readings spaced `50 µs` apart.
- Total 4-step probe duration is **`~2.5 ms`** (active ON pulse `~0.5 ms`), immediately restoring the user's commanded LED state—making the probe virtually invisible to the human eye.

### 5.2 Calibration Thresholds (`main/Kconfig.projbuild`)

| Kconfig Symbol | Default Value | Purpose |
| :--- | :--- | :--- |
| `CONFIG_APP_THRESH_OFF_MAX_MV` | `220 mV` | Maximum allowed voltage when `GPIO 2 = LOW` (clears ESP32 `ADC1` `~142 mV` 0 V floor) |
| `CONFIG_APP_THRESH_SINK_MIN_MV` | `250 mV` | Minimum healthy `vOnSink` |
| `CONFIG_APP_THRESH_SINK_MAX_MV` | `950 mV` | Maximum healthy `vOnSink` |
| `CONFIG_APP_THRESH_FLOAT_MIN_MV` | `1000 mV` | Minimum healthy `vOnFloat` |
| `CONFIG_APP_THRESH_DELTA_MIN_MV` | `250 mV` | Minimum voltage rise (`vOnFloat - vOnSink`) when `GPIO 18` releases |
| `CONFIG_APP_THRESH_SHORT_FLOAT_MV` | `2500 mV` | `vOnFloat` above this indicates missing LED forward drop (suspected short) |

### 5.3 Fault Classification Decision Table & Retained MQTT Payloads (`led/integrity`)

Rules are evaluated in strict top-to-bottom priority order inside [`main/gpio_integrity.c`](main/gpio_integrity.c):

| Priority | Condition (mV) | `hw_state_t` Enum | Retained Payload Published to `led/integrity` |
| :---: | :--- | :--- | :--- |
| 1 | `vOffSink >= 220` | `HW_UNEXPECTED_VOLTAGE` | `FAULT: unexpected voltage when LOW (suspected: incorrect GPIO mapping or short to 3.3V on GPIO 2/35)` |
| 2 | `vOffFloat >= 220` | `HW_SUSPECTED_GND` | `FAULT: suspected GND or pull-down fault (suspected: GND or R3 disconnected, or floating Node S)` |
| 3 | `vOnFloat >= 2500` | `HW_SUSPECTED_SHORT` | `FAULT: suspected short circuit (suspected: LED, R1, or R2 shorted, or incorrect GPIO mapping)` |
| 4 | `vOnSink < 250 && vOnFloat < 250` | `HW_OPEN_CIRCUIT` | `FAULT: open circuit or LED removed (suspected: GPIO 2, GPIO 35, R1, LED, or Node S short to GND)` |
| 5 | `vOnSink < 250 && vOnFloat >= 1000` | `HW_SUSPECTED_SHORT` | `FAULT: suspected short circuit (suspected: LED, R1, or R2 shorted, or incorrect GPIO mapping)` |
| 6 | `vOnSink > 950 && deltaMv < 250` | `HW_VGND_OPEN` | `FAULT: virtual GND open (suspected: GPIO 18 or R2 disconnected)` |
| 7 | `vOnSink > 950 && deltaMv >= 250` | `HW_SUSPECTED_SHORT` | `FAULT: suspected short circuit (suspected: LED, R1, or R2 shorted, or incorrect GPIO mapping)` |
| 8 | `250 <= vOnSink <= 950 && (vOnFloat < 1000 || deltaMv < 250)` | `HW_VGND_STUCK_LOW` | `FAULT: virtual GND stuck low (suspected: GPIO 18 or Node S shorted to GND, or incorrect GPIO mapping)` |
| 9 | `250 <= vOnSink <= 950 && vOnFloat >= 1000 && deltaMv >= 250` | `HW_OK` | `OK: GPIO connections healthy` |
| 10 | Fallback (none of above) | `HW_UNEXPECTED_RESPONSE` | `FAULT: unexpected electrical response (suspected: resistor/LED mismatch or incorrect GPIO mapping)` |

### 5.4 Debouncing, Retained Publishing & Retry Throttling

```mermaid
stateDiagram-v2
    [*] --> HW_UNKNOWN
    HW_UNKNOWN --> HW_OK : 3 matching healthy probes
    HW_OK --> PendingFault : Fault detected (count = 1)
    PendingFault --> PendingFault : Same fault (count = 2)
    PendingFault --> HW_OK : Healthy again (glitch ignored)
    PendingFault --> ConfirmedFault : 3 consecutive matches (~15s)\nPublish RETAINED to led/integrity
    ConfirmedFault --> HW_OK : 3 consecutive healthy checks\nPublish RETAINED OK
```

- **3-Sample Confirmation (`CONFIRM_COUNT = 3`):** `gpio_integrity_update()` requires `3` consecutive identical classifications (~`15 s` at runtime) before transitioning the confirmed state and setting `s_integrity_publish_pending = true`. This eliminates transient glitches or wire-bounce false alarms.
- **Retained MQTT Messages:** `try_publish_integrity()` publishes with `retain = 1` (`esp_mqtt_client_publish(..., 0, 0, 1)`), so any dashboard/MQTTX client subscribing later immediately receives the last known hardware health state.
- **Reconnect Sync & Throttling:** On every `MQTT_EVENT_CONNECTED`, the confirmed state is automatically marked pending and republished. Failed publishes retry no faster than every `5000 ms` (`PUBLISH_RETRY_INTERVAL_MS`).

### 5.5 Known Physical Limitations
- **Electrically Indistinguishable Open Faults:** Unplugging `GPIO 2`, unplugging `GPIO 35`, opening `R1`, removing/reversing the LED, or shorting `Node S` to `GND` all yield `~0 V` on `GPIO 35`, so they are grouped under `HW_OPEN_CIRCUIT` with suspected causes listed.
- **Single Sense Node:** Simultaneous multi-pin disconnections report the electrically dominant fault rather than enumerating each pin.
- **Non-Guaranteed `GND`/`R3` Detection:** Breadboard leakage and parasitic capacitance vary; elevated `vOffFloat` is therefore reported as a *suspected* pull-down/GND fault.
- **Recalibration for Different LEDs/Resistors:** Blue/white LEDs (`Vf ≈ 2.8–3.2 V`) or different `R1`/`R2`/`R3` values require inspecting `HW probe (mV)` logs in Development Mode (`CONFIG_APP_PRODUCTION_MODE=n`) and adjusting `CONFIG_APP_THRESH_*_MV` in Menuconfig.

---

## 6. Development Mode vs. Production Mode (`CONFIG_APP_PRODUCTION_MODE`)

Controlled via **ESP-IDF Menuconfig** (`ESP32 Secure MQTT LED (v4 ESP-IDF)` → `Enable Production Mode`, defined in [`main/Kconfig.projbuild`](main/Kconfig.projbuild)):

| Aspect | Development Mode (`CONFIG_APP_PRODUCTION_MODE=n`) | Production Mode (`CONFIG_APP_PRODUCTION_MODE=y`, default) |
| :--- | :--- | :--- |
| **ESP-IDF Internal Logs** | Default verbosity | Suppressed via `esp_log_level_set("*", ESP_LOG_NONE)` |
| **`DEV_PRINTF` Macro** | Expands to `printf(...) + fflush(stdout)` | Compiled out to a no-op (`do {} while (0)`) |
| **Serial Startup & Network Logs** | Running A/B slot (`app_0` / `app_1`), Wi-Fi IP, NTP status, Mosquitto URI, A/B confirmation, mbedTLS errors | Suppressed. Prints only `Online.` on connect, or `Offline. Type RESET to reconfigure.` after 60 Wi-Fi ticks |
| **MQTT Payload & ADC Telemetry** | Prints every incoming command and every `HW probe (mV)` reading | Suppressed from Serial Monitor |
| **Credential Exposure** | **Never** prints Wi-Fi SSID/password or client private keys | **Never** prints Wi-Fi SSID/password or client private keys |
| **First-Boot Provisioning, `RESET`, `BOOTLOAD`, `ROLLBACK`** | Fully active | Fully active |
| **Encrypted MQTT Publishing** | Publishes to `led/status` and `led/integrity` | Publishes to `led/status` and `led/integrity` identically |

### Application Runtime Lifecycle (`main/app_main.c`)

```mermaid
flowchart TD
    S0["app_main() starts"] --> S1{"CONFIG_APP_PRODUCTION_MODE?"}
    S1 -- "y (Prod)" --> S1A["Silence ESP-IDF logs\nCompile out DEV_PRINTF"]
    S1 -- "n (Dev)" --> S1B["Enable Serial debug logs\nPrint running A/B slot (app_0 / app_1)"]
    S1A --> S2
    S1B --> S2
    S2["psa_crypto_init() + nvs_flash_init()\nserial_console_init() (GPIO 0 LOW? -> uart_boot)"] --> S3["gpio_integrity_init()\nIf slot already confirmed in boot_meta:\ncancel Stage-2 probation immediately"]
    S3 --> S4{"nvs_creds_load()\nsucceeds?"}
    S4 -- "NO (Empty/Corrupt)" --> S4A["serial_console_provision_nvs()\n3 prompts (also listens for BOOTLOAD)"]
    S4 -- "YES" --> S5["Run 3 initial GPIO health probes"]
    S4A --> S5
    S5 --> S6["wifi_init_and_connect() + sync_time_ntp()\n(polled serial_console_poll() for RESET/BOOTLOAD/ROLLBACK)"]
    S6 --> S7["mqtt_start_mtls() on port 8883\n(embedded ca_cert.pem + client_cert.pem + client_key.pem)"]
    S7 --> S8["MQTT_EVENT_CONNECTED:\n1. boot_meta_confirm_running_app() (cancel rollback!)\n2. Subscribe led/control\n3. Publish 'ESP32 connected' & retained led/integrity\n4. Print 'Online.' in Prod mode"]
    S8 --> L0["Main loop repeats every 50 ms:\n1. serial_console_poll() -> RESET / BOOTLOAD / ROLLBACK / GPIO 0 hold\n2. Every 5s -> gpio_integrity_update()\n3. try_publish_integrity() if state changed"]
```

---

## 7. Reliability & Security Hardening (`v2.1` → `v4.1`)

1. **Dual-Slot A/B Round-Robin & Automatic Rollback (`v4.1`):**
   - Updates always target the inactive slot (`last_good_slot ^ 1`); manual rollback (`CMD_ROLLBACK` and UART `ROLLBACK`) requires the backup slot to be **both valid and previously confirmed** (`confirmed == 1`) so an unconfirmed/crashing binary can never be promoted to `last_good_slot`.
   - `handle_begin()` resets `otadata` away from `target_slot` before erasing, preventing a mid-flash power loss from ever leaving `otadata` pointing at a partially erased partition.
   - `ensure_boot_partition()` avoids duplicate `otadata` sector writes on `CMD_BOOT` and auto-boot so Stage-2 rollback triggers reliably on the very first crash.
2. **Mutual TLS (`mTLS`) & ACL Enforcement (`v3`):**
   - `mosquitto/mosquitto.conf` enforces `require_certificate true`, `use_identity_as_username true`, `allow_anonymous false`, and `acl_file aclfile`.
   - `main/CMakeLists.txt` embeds `ca_cert.pem`, `client_cert.pem`, and `client_key.pem` via `EMBED_TXTFILES` and fails the build early if gitignored client certs have not been generated.
3. **Hardened `main/nvs_creds.c`:**
   - Encrypts `wifi_ssid`, `wifi_pass`, and `mqtt_host` using TF-PSA-Crypto AES-128-CTR keyed to the ESP32 hardware eFuse MAC with fresh hardware-TRNG IVs (`esp_random()`), validating printable ASCII and NUL-termination on decrypt.
   - NVS resides in its own `0x009000` partition and is preserved untouched across all A/B flashes and rollbacks.
4. **Robust Non-Blocking UART Console (`main/serial_console.c`):**
   - Drains stray USB-bridge bytes at boot, supports `START`, `RESTART`, `RESET`, `BOOTLOAD` / `UPDATE`, and `ROLLBACK`, works with any Serial Monitor line ending (including a `400 ms` inactivity fallback), and supports hardware `GPIO 0` (`BOOT` button) re-entry.
5. **Network & TLS Hardening (`main/app_main.c`):**
   - `esp_mqtt_client` configured with a `1024`-byte buffer, `15 s` network timeout, `3 s` automatic reconnect, and `WIFI_STORAGE_RAM` to prevent redundant flash wear.

---

## 8. Setup, Calibration & Verification Checklist

1. **Broker & mTLS PKI Setup:**
   ```bash
   cd mosquitto
   ./generate_certs.sh <BROKER_LAN_IP>
   ./start_broker.sh
   ```
   *(In MQTTX, import `mosquitto/certs/ca.crt`, `mosquitto/certs/mqttx.crt`, and `mosquitto/certs/mqttx.key`, leaving Username/Password empty.)*
2. **Build & Install A/B UART Bootloader (One-Time, No JTAG):**
   ```bash
   ./tools/idf_build_and_install.sh build-all
   ./tools/idf_build_and_install.sh build-crash-test
   ./tools/idf_build_and_install.sh install-bootloader /dev/ttyUSB0
   ```
3. **Flash & Verify A/B Round-Robin, Manual Rollback & Automatic Crash Rollback:**
   - Flash `build/esp32_secure_mqtt_led.bin` into `app_0` (`--version mqtt-v4.1 --monitor 18`) → verify `Online.` and `app_0: CONFIRMED` via `--info`.
   - Flash `firmware/test_app/build/esp32_test_app.bin` (`--inject-crc-fault 5 --monitor 8`) → verify it automatically targets `app_1` while `app_0` stays untouched and `CONFIRMED`, recovers from the injected CRC error, and confirms `app_1`.
   - Test `--rollback` (and serial `ROLLBACK`) between `app_0` and `app_1`.
   - Flash `firmware/test_app/build_crash_test/esp32_test_app.bin` (`--monitor 24`) → verify `abort()` without confirmation triggers `[BOOT] AUTO-ROLLBACK #1`, increments `rollback_count`, invalidates the faulty slot, and automatically boots the untouched backup slot back to `Online.`.
4. **Verify mTLS, ACLs, LED Control & GPIO Integrity:**
   - Subscribe with `mqttx.crt`/`mqttx.key` to `led/status` and `led/integrity` → verify retained `OK: GPIO connections healthy`.
   - Publish `ON` / `OFF` to `led/control` → verify `LED turned ON` / `LED turned OFF` on `led/status` and steady LED state across 5 s probes.
   - Confirm uncertified clients are rejected at TLS handshake and unauthorized publishes are denied by `mosquitto/aclfile`.
