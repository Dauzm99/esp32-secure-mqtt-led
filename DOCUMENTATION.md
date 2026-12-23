# ESP32 Secure MQTT LED Controller — Version 4.1 (`v4.1` Native ESP-IDF) Technical Documentation

## 1. Overview

**Version 4.1 (`v4.1` — Native ESP-IDF `v6.1.1`)** upgrades the firmware architecture with **two symmetric application partitions (`app_0` and `app_1`)** in a **RAID-1 / backup-style round-robin** configuration, **probation self-test confirmation**, **automatic crash rollback**, and **instant manual rollback**:

1. **Minimal Custom A/B UART Bootloader (`firmware/bootloader/main/bootloader_main.c`):** Self-contained, zero-Wi-Fi/zero-TLS bootloader (`~186 KB`, `v4.1-ab-1.0`) installed once via USB-UART (no JTAG) into `uart_boot` (`factory @ 0x010000`, `384 KB`).
2. **Dual-Slot A/B Round-Robin Partition Table (`partitions.csv`):** Isolates `nvs` (`0x009000`, `20 KB`), `otadata` (`0x00E000`, `8 KB`), `uart_boot` (`0x010000`, `384 KB`), **`app_0` (`ota_0 @ 0x070000`, `1728 KB`)**, **`app_1` (`ota_1 @ 0x220000`, `1728 KB`)**, and `boot_meta` (`0x3D0000`, `64 KB`). Every firmware update writes exclusively to the **inactive** slot (`last_good_slot ^ 1`), leaving the confirmed working firmware untouched as a hot backup.
3. **Packet-Based UART Protocol `v2` (`components/boot_protocol/` + `tools/uart_flasher.py`):** Transfers compiled `.bin` firmwares over `115200` baud UART in CRC-32-protected framed packets (`≤1024 B` payload) with stop-and-wait ARQ retries (`ACK`/`NAK`), idempotent duplicate packet handling, lazy sector erase (`OTA_WITH_SEQUENTIAL_WRITES`), dual-slot inspection (`CMD_GET_INFO`), and host-triggered rollback (`CMD_ROLLBACK = 0x08`).
4. **6-Layer Validation + Probation & Automatic Crash Rollback:** On `CMD_END`, the bootloader verifies exact byte length, ESP32 image integrity (`esp_ota_end`), **full flash read-back IEEE CRC-32 and TF-PSA-Crypto SHA-256**, persists CRC-32-protected `boot_ab_metadata_t` in `boot_meta`, and sets `otadata` to the new slot in `ESP_OTA_IMG_NEW` → `ESP_OTA_IMG_PENDING_VERIFY` state (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`). Newly booted apps must pass their self-test and call `boot_meta_confirm_running_app()` (main app: upon `MQTT_EVENT_CONNECTED`; `test_app`: after 2 s alive). If an unconfirmed firmware crashes or resets before confirming, Stage-2 marks it `ESP_OTA_IMG_ABORTED` and returns to `uart_boot`, which invalidates the failed slot, increments `rollback_count`, verifies the backup slot, and boots the backup automatically.
5. **JTAG-Free Re-Entry, Manual Rollback & Full `v3` Features Preserved:** Running applications (`main/app_main.c`, `main/serial_console.c`, and `firmware/test_app/main/test_app_main.c`) accept `BOOTLOAD` / `UPDATE` (or 2 s `GPIO 0` hold) to enter `uart_boot`, and `ROLLBACK` to switch immediately to the backup A/B slot, while retaining all `v3` mTLS, per-CN ACL, TF-PSA-Crypto AES-128-CTR encrypted NVS, 3-pin GPIO integrity, and Production/Development mode features.

---

## 2. Boot Chain, Flash Layout & Dual-Slot A/B Architecture

### 2.1 Flash Partition Layout (`partitions.csv`, 4 MB Flash)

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

### 2.2 Three-Stage Boot Chain & Partition Ownership

```mermaid
flowchart TD
    RST(["Power-On / Reset"]) --> ROM["Stage 1: ESP32 Mask ROM Bootloader"]
    ROM --> STG2["Stage 2: ESP-IDF Bootstrap (0x001000)\nReads partition table & otadata (0x00E000)"]
    STG2 --> PICK{"Selected otadata target?"}
    PICK -->|"ota_0 / ota_1\n(NEW -> PENDING_VERIFY or VALID)"| APP["Execute Active Application\n(app_0 @ 0x070000 or app_1 @ 0x220000)"]
    PICK -->|"Blank (0xFF), factory,\nor PENDING_VERIFY aborted"| UBOOT["Stage 3: uart_boot (factory @ 0x010000)\nA/B Round-Robin UART Updater"]

    UBOOT -->|"Verifies backup CRC-32 & SHA-256"| SLOT_A["app_0 (0x070000)\nConfirmed Backup"]
    UBOOT -->|"Erases & flashes inactive slot"| SLOT_B["app_1 (0x220000)\nInactive Update Target"]
    UBOOT -->|"Reads/writes slot records"| META[("boot_meta (0x3D0000)")]
    UBOOT -->|"Sets next boot partition"| OTA[("otadata (0x00E000)")]

    style UBOOT fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style APP fill:#dcfce7,stroke:#15803d,color:#14532d
    style SLOT_A fill:#dcfce7,stroke:#15803d,color:#14532d
    style SLOT_B fill:#fef3c7,stroke:#b45309,color:#78350f
```

### 2.3 One-Time Provisioning (`esptool`) vs. Ongoing Updates (`uart_flasher.py`)

Both initial installation and ongoing A/B updates use the same USB-UART cable without JTAG, but target different layers:

```mermaid
flowchart TD
    HOST["Host Workstation + USB-UART (/dev/ttyUSB0)"] --> INIT["One-Time Initial Install\n(./tools/idf_build_and_install.sh install-bootloader)"]
    HOST --> UPD["Ongoing Firmware Updates\n(python3 tools/uart_flasher.py)"]

    INIT --> ESPTOOL["esptool (ROM Download Mode)"]
    ESPTOOL --> BASE["Writes Stage-2 (0x1000), Partition Table (0x8000),\nBlank otadata (0xE000), uart_boot (0x10000),\nBlank boot_meta (0x3D0000)"]

    UPD --> PY["tools/uart_flasher.py (Protocol v2)"]
    PY --> BL["Custom uart_boot (factory @ 0x010000)"]
    BL --> INACT["Erases, Writes & Verifies Inactive Slot\n(app_0 or app_1 — Backup Untouched)"]

    style ESPTOOL fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style BL fill:#fef3c7,stroke:#b45309,color:#78350f
    style INACT fill:#dcfce7,stroke:#15803d,color:#14532d
```

---

## 3. UART Packet Protocol `v2`, Frame Parser & Stop-and-Wait ARQ

### 3.1 Binary UART Frame Format (`115200` baud, 8N1)

| Field | Offset | Size | Description |
| :--- | :---: | :---: | :--- |
| `SYNC0`, `SYNC1` | `0` | `2 B` | Fixed frame preamble `0xAA`, `0x55`. |
| `TYPE` | `2` | `1 B` | Command or response code (`CMD_PING`..`CMD_ROLLBACK`, `RESP_ACK`/`PONG`/`INFO`/`NAK`). |
| `SEQ` | `3` | `2 B LE` | Packet sequence number (`0..N-1` for `CMD_DATA`; `0xFFFB..0xFFFF` for control commands). |
| `LEN` | `5` | `2 B LE` | Payload byte length (`0..1024`). |
| `PAYLOAD` | `7` | `LEN B` | Packed little-endian payload struct (`boot_pong_payload_t`, `boot_info_payload_t`, etc.) or raw firmware chunk. |
| `CRC32` | `7 + LEN` | `4 B LE` | Standard IEEE 802.3 CRC-32 (`0xEDB88320`) over `[TYPE | SEQ | LEN | PAYLOAD]`. |

### 3.2 Bootloader Frame Receiver State Machine (`process_rx_bytes`)

```mermaid
stateDiagram-v2
    [*] --> RX_WAIT_SYNC0
    RX_WAIT_SYNC0 --> RX_WAIT_SYNC1 : byte == 0xAA
    RX_WAIT_SYNC1 --> RX_READ_HEADER : byte == 0x55
    RX_WAIT_SYNC1 --> RX_WAIT_SYNC0 : other byte
    RX_READ_HEADER --> RX_READ_PAYLOAD : 5 B header, payload 1..1024 B
    RX_READ_HEADER --> RX_READ_CRC : 5 B header, payload 0 B
    RX_READ_HEADER --> RX_WAIT_SYNC0 : payload exceeds 1024 B (RESP_NAK TOO_LARGE)
    RX_READ_PAYLOAD --> RX_READ_CRC : len bytes collected
    RX_READ_CRC --> Dispatch : 4 B CRC32 matches
    RX_READ_CRC --> Reject : 4 B CRC32 mismatch (RESP_NAK BAD_CRC)
    Dispatch --> RX_WAIT_SYNC0
    Reject --> RX_WAIT_SYNC0
```

*Note: Any partial frame stalled for `>= 1500 ms` (`FRAME_TIMEOUT_MS`) automatically resets the parser to `RX_WAIT_SYNC0`.*

### 3.3 Stop-and-Wait ARQ Recovery (CRC Corruption & Lost-ACK Duplicate Suppression)

Two independent wire faults are handled safely without duplicating bytes in flash:

```mermaid
sequenceDiagram
    participant PY as Python Flasher (uart_flasher.py)
    participant BL as uart_boot (bootloader_main.c)

    Note over PY,BL: Case A — Corrupted payload or CRC on the wire (verified via --inject-crc-fault 5)
    PY->>BL: CMD_DATA (seq=5, corrupted CRC-32)
    BL-->>PY: RESP_NAK (ERR_BAD_CRC, expected_seq=5)
    PY->>BL: CMD_DATA (seq=5, valid CRC-32)
    BL->>BL: esp_ota_write(1024 B), s_last_written_seq = 5, s_expected_seq = 6
    BL-->>PY: RESP_ACK (seq=5)
    PY->>BL: CMD_DATA (seq=6)

    Note over PY,BL: Case B — Chunk written cleanly, but RESP_ACK is dropped in transit
    PY->>BL: CMD_DATA (seq=6)
    BL->>BL: esp_ota_write(1024 B), s_last_written_seq = 6, s_expected_seq = 7
    BL--xPY: RESP_ACK (seq=6) lost
    PY->>BL: Timeout -> retransmit CMD_DATA (seq=6)
    BL->>BL: Detects seq == s_last_written_seq (idempotent — skips flash write!)
    BL-->>PY: RESP_ACK (seq=6)
    PY->>BL: CMD_DATA (seq=7)
```

---

## 4. Round-Robin Target Selection, Probation & Rollback State Machines

### 4.1 Round-Robin Target Selection (`select_round_robin_target`) & Boot Candidate (`select_boot_candidate`)

```mermaid
flowchart TD
    subgraph WriteTarget["Flash Target Selection (select_round_robin_target)"]
        direction TD
        W1{"last_good_slot valid\n& flash verified?"} -->|Yes| W2["Protect last_good_slot\nTarget = last_good_slot ^ 1"]
        W1 -->|No| W3{"active_slot valid\n& flash verified?"}
        W3 -->|Yes| W4["Protect active_slot\nTarget = active_slot ^ 1"]
        W3 -->|No| W5["Default Target = app_0 (slot 0)"]
        W2 --> W6["Write inactive slot only;\nbackup stays 100% untouched"]
        W4 --> W6
        W5 --> W6
    end

    subgraph BootPick["Auto-Boot Candidate Selection (select_boot_candidate)"]
        direction TD
        B1{"active_slot flash\nCRC-32 & SHA-256 OK?"} -->|Yes| B_ACT["Boot active_slot"]
        B1 -->|No| B2{"last_good_slot\nflash verified?"}
        B2 -->|Yes| B_GOOD["Boot last_good_slot"]
        B2 -->|No| B3{"Either app_0 or app_1\nflash verified?"}
        B3 -->|Yes| B_ANY["Boot app_0, else app_1"]
        B3 -->|No| B_WAIT["Stay in uart_boot\nWait for UART flash"]
    end

    style W6 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style B_ACT fill:#dcfce7,stroke:#15803d,color:#14532d
    style B_GOOD fill:#dcfce7,stroke:#15803d,color:#14532d
    style B_WAIT fill:#fef3c7,stroke:#b45309,color:#78350f
```

### 4.2 ESP-IDF `otadata` Rollback State Machine & Per-Target Self-Test Criteria

With `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`, every newly flashed slot boots under probation until it explicitly confirms itself:

```mermaid
stateDiagram-v2
    [*] --> ESP_OTA_IMG_NEW : CMD_END selects target slot in otadata
    ESP_OTA_IMG_NEW --> ESP_OTA_IMG_PENDING_VERIFY : Stage-2 boots new image (first run)
    ESP_OTA_IMG_PENDING_VERIFY --> ESP_OTA_IMG_VALID : App calls boot_meta_confirm_running_app()
    ESP_OTA_IMG_PENDING_VERIFY --> ESP_OTA_IMG_ABORTED : Crash / Panic / Reset before confirm
    ESP_OTA_IMG_VALID --> ESP_OTA_IMG_VALID : Normal reboots
    ESP_OTA_IMG_ABORTED --> [*] : Stage-2 falls back to uart_boot (factory)
```

```mermaid
flowchart TD
    START["New Firmware Boots in Probation\n(ESP_OTA_IMG_PENDING_VERIFY)"] --> MAIN["esp32_secure_mqtt_led\n(main/app_main.c)"]
    START --> TEST["esp32_test_app\n(firmware/test_app)"]
    START --> CRASH["build_crash_test\n(CONFIG_TEST_APP_SIMULATE_CRASH=y)"]

    MAIN --> M_PASS["NVS + GPIO + Wi-Fi + Mosquitto mTLS\n(MQTT_EVENT_CONNECTED)"]
    TEST --> T_PASS["GPIO + UART + 2 s Healthy Uptime"]
    CRASH --> C_FAIL["Waits 2 s then calls abort()\nwithout confirming"]

    M_PASS --> CONFIRM["boot_meta_confirm_running_app()\n1. esp_ota_mark_app_valid_cancel_rollback()\n2. boot_meta: confirmed=1, last_good=slot, pending=NONE"]
    T_PASS --> CONFIRM
    C_FAIL --> REBOOT["HW Reset -> Stage-2 marks ABORTED\n-> uart_boot Auto-Rollback!"]

    style CONFIRM fill:#dcfce7,stroke:#15803d,color:#14532d
    style REBOOT fill:#fee2e2,stroke:#b91c1c,color:#7f1d1d
```

### 4.3 End-to-End A/B Update & Automatic Crash Rollback Sequence

```mermaid
sequenceDiagram
    participant PY as Python Flasher (tools/uart_flasher.py)
    participant A0 as Slot app_0 (Confirmed Backup)
    participant BL as uart_boot (0x010000)
    participant S2 as ESP-IDF Stage-2 (0x001000)
    participant A1 as Slot app_1 (Inactive Target)

    Note over PY,A0: Step 1 — Enter bootloader from confirmed app_0
    PY->>A0: "BOOTLOAD\r\n" (115200 baud)
    A0->>S2: Set otadata -> factory, esp_restart()
    S2->>BL: Boot uart_boot

    Note over PY,BL: Step 2 — Handshake & round-robin target selection
    PY->>BL: CMD_PING (seq=0)
    BL-->>PY: RESP_PONG (v4.1-ab-1.0, active=app_0, last_good=app_0, target=app_1)

    Note over PY,A1: Step 3 — Flash ONLY inactive slot app_1 (app_0 stays 100% untouched)
    PY->>BL: CMD_BEGIN (size, CRC32, SHA-256, version)
    BL->>A1: Invalidate app_1 metadata only + esp_ota_begin(app_1)
    BL-->>PY: RESP_ACK (seq=0xFFFE)
    loop 1024 B CRC-32 ARQ packets
        PY->>BL: CMD_DATA (seq=0..N-1)
        BL->>A1: esp_ota_write(1024 B)
        BL-->>PY: RESP_ACK / RESP_NAK
    end

    Note over PY,A1: Step 4 — 6-Layer Validation & Probation Boot
    PY->>BL: CMD_END (seq=0xFFFF)
    BL->>A1: Size + esp_ota_end + Read-back CRC32 & SHA-256 + boot_meta (pending=app_1)
    BL-->>PY: RESP_ACK (VerifyResult: target=app_1, backup=app_0)
    PY->>BL: CMD_BOOT (seq=0xFFFD)
    BL->>S2: Reboot -> Stage-2 sets app_1 PENDING_VERIFY
    S2->>A1: Execute app_1 in probation

    alt Healthy Firmware
        A1->>A1: Self-test passes (MQTT connected / 2 s test_app)
        A1->>A1: boot_meta_confirm_running_app() -> VALID, last_good=app_1
    else Faulty / Crashing Firmware (e.g. build_crash_test)
        A1--xS2: abort() / panic before confirming -> reset via ROM
        S2->>S2: Detects unconfirmed PENDING_VERIFY -> marks app_1 ABORTED
        S2->>BL: Falls back to uart_boot (factory)
        BL->>BL: Invalidates app_1, rollback_count++, verifies app_0 CRC-32 & SHA-256
        BL->>S2: Selects app_0 in otadata & restarts
        S2->>A0: Boots untouched backup app_0 -> Online!
    end
```

### 4.4 Bootloader Automatic Rollback Decision Logic (`bootloader_main.c`)

```mermaid
flowchart TD
    DET["uart_boot startup detects unconfirmed pending_slot\nwith ota_state in {ABORTED, INVALID, PENDING_VERIFY}"] --> INV["Invalidate failed_slot (valid=0, confirmed=0)\nClear pending_slot & increment rollback_count"]
    INV --> CHK_BK{"last_good_slot != failed_slot\nAND flash CRC-32 + SHA-256 OK?"}
    CHK_BK -->|Yes| RESTORE["Set active_slot = last_good_slot\nSave boot_meta (CRC-32)"]
    CHK_BK -->|No| NO_BK["Set active_slot = NONE, save boot_meta\nWait in UART update mode"]
    RESTORE --> BTN{"BOOT button (GPIO 0) held?"}
    BTN -->|No| JUMP["ensure_boot_partition(backup)\nesp_restart() -> Backup Online"]
    BTN -->|Yes| STAY["Stay latched in UART update mode"]

    style JUMP fill:#dcfce7,stroke:#15803d,color:#14532d
    style NO_BK fill:#fef3c7,stroke:#b45309,color:#78350f
    style STAY fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

### 4.5 Dual-Path Manual Rollback (`ROLLBACK` Console vs. `uart_flasher.py --rollback`)

```mermaid
flowchart TD
    R1["Route 1: UART Serial Console\nSend 'ROLLBACK' to running app"] --> APP_CHK["boot_meta_request_manual_rollback()\nChecks boot_meta: backup valid == 1 AND confirmed == 1"]
    R2["Route 2: Host Python CLI\npython3 tools/uart_flasher.py --rollback"] --> BL_CHK["uart_boot handle_rollback() (CMD_ROLLBACK)\nChecks confirmed == 1 AND full flash read-back CRC-32 + SHA-256"]

    APP_CHK --> GUARD{"Verified confirmed backup exists?"}
    BL_CHK --> GUARD
    GUARD -->|Yes| SWITCH["Update otadata -> backup slot\nUpdate boot_meta (active=last_good=backup, pending=NONE)\nesp_restart() -> Backup boots immediately"]
    GUARD -->|No| REJECT["Reject cleanly\n(CLI: ERR_NO_BACKUP_SLOT | Console: warning message)"]

    style SWITCH fill:#dcfce7,stroke:#15803d,color:#14532d
    style REJECT fill:#fee2e2,stroke:#b91c1c,color:#7f1d1d
```

### 4.6 Fault Tolerance Matrix & Single-Sector Metadata Failure-Mode Note

| Scenario | Single-App Layout (`v4`) | Dual-Slot A/B Round-Robin (`v4.1`) |
| :--- | :--- | :--- |
| **USB disconnected / power lost mid-flash** | Active app erased; board stays in `uart_boot` until re-flashed | Only the **inactive** slot is touched; `uart_boot` automatically boots the untouched confirmed backup slot after 5 s |
| **Corrupted `.bin` transmitted** | Rejected on `CMD_END`; previous app already overwritten | Rejected on `CMD_END`; confirmed backup slot remains intact and bootable |
| **Valid `.bin` that crashes or hangs after boot** | Crash-loops until manual intervention | Stage-2 marks slot `ABORTED` → `uart_boot` automatically rolls back to the verified backup slot and increments `rollback_count` |
| **Bad release discovered after deployment** | Must re-flash previous `.bin` over UART | Instant 1-second rollback via `--rollback` or UART `ROLLBACK` |
| **NVS Wi-Fi & broker credentials** | Preserved across updates | Preserved across all A/B updates and rollbacks |

**Known Single-Sector Metadata Window (`boot_meta @ 0x3D0000`):** While `app_0` and `app_1` are fully isolated across separate flash regions, `boot_meta_save()` erases and rewrites sector 0 (`4 KB`) of `boot_meta` in place:

```mermaid
flowchart LR
    ERASE["Erase boot_meta sector 0\n(4 KB @ 0x3D0000)"] --> PWR{"Power remains stable\nduring ~30 ms write?"}
    PWR -->|Yes| SAVED["Write boot_ab_metadata_t + CRC-32\nBoth slot records intact"]
    PWR -->|No| LOST["Metadata CRC invalid on next boot\nuart_boot initializes empty record & waits in UART mode"]

    style SAVED fill:#dcfce7,stroke:#15803d,color:#14532d
    style LOST fill:#fee2e2,stroke:#b91c1c,color:#7f1d1d
```

*(Future hardening path: ping-pong two 4 KB metadata sectors with a monotonic sequence counter for power-fail-atomic metadata updates.)*

---

## 5. System Architecture & Component Topology

### 5.1 Shared Component & Runtime Dependency Map

```mermaid
flowchart TD
    FLASHER["tools/uart_flasher.py\n(Host Protocol v2 CLI)"] <-->|"USB-UART Framed Packets\n(115200 baud)"| BL["firmware/bootloader/\n(uart_boot @ 0x010000)"]
    BL --> PROTO["components/boot_protocol/\n(boot_protocol.h + boot_meta.c/.h)"]
    TEST["firmware/test_app/\n(Blink / Crash-Test App)"] --> PROTO
    MAIN["main/\n(esp32_secure_mqtt_led)"] --> PROTO
    MAIN <-->|"Wi-Fi + mTLS 1.2+ (:8883)"| MOSQ["mosquitto/\n(Broker + PKI + Per-CN ACL)"]
    PROTO -->|"CRC-32 Read/Write"| META[("boot_meta @ 0x3D0000")]
    MAIN -->|"AES-128-CTR Creds"| NVS[("nvs @ 0x009000")]

    style PROTO fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style MAIN fill:#dcfce7,stroke:#15803d,color:#14532d
    style FLASHER fill:#fef3c7,stroke:#b45309,color:#78350f
```

### 5.2 Directory & File Structure (`v4.1` — Native ESP-IDF)

```text
.
├── CMakeLists.txt                   # Root ESP-IDF project (Main mTLS MQTT LED App)
├── sdkconfig.defaults               # 4 MB flash, custom partitions.csv, rollback enabled, mTLS defaults
├── partitions.csv                   # Custom 4 MB A/B partition table (uart_boot @ 0x10000, app_0 @ 0x70000, app_1 @ 0x220000, boot_meta @ 0x3D0000)
├── components/
│   └── boot_protocol/               # Shared ESP-IDF component (boot_protocol.h v2, boot_meta.h / boot_meta.c)
├── main/
│   ├── CMakeLists.txt               # Embeds mTLS PEM certs via EMBED_TXTFILES
│   ├── idf_component.yml            # Managed dependency: espressif/mqtt
│   ├── Kconfig.projbuild            # Menuconfig options (Prod/Dev mode, MQTT, GPIO, thresholds)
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

## 6. Mutual TLS (mTLS) PKI, ACLs & Encrypted NVS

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

### 6.1 Encrypted NVS Credential Flow (`main/nvs_creds.c`)

```mermaid
flowchart LR
    USER["3 Serial Monitor Prompts\n[1/3] WiFi SSID\n[2/3] WiFi Password\n[3/3] Mosquitto Broker IP"]
    MAC["ESP32 Hardware eFuse MAC\n(64-bit unique chip ID)\nXORed with salt"]
    TRNG["ESP32 Hardware TRNG\nesp_fill_random()\nFresh 16-byte IV per write"]
    AES["TF-PSA-Crypto AES-128-CTR\nEncrypts each field"]
    NVS[("nvs Partition (0x009000)\n[16 B IV | Ciphertext]\nnamespace 'creds'")]

    USER --> AES
    MAC -- "16-byte Device Key" --> AES
    TRNG -- "Unique Random IV" --> AES
    AES --> NVS

    style AES fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style NVS fill:#dcfce7,stroke:#15803d,color:#14532d
```

### 6.2 Mutual TLS (`mTLS`) Handshake, Probation Confirmation & ACL Enforcement

```mermaid
sequenceDiagram
    participant ESP as ESP32 (main/app_main.c)
    participant MOS as Mosquitto Broker (:8883)
    participant MX as MQTTX / CLI Controller

    Note over ESP: Decrypt Wi-Fi & Broker IP from NVS, join Wi-Fi, sync UTC via NTP

    ESP->>MOS: TCP connect to BROKER_LAN_IP:8883
    MOS-->>ESP: Present server.crt (signed by Root CA)
    ESP->>ESP: Verify server.crt against embedded ca_cert.pem
    ESP->>MOS: Present client_cert.pem (esp32.crt) + prove client_key.pem
    MOS->>MOS: Verify esp32.crt against ca.crt -> Identity = esp32-led-subscriber

    Note over ESP,MOS: Encrypted mTLS 1.2+ session established (passwordless)
    ESP->>ESP: MQTT_EVENT_CONNECTED -> boot_meta_confirm_running_app() (VALID)

    ESP->>MOS: SUBSCRIBE led/control
    Note over MOS: ACL: esp32-led-subscriber read led/control (ALLOWED)

    ESP->>MOS: PUBLISH led/integrity (retained): OK: GPIO connections healthy
    Note over MOS: ACL: esp32-led-subscriber write led/integrity (ALLOWED)

    MX->>MOS: Connect with mqttx.crt + mqttx.key (CN = mqttx-controller)
    MX->>MOS: PUBLISH led/control: ON
    Note over MOS: ACL: mqttx-controller write led/control (ALLOWED)
    MOS->>ESP: Forward ON on led/control
    ESP->>ESP: Drive GPIO 2 HIGH
    ESP->>MOS: PUBLISH led/status: LED turned ON
    MOS->>MX: Forward LED turned ON
```

---

## 7. Circuit Design & GPIO Hardware Integrity Engine

### 7.1 3-Pin Sensing Circuit Topology (`Node S`)

To detect open circuits, disconnected pins, virtual-ground disconnects, short circuits, and pull-down faults without an external current-sense IC, the circuit uses a **controllable open-drain virtual ground (`GPIO 18`)** and an **ADC1 voltage sense node (`GPIO 35`)** at the LED cathode (`Node S`):

```mermaid
flowchart LR
    G2["GPIO 2\n(LED Drive)"] --- R1["R1 (330 Ω)"]
    R1 --- LED["Red LED\n(Vf ≈ 1.9 V)"]
    LED --- NS(("Node S\n(Cathode)"))
    NS --- R2["R2 (220 Ω)"]
    R2 --- G18["GPIO 18\n(Open-Drain VGND)"]
    NS -.- G35["GPIO 35\n(ADC1_CH7 Sense)"]
    NS --- R3["R3 (10 kΩ)\n(ESP32 side of jumper)"]
    R3 --- GND["Physical GND"]

    style NS fill:#fef3c7,stroke:#b45309,color:#78350f
    style G35 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

### 7.2 Critical Wiring Rules & Electrical Budget (Standard Red LED, 3.3 V Logic)

- **Isolate `GPIO 18` from Physical `GND`:** `GPIO 18` acts as a switchable low-side sink (`GPIO_MODE_OUTPUT_OD`). Connecting it directly to physical `GND` disables the `onFloat` test and triggers `HW_VGND_STUCK_LOW`.
- **Place `R3 (10 kΩ)` on the ESP32 Side of the Sensing Jumper:** Tying `R3` directly between `GPIO 35` and physical `GND` guarantees that unplugging the jumper wire pulls `GPIO 35` cleanly to `0 V`.
- **Use `ADC1` (`GPIO 35`), Never `ADC2`:** `ADC2` shares silicon with Wi-Fi and cannot be sampled reliably while Wi-Fi is active. [`main/gpio_integrity.c`](main/gpio_integrity.c) configures `ADC_UNIT_1` / `ADC_CHANNEL_7` (`12-bit`, `ADC_ATTEN_DB_12`) with `adc_cali_create_scheme_line_fitting()`.

| Component / Pin | Value / Configuration | Role & Electrical Behavior |
| :--- | :--- | :--- |
| **`GPIO 2` (`CONFIG_APP_LED_GPIO`)** | `GPIO_MODE_OUTPUT` | Active-`HIGH` drive (`3.3 V` ON, `0 V` OFF). |
| **`GPIO 18` (`CONFIG_APP_VGND_GPIO`)** | `GPIO_MODE_OUTPUT_OD` | `LOW` = sinks current through `R2`; `HIGH` = Hi-Z (releases `R2`). |
| **`GPIO 35` (`CONFIG_APP_SENSE_GPIO`)** | `ADC1_CH7`, 12-bit, `ADC_ATTEN_DB_12` | Reads calibrated millivolts at `Node S` via `adc_oneshot_read()` + line-fitting calibration. |
| **`R1` / `R2` / `R3`** | `330 Ω` / `220 Ω` / `10 kΩ` | Current limit (`R1`), low-side sense (`R2`, `I_LED ≈ V_onSink / 220 Ω`), ESP32-side pull-down (`R3`). |
| **LED** | Standard Red (`Vf ≈ 1.8–2.1 V`) | Anode to `R1`, cathode to `Node S`. |

**Expected Operating Points:** Normal LED current `~2.5 mA` (`vOnSink ~480–680 mV`, `vOnFloat ~1450–1750 mV`); worst-case dead-shorted LED current `3.3 V / 550 Ω = 6.0 mA` (safe for ESP32 GPIOs).

### 7.3 The 4-Step Non-Invasive Probe Sequence (`main/gpio_integrity.c`)

At boot (`3` initial checks) and every **`5000 ms`**, the firmware executes a `~2.5 ms` 4-state measurement (`300 µs` settle + `4` samples `50 µs` apart) and immediately restores the commanded LED state:

```mermaid
flowchart LR
    S1["1. offSink\nGPIO2=0, GPIO18=0\nHealthy: ~142 mV"] --> S2["2. onSink\nGPIO2=1, GPIO18=0\nHealthy: 480–680 mV"]
    S2 --> S3["3. onFloat\nGPIO2=1, GPIO18=Hi-Z\nHealthy: 1450–1750 mV"]
    S3 --> S4["4. offFloat\nGPIO2=0, GPIO18=Hi-Z\nHealthy: ~145 mV"]
    S4 --> RESTORE["Restore commanded\nLED state"]

    style S2 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style S3 fill:#dcfce7,stroke:#15803d,color:#14532d
```

| Step | `GPIO 2` (`LED`) | `GPIO 18` (`VGND`) | Variable | What It Tests |
| :---: | :---: | :---: | :--- | :--- |
| **1** | `LOW` | `LOW` (sink) | `vOffSink` | Verifies `Node S` is near `0 V` when LED is OFF (detects shorts to `3.3 V` or wrong pin mapping). |
| **2** | `HIGH` | `LOW` (sink) | `vOnSink` | Drives normal LED current through `R1 → LED → R2`; measures `I_LED × R2`. |
| **3** | `HIGH` | `HIGH` (Hi-Z) | `vOnFloat` | Releases `R2` so current diverts through `R3 (10 kΩ)`; verifies `deltaMv = vOnFloat - vOnSink` while preserving LED forward drop (`< 2500 mV`). |
| **4** | `LOW` | `HIGH` (Hi-Z) | `vOffFloat` | Verifies `R3` discharges `Node S` cleanly back to `0 V` when `GPIO 18` is Hi-Z (detects disconnected `R3` / `GND`). |

### 7.4 Calibration Thresholds (`main/Kconfig.projbuild`) & Decision Priority Table

| Kconfig Symbol | Default Value | Purpose |
| :--- | :--- | :--- |
| `CONFIG_APP_THRESH_OFF_MAX_MV` | `220 mV` | Max allowed voltage when `GPIO 2 = LOW` (clears ESP32 `ADC1` `~142 mV` 0 V floor) |
| `CONFIG_APP_THRESH_SINK_MIN_MV` / `MAX_MV` | `250 mV` / `950 mV` | Healthy `vOnSink` operating window |
| `CONFIG_APP_THRESH_FLOAT_MIN_MV` | `1000 mV` | Minimum healthy `vOnFloat` |
| `CONFIG_APP_THRESH_DELTA_MIN_MV` | `250 mV` | Minimum voltage rise (`vOnFloat - vOnSink`) when `GPIO 18` releases |
| `CONFIG_APP_THRESH_SHORT_FLOAT_MV` | `2500 mV` | `vOnFloat` above this indicates missing LED forward drop (suspected short) |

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

### 7.5 3-Sample Debouncing & Retained Publishing

```mermaid
stateDiagram-v2
    [*] --> HW_UNKNOWN
    HW_UNKNOWN --> HW_OK : 3 matching healthy probes
    HW_OK --> PendingFault : Fault detected (count = 1)
    PendingFault --> PendingFault : Same fault (count = 2)
    PendingFault --> HW_OK : Healthy probe resets streak (transient ignored)
    PendingFault --> ConfirmedFault : 3 consecutive matches (~15 s) — Publish RETAINED FAULT
    ConfirmedFault --> HW_OK : 3 consecutive healthy probes (~15 s) — Publish RETAINED OK
```

- **Known Physical Limitations:** Unplugging `GPIO 2`, unplugging `GPIO 35`, opening `R1`, removing/reversing the LED, or shorting `Node S` to `GND` all yield `~0 V` (`HW_OPEN_CIRCUIT`); simultaneous multi-pin faults report the electrically dominant fault; non-red LEDs (`Vf ≈ 2.8–3.2 V`) or different resistors require recalibrating `CONFIG_APP_THRESH_*_MV` in Development Mode (`CONFIG_APP_PRODUCTION_MODE=n`).

---

## 8. Development vs. Production Mode & Application Lifecycle

Controlled via `idf.py menuconfig` (`ESP32 Secure MQTT LED (v4 ESP-IDF)` → `Enable Production Mode`, defined in [`main/Kconfig.projbuild`](main/Kconfig.projbuild)):

| Aspect | Development Mode (`CONFIG_APP_PRODUCTION_MODE=n`) | Production Mode (`CONFIG_APP_PRODUCTION_MODE=y`, default) |
| :--- | :--- | :--- |
| **ESP-IDF Internal Logs** | Default verbosity | Suppressed via `esp_log_level_set("*", ESP_LOG_NONE)` |
| **`DEV_PRINTF` Macro** | Expands to `printf(...) + fflush(stdout)` | Compiled out to a no-op (`do {} while (0)`) |
| **Serial Startup & Network Logs** | Running A/B slot (`app_0` / `app_1`), Wi-Fi IP, NTP status, Mosquitto URI, A/B confirmation, mbedTLS errors | Suppressed; prints only `Online.` on connect (or `Offline. Type RESET to reconfigure.` after 60 Wi-Fi ticks) |
| **MQTT Payload & ADC Telemetry** | Prints every incoming command and every `HW probe (mV)` reading | Suppressed from Serial Monitor |
| **Credential Exposure** | **Never** prints Wi-Fi SSID/password or client private keys | **Never** prints Wi-Fi SSID/password or client private keys |
| **First-Boot Provisioning, `RESET`, `BOOTLOAD`, `ROLLBACK`** | Fully active | Fully active |

### Application Runtime Lifecycle (`main/app_main.c`)

```mermaid
flowchart TD
    S0["app_main() starts"] --> S1{"CONFIG_APP_PRODUCTION_MODE?"}
    S1 -- "y (Prod)" --> S1A["Silence ESP-IDF logs\nCompile out DEV_PRINTF"]
    S1 -- "n (Dev)" --> S1B["Enable Serial debug logs\nPrint running A/B slot (app_0 / app_1)"]
    S1A --> S2
    S1B --> S2
    S2["psa_crypto_init() + nvs_flash_init()\nserial_console_init() (GPIO 0 LOW? -> uart_boot)"] --> S3["gpio_integrity_init()\nIf slot already confirmed in boot_meta:\ncancel Stage-2 probation immediately"]
    S3 --> S4{"nvs_creds_load() succeeds?"}
    S4 -- "No (Empty/Corrupt)" --> S4A["serial_console_provision_nvs()\n3 prompts (also listens for BOOTLOAD)"]
    S4 -- "Yes" --> S5["Run 3 initial GPIO health probes"]
    S4A --> S5
    S5 --> S6["wifi_init_and_connect() + sync_time_ntp()\n(polls serial_console_poll() for RESET/BOOTLOAD/ROLLBACK)"]
    S6 --> S7["mqtt_start_mtls() on port 8883\n(embedded ca_cert.pem + client_cert.pem + client_key.pem)"]
    S7 --> S8["MQTT_EVENT_CONNECTED:\n1. boot_meta_confirm_running_app() (cancel rollback)\n2. Subscribe led/control\n3. Publish 'ESP32 connected' & retained led/integrity\n4. Print 'Online.' in Prod mode"]
    S8 --> L0["Main loop (50 ms tick):\n1. serial_console_poll() -> RESET / BOOTLOAD / ROLLBACK / GPIO 0 hold\n2. Every 5 s -> gpio_integrity_update()\n3. try_publish_integrity() on confirmed transition"]

    style S8 fill:#dcfce7,stroke:#15803d,color:#14532d
    style L0 fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
```

---

## 9. Reliability, Security Hardening & Verification Checklist

1. **Dual-Slot A/B Round-Robin & Automatic Rollback (`v4.1`):**
   - Updates always target the inactive slot (`last_good_slot ^ 1`); manual rollback (`CMD_ROLLBACK` and UART `ROLLBACK`) requires the backup slot to be **both valid and previously confirmed** (`confirmed == 1`).
   - `handle_begin()` clears `otadata` away from `target_slot` before erasing, preventing a mid-flash power cut from ever leaving `otadata` pointing at a partially erased partition.
   - `ensure_boot_partition()` avoids duplicate `otadata` writes between `CMD_END` and `CMD_BOOT` so Stage-2 rollback triggers reliably on the first crash.
2. **Mutual TLS (`mTLS`) & Per-CN ACLs (`v3`):**
   - `mosquitto/mosquitto.conf` enforces `require_certificate true`, `use_identity_as_username true`, `allow_anonymous false`, and `acl_file aclfile`.
   - `main/CMakeLists.txt` embeds `ca_cert.pem`, `client_cert.pem`, and `client_key.pem` via `EMBED_TXTFILES` and fails the build early if gitignored client certs are missing.
3. **Hardened `main/nvs_creds.c` & `main/serial_console.c`:**
   - Encrypts `wifi_ssid`, `wifi_pass`, and `mqtt_host` via TF-PSA-Crypto AES-128-CTR keyed to the ESP32 eFuse MAC with fresh hardware-TRNG IVs (`esp_fill_random()`), validating printable ASCII on decrypt and preserving NVS across all A/B flashes and rollbacks.
   - Non-blocking UART console supports `START`, `RESTART`, `RESET`, `BOOTLOAD` / `UPDATE`, `ROLLBACK`, and 2 s `GPIO 0` button hold.
4. **End-to-End Verification Steps:**
   - Generate mTLS PKI & start broker: `cd mosquitto && ./generate_certs.sh <BROKER_LAN_IP> && ./start_broker.sh`
   - Build & install bootloader once: `./tools/idf_build_and_install.sh build-all && ./tools/idf_build_and_install.sh build-crash-test && ./tools/idf_build_and_install.sh install-bootloader /dev/ttyUSB0`
   - Flash `build/esp32_secure_mqtt_led.bin` into `app_0` → verify `Online.`, `app_0: CONFIRMED`, and retained `led/integrity` = `OK: GPIO connections healthy`.
   - Flash `firmware/test_app/build/esp32_test_app.bin --inject-crc-fault 5` → verify round-robin targeting of `app_1`, CRC NAK retry recovery, `app_1` self-confirmation, and untouched `app_0` backup.
   - Verify manual `--rollback` (`app_1 → app_0`), negative rollback guard (`ERR_NO_BACKUP_SLOT` when backup is empty), and live automatic crash rollback using `firmware/test_app/build_crash_test/esp32_test_app.bin`.
   - Verify uncertified TLS connections are rejected (`peer did not return a certificate`) and unauthorized publishes are denied by `mosquitto/aclfile`.
