# ESP32 MQTT LED Control — Version 4 (`v4` — Minimal UART Bootloader & mTLS) Documentation

## 1. Overview

**Version 4 (`v4`)** adds a **minimal custom UART packet-based bootloader**, **strictly separated bootloader and application flash regions**, a **Python host firmware flasher**, and **multi-layer cryptographic application validation** on top of `v3`'s Mutual TLS (mTLS) LED controller:

1. **Minimal Custom UART Bootloader (`bootloader/bootloader.ino`):** Self-contained, zero-Wi-Fi/zero-TLS bootloader (~273 KB) installed once via USB-UART (no JTAG) into the dedicated `uart_boot` (`factory @ 0x10000`) partition.
2. **Separate Bootloader, Application & Metadata Memory Regions (`partitions.csv`):** Isolates `nvs` (`0x9000`, 20 KB), `otadata` (`0xE000`, 8 KB), `uart_boot` (`0x10000`, 512 KB), `app` (`0x90000`, 2048 KB), and `boot_meta` (`0x290000`, 64 KB). Interrupted or corrupted flashes can never overwrite the bootloader or wipe encrypted NVS credentials.
3. **Packet-Based UART Transfer (`bootloader/protocol.h` + `tools/uart_flasher.py`):** Transfers compiled `.bin` firmwares from Python over `115200` baud UART in CRC-32-protected framed packets (`≤1024 B` payload) with stop-and-wait ARQ retries (`ACK`/`NAK`), idempotent duplicate packet handling, and lazy sector erase (`OTA_WITH_SEQUENTIAL_WRITES`).
4. **Validation Before Execution:** Before switching `otadata` and rebooting into `app @ 0x90000`, the bootloader verifies exact byte length, ESP32 image integrity (`esp_ota_end`), **full flash read-back IEEE CRC-32 and SHA-256**, and writes a CRC-32-protected `BootMetadata` record to `boot_meta`.
5. **JTAG-Free Re-Entry & Full `v3` Capabilities Preserved:** Running applications (`MQTT/MQTT.ino` and `test_app/test_app.ino`) accept `BOOTLOAD` / `UPDATE` over UART (or holding `GPIO 0` for 2 s) to return to `uart_boot` seamlessly, while retaining all `v3` mTLS, per-CN ACL, encrypted NVS, 3-pin GPIO integrity, and `PRODUCTION_MODE` features.

---

## 1.5 Bootloader Architecture, Memory Map & UART Packet Protocol (`v4`)

### Flash Partition Layout (`partitions.csv`, 4 MB Flash)

```text
0x001000 ┌─────────────────────────────────────────────────────┐
         │ ESP32 Stage-2 Bootstrap (28 KB)                     │
0x008000 ├─────────────────────────────────────────────────────┤
         │ Custom Partition Table (4 KB)                       │
0x009000 ├─────────────────────────────────────────────────────┤
         │ nvs (20 KB) — Encrypted Wi-Fi & Broker IP           │
0x00E000 ├─────────────────────────────────────────────────────┤
         │ otadata (8 KB) — Active Boot Selector               │
0x010000 ├─────────────────────────────────────────────────────┤
         │ uart_boot [factory] (512 KB)                        │
         │   Minimal Custom UART Bootloader (bootloader.ino)   │
0x090000 ├─────────────────────────────────────────────────────┤
         │ app [ota_0] (2048 KB)                               │
         │   Validated Application (MQTT.ino or test_app.ino)  │
0x290000 ├─────────────────────────────────────────────────────┤
         │ boot_meta [data/0x40] (64 KB)                       │
         │   CRC-32-Protected BootMetadata (size/CRC/SHA-256)  │
0x2A0000 └─────────────────────────────────────────────────────┘
```

### Binary UART Frame Format (`115200` baud, 8N1)

| Field | Offset | Size | Description |
| :--- | :---: | :---: | :--- |
| `SYNC0`, `SYNC1` | `0` | `2 B` | Fixed frame preamble `0xAA`, `0x55`. |
| `TYPE` | `2` | `1 B` | Command or response code (`CMD_PING`..`CMD_GET_INFO`, `RESP_ACK`/`PONG`/`INFO`/`NAK`). |
| `SEQ` | `3` | `2 B LE` | Packet sequence number (`0..N-1` for `CMD_DATA`; `0xFFFC..0xFFFF` for control commands). |
| `LEN` | `5` | `2 B LE` | Payload byte length (`0..1024`). |
| `PAYLOAD` | `7` | `LEN B` | Packed little-endian payload struct or raw firmware chunk. |
| `CRC32` | `7 + LEN` | `4 B LE` | Standard IEEE 802.3 CRC-32 (`0xEDB88320`) over `[TYPE | SEQ | LEN | PAYLOAD]`. |

### Transfer & Validation Flow

1. **Bootloader Entry:** `tools/uart_flasher.py` sends `BOOTLOAD\r\n` (if an app is running, it switches `otadata` back to `factory` and restarts) and polls `CMD_PING` until `RESP_PONG` returns the separate `uart_boot` and `app` memory bounds.
2. **Session Init (`CMD_BEGIN`):** Host sends `image_size`, `image_crc32`, `image_sha256[32]`, and `fw_version[32]`. Bootloader verifies size fits `app`, erases `boot_meta` (preventing partial-image boots on power loss), and opens `esp_ota_begin(app, OTA_WITH_SEQUENTIAL_WRITES)`.
3. **Packet Stream (`CMD_DATA`):** Host sends sequential `1024`-byte chunks; bootloader checks frame CRC-32 and `SEQ`, writes to flash via `esp_ota_write`, and replies `RESP_ACK` (or `RESP_NAK` on CRC error, triggering automatic host retry; duplicate retries are handled idempotently).
4. **Validation (`CMD_END`):** Bootloader verifies exact byte count, runs `esp_ota_end()` (ESP32 image header/segment/checksum validation), reads back every written byte from `app` flash to recompute IEEE CRC-32 + mbedTLS SHA-256, writes `BootMetadata` to `boot_meta`, and sets active boot partition to `app` (`esp_ota_set_boot_partition`).
5. **Execution (`CMD_BOOT`):** Host sends `CMD_BOOT`; bootloader acknowledges, flushes UART, and invokes `esp_restart()`, executing the validated application from `0x090000`.

### Why Separate `uart_boot` and `app` Regions Matter

| Scenario | Single-App Layout (`v1`–`v3`) | Separate `v4` Flash Regions |
| :--- | :--- | :--- |
| **USB disconnected mid-flash** | Board left partially flashed until re-flashed via `esptool`/JTAG | Only `app` (`0x090000`) is modified; `uart_boot` (`0x010000`) remains intact and refuses to boot a partial image |
| **Corrupted `.bin` transmitted** | Can boot invalid bytes and crash-loop | `CMD_END` rejects bad magic/CRC-32/SHA-256 and leaves `otadata` pointing to `uart_boot` |
| **Firmware updates** | Full-chip erase risks wiping settings | `nvs` (`0x009000`) is untouched — encrypted Wi-Fi & broker credentials survive every update |
| **Switching applications (`test_app` ↔ `MQTT`)** | Requires Arduino IDE / `esptool` each time | One Python UART command (`115200` baud) — **no JTAG required** |

### Boot Sequence Flowchart (Power-On to Running Code)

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

> **Note on partition switching:** On ESP32, flash code executes through the hardware MMU cache configured by Stage-2 at boot. Switching between `uart_boot` (`0x010000`) and `app` (`0x090000`) therefore updates `otadata` (`0x00E000`) via `esp_ota_set_boot_partition()` and calls `esp_restart()`.
> - **App → Bootloader:** `esp_ota_set_boot_partition(factory)` erases `otadata` back to `0xFF`.
> - **Bootloader → App:** `esp_ota_set_boot_partition(app)` writes the `ota_0` selection record into `otadata`.

### UART Packet Transfer & Validation Sequence

```mermaid
sequenceDiagram
    participant PY as Python Flasher (tools/uart_flasher.py)
    participant APP as Running App (0x090000)
    participant BL as uart_boot Bootloader (0x010000)
    participant FLASH as ESP32 Flash (app + boot_meta)

    Note over PY,APP: Step 1: Enter bootloader without JTAG
    PY->>APP: "BOOTLOAD\r\n" (115200 baud)
    APP->>FLASH: Erase otadata (0x00E000 -> factory)
    APP->>BL: esp_restart() -> Boots into uart_boot

    Note over PY,BL: Step 2: Handshake & query memory regions
    PY->>BL: CMD_PING (seq=0)
    BL-->>PY: RESP_PONG (v4-boot-1.0, boot=0x10000/512KB, app=0x90000/2048KB)

    Note over PY,FLASH: Step 3: Start session & invalidate old metadata
    PY->>BL: CMD_BEGIN (size, CRC32, SHA-256, version)
    BL->>FLASH: Erase boot_meta (0x290000) first (crash-safe)
    BL->>FLASH: esp_ota_begin(app, OTA_WITH_SEQUENTIAL_WRITES)
    BL-->>PY: RESP_ACK (seq=0xFFFE)

    Note over PY,FLASH: Step 4: Stream 1024-byte packets (Stop-and-Wait ARQ)
    PY->>BL: CMD_DATA (seq=0, bytes 0..1023, CRC32)
    BL->>FLASH: esp_ota_write(1024 bytes)
    BL-->>PY: RESP_ACK (seq=0)

    rect rgb(80, 30, 30)
        Note over PY,BL: Automatic recovery on corrupted packet
        PY->>BL: CMD_DATA (seq=5, corrupted CRC32)
        BL-->>PY: RESP_NAK (seq=5, ERR_BAD_CRC)
        PY->>BL: CMD_DATA (seq=5, retransmitted clean)
        BL->>FLASH: esp_ota_write(1024 bytes)
        BL-->>PY: RESP_ACK (seq=5)
    end

    Note over PY,FLASH: Step 5: 6-Layer Validation before updating otadata
    PY->>BL: CMD_END (seq=0xFFFF)
    BL->>FLASH: 1. Check exact byte count == image_size
    BL->>FLASH: 2. esp_ota_end() -> verify ESP32 image magic 0xE9 & segments
    BL->>FLASH: 3 & 4. Read back flash -> recompute CRC32 & SHA-256
    BL->>FLASH: 5. Write CRC32-protected BootMetadata to boot_meta (0x290000)
    BL->>FLASH: 6. Set otadata -> app (0x090000)
    BL-->>PY: RESP_ACK (VerifyResult: ALL 6 FLAGS PASSED)

    Note over PY,APP: Step 6: Execute validated application
    PY->>BL: CMD_BOOT (seq=0xFFFD)
    BL-->>PY: RESP_ACK (seq=0xFFFD)
    BL->>APP: esp_restart() -> Boots validated app @ 0x090000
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

    subgraph ESP32["ESP32 DevKit (mTLS Client + Integrity Monitor)"]
        NVS["Hardened Encrypted NVS\nWi-Fi + Broker IP (AES-128-CTR)\n(nvs_creds.h)"]
        TLS["WiFiClientSecure + PubSubClient\n512B Buffer | 15s Timeouts\nCA_CERT + CLIENT_CERT + CLIENT_KEY\n(CN=esp32-led-subscriber)"]
        Mode["Build Mode Gate\nPRODUCTION_MODE (1=Prod / 0=Dev)"]
        Probe["4-Step GPIO Integrity Engine\nBoot + Periodic 5s millis()\n3-Count Debounce"]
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

## 3. Directory & File Structure

```text
.
├── partitions.csv              # Custom 4 MB partition table (uart_boot @ 0x10000, app @ 0x90000, boot_meta @ 0x290000)
├── bootloader/
│   ├── bootloader.ino          # Minimal custom UART packet bootloader (factory partition)
│   ├── protocol.h              # Binary packet protocol, IEEE CRC-32 & BootMetadata struct
│   └── partitions.csv          # Synced partition table for Arduino builds
├── MQTT/
│   ├── MQTT.ino                # ESP32 mTLS subscriber, LED controller, GPIO monitor, Prod/Dev modes & BOOTLOAD entry
│   ├── nvs_creds.h             # Hardened AES-128-CTR encrypted NVS manager (Wi-Fi + Broker IP + ASCII check)
│   ├── ca_cert.h               # Root CA certificate header (auto-generated by generate_certs.sh)
│   ├── client_cert.h.example   # Safe template for gitignored MQTT/client_cert.h (CLIENT_CERT + CLIENT_KEY)
│   ├── diagram.json            # Wokwi breadboard circuit definition for the 3-pin sensing hardware
│   └── partitions.csv          # Synced partition table for Arduino builds
├── test_app/
│   ├── test_app.ino            # Lightweight sample application for testing UART flashing & app switching
│   └── partitions.csv          # Synced partition table for Arduino builds
├── tools/
│   ├── uart_flasher.py         # Python packet-based UART firmware flasher & verifier
│   ├── build_and_install.sh    # Build helper & one-time USB-UART bootloader installer
│   └── requirements.txt        # Python dependency (pyserial)
├── mosquitto/
│   ├── mosquitto.conf          # Mosquitto mTLS 1.2+, CN identity & ACL broker config
│   ├── aclfile                 # Per-certificate-CN least-privilege topic ACLs
│   ├── generate_certs.sh       # OpenSSL 4-cert mTLS PKI & header generator
│   ├── start_broker.sh         # Starts Mosquitto from mosquitto/ directory
│   └── certs/                  # Generated ca.crt + gitignored keys & leaf certs (server, esp32, mqttx)
├── wowki_diagram.png           # Wokwi breadboard circuit diagram
├── README.md                   # Setup, UART bootloader workflow, wiring & verification guide
└── DOCUMENTATION.md            # This comprehensive technical documentation
```

---

## 3.5 Mutual TLS (mTLS) PKI & ACL Architecture

| Certificate / File | Subject `CN` | Key Usage / EKU | Role | Tracked in Git? |
| :--- | :--- | :--- | :--- | :---: |
| `mosquitto/certs/ca.crt` | `ESP32-LED-MQTT-CA` | `CA:TRUE`, `keyCertSign`, `cRLSign` | Root CA pinned on ESP32, Mosquitto, and MQTTX | Yes *(public cert)* |
| `mosquitto/certs/server.crt` + `server.key` | `<BROKER_LAN_IP>` | `CA:FALSE`, `serverAuth`, SAN (`<IP>`, `127.0.0.1`, `localhost`) | Authenticates Mosquitto to clients | **No** *(gitignored)* |
| `mosquitto/certs/esp32.crt` + `esp32.key` | `esp32-led-subscriber` | `CA:FALSE`, `clientAuth` | Authenticates ESP32 to Mosquitto (exported to `MQTT/client_cert.h`) | **No** *(gitignored)* |
| `mosquitto/certs/mqttx.crt` + `mqttx.key` | `mqttx-controller` | `CA:FALSE`, `clientAuth` | Authenticates MQTTX / CLI operator to Mosquitto | **No** *(gitignored)* |

**Topic ACL Matrix (`mosquitto/aclfile`):**
- `user esp32-led-subscriber`: `topic read led/control`, `topic write led/status`, `topic write led/integrity`
- `user mqttx-controller`: `topic write led/control`, `topic read led/status`, `topic read led/integrity`
- Uncertified clients are dropped at the TLS handshake (`peer did not return a certificate`); certified clients with unlisted CNs receive zero topic permissions.

### Encrypted NVS Credential Flow (`nvs_creds.h`)

```mermaid
flowchart LR
    USER["3 Serial Monitor Prompts\n[1/3] WiFi SSID\n[2/3] WiFi Password\n[3/3] Mosquitto Broker IP"]
    MAC["ESP32 Hardware eFuse MAC\n(Unique 64-bit chip ID)\nXORed with salt"]
    TRNG["ESP32 Hardware TRNG\nesp_random()\nFresh 16-byte random IV"]
    AES["mbedTLS AES-128-CTR\nEncrypts each field"]
    NVS["nvs Flash Partition (0x009000)\nStores [16B IV | Ciphertext]\nunder namespace 'creds'"]

    USER --> AES
    MAC -- "16-byte Device Key" --> AES
    TRNG -- "Random IV per write" --> AES
    AES --> NVS
```

### Mutual TLS (`mTLS`) Handshake & ACL Enforcement

```mermaid
sequenceDiagram
    participant ESP as ESP32 (MQTT.ino)
    participant MOS as Mosquitto Broker (:8883)
    participant MX as MQTTX / CLI Controller

    Note over ESP: 1. Decrypt Wi-Fi & Broker IP from NVS<br/>2. Connect Wi-Fi & sync UTC clock via NTP

    ESP->>MOS: TCP connect to <BROKER_LAN_IP>:8883
    MOS-->>ESP: Sends server.crt (signed by Root CA)
    Note over ESP: Verifies server.crt against pinned CA_CERT (ca_cert.h)
    ESP->>MOS: Sends CLIENT_CERT (esp32.crt) + proves CLIENT_KEY
    Note over MOS: require_certificate true:<br/>Verifies esp32.crt against ca.crt<br/>use_identity_as_username true:<br/>Identity = "esp32-led-subscriber"

    Note over ESP,MOS: Encrypted mTLS 1.2+ session established (passwordless)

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
- **Avoid `pinMode(SENSE_PIN, INPUT)`:** In ESP32 Arduino Core 3.x, calling `pinMode()` on an ADC pin can conflict with the peripheral manager (`periman`). The sketch configures `analogReadResolution(12)`, `analogSetAttenuation(ADC_11db)`, and primes the channel directly with `(void)analogReadMilliVolts(SENSE_PIN)`.

### 4.3 Component & Electrical Budget (Standard Red LED, 3.3 V Logic)

| Component / Pin | Value / Configuration | Role & Electrical Behavior |
| :--- | :--- | :--- |
| **`GPIO 2` (`LED_PIN`)** | `OUTPUT` | Active-`HIGH` drive (`3.3 V` ON, `0 V` OFF). |
| **`GPIO 18` (`VGND_PIN`)** | `OUTPUT_OPEN_DRAIN` | `LOW` = sinks current through `R2`; `HIGH` = Hi-Z (releases `R2`). |
| **`GPIO 35` (`SENSE_PIN`)** | `ADC1_CH7`, 12-bit, `ADC_11db` | Reads calibrated millivolts at `Node S` via `analogReadMilliVolts()`. |
| **`R1` (`R1_OHMS`)** | `330 Ω` | High-side current-limiting resistor (`GPIO 2` → LED anode). |
| **`R2` (`R2_OHMS`)** | `220 Ω` | Low-side current-sense resistor (`Node S` → `GPIO 18`). Gives `I_LED ≈ V_onSink / R2`. |
| **`R3` (`R3_OHMS`)** | `10 kΩ` | External pull-down resistor (`GPIO 35` → physical `GND`). |
| **LED** | Standard Red (`Vf ≈ 1.8–2.1 V`) | Anode to `R1`, cathode to `Node S`. |

**Expected Operating Points:**
- **Normal LED Current (`onSink`):** `I_LED ≈ (3.3 V - 1.9 V) / (330 Ω + 220 Ω) ≈ 2.5 mA` (safe for ESP32 GPIOs).
- **Typical `vOnSink`:** `~480–680 mV` (well above ESP32 `ADC1` / `ADC_11db` zero-volt floor of `~142 mV`).
- **Typical `vOnFloat` (`GPIO 18 = Hi-Z`):** `~1450–1750 mV` (current flows through `R3 = 10 kΩ`, `I ≈ 0.16 mA`, raising `Node S` voltage significantly).
- **Short-Circuit Safety:** Even if the LED is dead-shorted, `I_max = 3.3 V / 550 Ω = 6.0 mA`, protecting both `GPIO 2` and `GPIO 18`.

---

## 5. GPIO Hardware Integrity Detection Engine

### 5.1 The 4-Step Non-Invasive Electrical Probe (`measureHardwareState()`)
At boot (`3` initial checks) and every **`5000 ms`** during `loop()` (non-blocking `millis()`), the ESP32 executes a 4-state measurement sequence:

| Step | `GPIO 2` (`LED_PIN`) | `GPIO 18` (`VGND_PIN`) | Variable | What It Tests |
| :--- | :--- | :--- | :--- | :--- |
| **1** | `LOW` | `LOW` (sink) | `vOffSink` | Verifies `Node S` is near `0 V` when LED is OFF (detects shorts to `3.3 V` or wrong pin mapping). |
| **2** | `HIGH` | `LOW` (sink) | `vOnSink` | Drives normal LED current through `R1 → LED → R2`; measures `I_LED × R2`. |
| **3** | `HIGH` | `HIGH` (Hi-Z) | `vOnFloat` | Releases `R2` so current diverts through `R3 (10 kΩ)`; verifies `Node S` rises by `deltaMv = vOnFloat - vOnSink` while still showing the LED's forward voltage drop (`< 2500 mV`). |
| **4** | `LOW` | `HIGH` (Hi-Z) | `vOffFloat` | Verifies `R3` pulls `Node S` cleanly back to `0 V` when `GPIO 18` is Hi-Z (detects disconnected `R3` / `GND`). |

**Timing & Flicker Prevention:**
- Each step waits `ADC_SETTLE_US = 300 µs` (>500× the circuit's `< 0.5 µs` RC settling time), then averages `ADC_SAMPLES = 4` readings spaced `50 µs` apart.
- Total 4-step probe duration is **`~2.5 ms`** (active ON pulse `~0.5 ms`), immediately followed by `applyLedState()` to restore the user's commanded LED state—making the probe virtually invisible to the human eye.

### 5.2 Calibration Thresholds (`MQTT/MQTT.ino`)

| Constant | Default Value | Purpose |
| :--- | :--- | :--- |
| `THRESH_OFF_MAX_MV` | `220 mV` | Maximum allowed voltage when `GPIO 2 = LOW` (clears ESP32 `ADC_11db` `~142 mV` 0 V floor) |
| `THRESH_SINK_MIN_MV` | `250 mV` | Minimum healthy `vOnSink` |
| `THRESH_SINK_MAX_MV` | `950 mV` | Maximum healthy `vOnSink` |
| `THRESH_FLOAT_MIN_MV` | `1000 mV` | Minimum healthy `vOnFloat` |
| `THRESH_DELTA_MIN_MV` | `250 mV` | Minimum voltage rise (`vOnFloat - vOnSink`) when `GPIO 18` releases |
| `THRESH_SHORT_FLOAT_MV` | `2500 mV` | `vOnFloat` above this indicates missing LED forward drop (suspected short) |

### 5.3 Fault Classification Decision Table & Retained MQTT Payloads (`led/integrity`)

Rules are evaluated in strict top-to-bottom priority order inside `measureHardwareState()`:

| Priority | Condition (mV) | `HardwareState` Enum | Retained Payload Published to `led/integrity` |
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

- **3-Sample Confirmation (`CONFIRM_COUNT = 3`):** `updateHardwareIntegrity()` requires `3` consecutive identical classifications (~`15 s` at runtime) before transitioning `confirmedHwState` and setting `integrityPublishPending = true`. This eliminates transient glitches or wire-bounce false alarms.
- **Retained MQTT Messages:** `tryPublishIntegrity()` publishes with `retain = true` (`mqtt.publish(MQTT_INTEGRITY_TOPIC, msg, true)`), so any dashboard/MQTTX client subscribing later immediately receives the last known hardware health state.
- **Reconnect Sync & Throttling:** On every MQTT reconnect (`connectMQTT()`), the confirmed state is automatically marked pending and republished. Failed publishes retry no faster than every `5000 ms` (`PUBLISH_RETRY_INTERVAL_MS`).

### 5.5 Known Physical Limitations
- **Electrically Indistinguishable Open Faults:** Unplugging `GPIO 2`, unplugging `GPIO 35`, opening `R1`, removing/reversing the LED, or shorting `Node S` to `GND` all yield `~0 V` on `GPIO 35`, so they are grouped under `HW_OPEN_CIRCUIT` with suspected causes listed.
- **Single Sense Node:** Simultaneous multi-pin disconnections report the electrically dominant fault rather than enumerating each pin.
- **Non-Guaranteed `GND`/`R3` Detection:** Breadboard leakage and parasitic capacitance vary; elevated `vOffFloat` is therefore reported as a *suspected* pull-down/GND fault.
- **Recalibration for Different LEDs/Resistors:** Blue/white LEDs (`Vf ≈ 2.8–3.2 V`) or different `R1`/`R2`/`R3` values require inspecting `HW probe (mV)` logs in Development Mode and adjusting `THRESH_*_MV`.

---

## 6. Development Mode vs. Production Mode (`PRODUCTION_MODE`)

Controlled at the top of `MQTT/MQTT.ino` via preprocessor macro:

```cpp
#ifndef PRODUCTION_MODE
#define PRODUCTION_MODE 1   // 1 = Production (minimal Serial), 0 = Development (full debug logs)
#endif
```

| Aspect | Development Mode (`PRODUCTION_MODE 0`) | Production Mode (`PRODUCTION_MODE 1`) |
| :--- | :--- | :--- |
| **ESP-IDF Internal Logs** | Default verbosity | Suppressed via `esp_log_level_set("*", ESP_LOG_NONE)` |
| **`DEV_PRINT*` Macros** | Expand to `Serial.print/println/printf` | Compiled out to no-ops (`do {} while (0)`) |
| **Serial Startup & Network Logs** | Full Wi-Fi progress, ESP32 IP, NTP status, Mosquitto IP/port, `tlsClient.lastError()` mbedTLS strings | Suppressed. Prints only `Online.` on connect, or `Offline. Type RESET to reconfigure.` after repeated failures (60 Wi-Fi ticks or 5 MQTT failures) |
| **MQTT Payload & ADC Telemetry** | Prints every incoming command and every `HW probe (mV) offSink=... onSink=... onFloat=... offFloat=... delta=... I~=...mA` | Suppressed from Serial Monitor |
| **Credential Exposure** | **Never** prints Wi-Fi SSID/password or client private keys | **Never** prints Wi-Fi SSID/password or client private keys |
| **First-Boot Provisioning & `RESET`** | Fully active | Fully active |
| **Encrypted MQTT Publishing** | Publishes to `led/status` and `led/integrity` | Publishes to `led/status` and `led/integrity` identically |

### Application Runtime Lifecycle (`MQTT/MQTT.ino`)

```mermaid
flowchart TD
    S0["setup() starts"] --> S1{"PRODUCTION_MODE == 1?"}
    S1 -- "YES" --> S1A["Silence ESP-IDF logs\nCompile out DEV_PRINT*"]
    S1 -- "NO" --> S1B["Enable full Serial debug logs\nPrint partition: app @ 0x090000"]
    S1A --> S2
    S1B --> S2
    S2["Check GPIO 0 (BOOT button)\nHeld LOW? -> enterBootloader()"] --> S3["Configure GPIO 2, GPIO 18 (Open-Drain),\nGPIO 35 (ADC1 12-bit 11dB)"]
    S3 --> S4{"NvsCreds::load()\nsucceeds?"}
    S4 -- "NO (Empty/Corrupt)" --> S4A["provisionFromSerial()\n3 prompts (also listens for BOOTLOAD)"]
    S4 -- "YES" --> S5["Run 3 initial GPIO health probes"]
    S4A --> S5
    S5 --> S6["setupWiFi() + syncTime() via NTP\n(polled checkSerialReset() for RESET/BOOTLOAD)"]
    S6 --> S7["Load CA_CERT + CLIENT_CERT + CLIENT_KEY\nconnectMQTT() on port 8883"]
    S7 --> S8["Subscribe led/control\nPublish 'ESP32 connected' & retained led/integrity\nPrint 'Online.' in Prod mode"]
    S8 --> L0["loop() repeats continuously:\n1. checkSerialReset() -> RESET / BOOTLOAD / GPIO 0 hold\n2. Reconnect Wi-Fi / MQTT if dropped\n3. mqtt.loop() -> handle ON/OFF commands\n4. Every 5s -> run 4-step GPIO integrity probe\n5. Publish integrity update if state changed"]
```

---

## 7. Reliability & Security Hardening (`v2.1` → `v3`)

1. **Mutual TLS (`mTLS`) & ACL Enforcement (`v3`):**
   - `mosquitto/mosquitto.conf` enforces `require_certificate true`, `use_identity_as_username true`, `allow_anonymous false`, and `acl_file aclfile`.
   - `MQTT/MQTT.ino` loads `CA_CERT`, `CLIENT_CERT`, and `CLIENT_KEY` onto `WiFiClientSecure` and connects without MQTT passwords (`mqtt.connect(MQTT_CLIENT_ID)`), protected by a `#if __has_include("client_cert.h")` compile guard.
2. **Hardened `nvs_creds.h`:**
   - Stores the 3 network settings (`wifiSsid`, `wifiPass`, `mqttHost`) encrypted with AES-128-CTR + hardware-TRNG IVs, validates `isPrintableAscii()` and `memchr(plain, '\0', dataLen) == nullptr`, and removes legacy `v2`/`v2.1` `"muser"`/`"mpass"` keys on save.
   - Uses `prefs.isKey(keyName)` before reading/removing keys and opens NVS read-write (`false`) in `load()` so first boot does not emit noisy ESP-IDF `NVS NOT_FOUND` logs.
   - `NvsCreds::save()` returns `bool`, allowing `provisionFromSerial()` to detect and retry failed writes.
3. **Robust Serial Provisioning & `RESET`:**
   - `drainSerialInput()` clears stray CP2102/USB-bridge boot bytes.
   - `provisionFromSerial()` waits for Enter (or `START`) with periodic 4 s reminders, supports typing `RESTART` at any of the `[1/3]`–`[3/3]` prompts, rejects spaces in Broker IP, and properly swallows CRLF/LFCR pairs in `readLineBlocking()`.
   - `checkSerialReset()` is completely non-blocking and works regardless of Serial Monitor line-ending setting (Newline, CR, Both, or even No line ending via a 400 ms inactivity fallback).
4. **Network & TLS Hardening:**
   - `PubSubClient` packet buffer set to `512` bytes (`MQTT_BUFFER_SIZE = 512`) so longer `led/integrity` fault messages never truncate or fail to publish.
   - Explicit timeouts: `TLS_HANDSHAKE_TIMEOUT_S = 15` and `MQTT_SOCKET_TIMEOUT_S = 15`.
   - Calls `tlsClient.stop()` before each reconnect attempt to cleanly release stale sockets.
   - Configures `WiFi.persistent(false)` and `WiFi.setAutoReconnect(true)` to avoid wearing flash with redundant Wi-Fi SDK writes.

---

## 8. Setup, Calibration & Verification Checklist

1. **Broker & mTLS PKI Setup:**
   ```bash
   cd mosquitto
   ./generate_certs.sh <BROKER_LAN_IP>
   mosquitto -c mosquitto.conf -v
   ```
   *(In MQTTX, import `mosquitto/certs/ca.crt`, `mosquitto/certs/mqttx.crt`, and `mosquitto/certs/mqttx.key`, leaving Username/Password empty.)*
2. **Wire the Sensing Circuit (power disconnected):**
   - `GPIO 2` → `R1 (330 Ω)` → Red LED Anode → LED Cathode (`Node S`).
   - `Node S` → `R2 (220 Ω)` → `GPIO 18` (do **not** connect to physical `GND`).
   - `Node S` → sensing jumper → `GPIO 35`, with `R3 (10 kΩ)` from `GPIO 35` to physical `GND` on the ESP32 side.
3. **Calibrate in Development Mode (`#define PRODUCTION_MODE 0`):**
   - Upload `MQTT/MQTT.ino`, provision the 3 network settings via Serial Monitor (`115200` baud, `Newline`), and subscribe to `led/status` & `led/integrity` in MQTTX or `mosquitto_sub` (using `mqttx.crt`/`mqttx.key`).
   - Verify `HW probe (mV)` prints healthy values (`offSink < 220`, `onSink ~480–680`, `onFloat ~1450–1750`, `offFloat < 220`) and `led/integrity` receives retained `OK: GPIO connections healthy`.
4. **Verify mTLS, ACLs, LED Control & Reversible Fault Injection (~15 s per transition):**
   - Confirm uncertified `mosquitto_pub` is rejected at TLS handshake (`peer did not return a certificate`) and unauthorized topic publishes return `Not authorized`.
   - Send `ON` / `OFF` to `led/control` → verify LED state holds steady across periodic 5 s probes.
   - Unplug LED or `GPIO 2` or `GPIO 35` jumper → verify `FAULT: open circuit or LED removed (...)` → reconnect → `OK: GPIO connections healthy`.
   - Unplug `GPIO 18` or `R2` → verify `FAULT: virtual GND open (...)` → reconnect → `OK`.
   - Briefly jumper across LED anode-cathode (`~6 mA` safe) → verify `FAULT: suspected short circuit (...)` → remove jumper → `OK`.
5. **Deploy in Production Mode (`#define PRODUCTION_MODE 1`):**
   - Set `#define PRODUCTION_MODE 1`, re-upload, reset ESP32, and confirm Serial Monitor prints **only** `Online.` while `led/control`, `led/status`, and `led/integrity` continue operating over Mutual TLS.
