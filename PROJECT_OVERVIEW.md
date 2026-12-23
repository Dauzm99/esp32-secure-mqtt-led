# ESP32 MQTT LED Control (`v1` → `v4.1`)

![Platform](https://img.shields.io/badge/Platform-ESP32%20(Native%20ESP--IDF%20v6.1.1)-blue)
![Protocol](https://img.shields.io/badge/Protocol-MQTT%20%2F%20mTLS%20(TLS%201.2%2B)-green)
![Broker](https://img.shields.io/badge/Broker-EMQX%20%E2%86%92%20Mosquitto-orange)
![Bootloader](https://img.shields.io/badge/Bootloader-v4.1%20A%2FB%20Round--Robin%20%2B%20Rollback-purple)

An incremental, production-oriented **ESP32 MQTT LED Control** project demonstrating the progression from a basic public-cloud MQTT subscriber (`v1`) to a locally hosted, **Mutual TLS (mTLS)** authenticated, ACL-authorized, NVS-secured, hardware-fault-detecting IoT node (`v3`), a **custom minimal UART packet-based bootloader (`v4`)**, and now **`v4.1` on Native ESP-IDF `v6.1.1` featuring dual-slot A/B round-robin firmware updates (`app_0` / `app_1`), RAID-1-style backup preservation, automatic crash rollback, and manual rollback**.

---

## Project Evolution

```mermaid
flowchart LR
    V1["v1\nCloud EMQX (1883)\nSubscriber Only\nHardcoded Wi-Fi"]
    V11["v1.1\nCloud EMQX (1883)\nBidirectional Pub/Sub\n(esp32/led/status)"]
    V2["v2\nLocal Mosquitto (8883 TLS)\nServer-Side CA + User/Pass\nAES-128-CTR Encrypted NVS"]
    V21["v2.1\n3-Pin GPIO Health Circuit\nRetained led/integrity\nProd / Dev Build Modes"]
    V3["v3\nFull Mutual TLS (mTLS)\nX.509 Client Certs + CN Identity\nPer-CN Topic ACLs"]
    V4["v4\nCustom UART Bootloader\nSeparate Boot/App Regions\nPython Packet Flasher + Verify"]
    V41["v4.1 (Native ESP-IDF)\nDual A/B Round-Robin Slots\nBackup Preservation\nAuto & Manual Rollback"]

    V1 --> V11 --> V2 --> V21 --> V3 --> V4 --> V41
```

---

## Versions Overview

| Version | Git Tag / Branch | Key Highlights |
| :--- | :--- | :--- |
| **`v1`** | [`v1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1) | Baseline ESP32 LED control over public **EMQX** (`broker.emqx.io:1883`), subscriber-only (`esp32/led`), Serial Monitor logging. |
| **`v1.1`** | [`v1.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1.1) | **Bidirectional MQTT**: ESP32 acts as both Subscriber (`esp32/led`) and Publisher (`esp32/led/status`) with loop-safe topic separation. |
| **`v2`** | [`v2`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2) | **Local Mosquitto Broker**, **Server-Side TLS 1.2+ (`MQTTS:8883`)**, username/password auth (`allow_anonymous false`, `require_certificate false`), OpenSSL PKI script, and **AES-128-CTR encrypted NVS** credential storage (no hardcoded secrets). |
| **`v2.1`** | [`v2.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2.1) | **Active GPIO Connection Health Detection** via redesigned 3-pin sensing circuit (`GPIO 2`, open-drain `GPIO 18`, `ADC1_CH7` `GPIO 35`), retained `led/integrity` telemetry, **Production vs. Development** build modes (`PRODUCTION_MODE`), and hardened NVS/Serial/TLS reliability. |
| **`v3`** | [`v3`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v3) | **Full Mutual TLS (mTLS)**: Mosquitto enforces `require_certificate true`, `use_identity_as_username true`, and per-CN least-privilege topic ACLs (`mosquitto/aclfile`); OpenSSL PKI generates distinct `clientAuth` certs for ESP32 (`CN=esp32-led-subscriber`) and MQTTX (`CN=mqttx-controller`); passwordless MQTT and 3-step encrypted NVS setup. |
| **`v4`** | [`v4`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v4) | **Custom Minimal UART Bootloader & Python Packet Flasher (Arduino-ESP32)**: Custom 4 MB partition table separating `uart_boot` (`factory @ 0x10000`, 512 KB), `app` (`ota_0 @ 0x90000`, 2048 KB), and `boot_meta` (`0x290000`, 64 KB); framed CRC-32 stop-and-wait ARQ UART packet protocol; Python CLI flasher (`tools/uart_flasher.py`); flash read-back CRC-32 + SHA-256 + ESP32 image validation before application execution; JTAG-free `BOOTLOAD` / `GPIO 0` re-entry. |
| **`v4.1`** | `main` *(current)* / [`v4.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v4.1) | **Native ESP-IDF `v6.1.1` + Dual-Slot A/B Round-Robin Firmware Updates & Automatic Rollback**: Zero Arduino dependencies; Antigravity IDE ESP-IDF GUI Menuconfig & Partition Table Editor support; two symmetric `1728 KB` app slots (`app_0 @ 0x070000`, `app_1 @ 0x220000`) with round-robin inactive-slot flashing (`v4.1-ab-1.0`, protocol `v2`); `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` probation self-testing (`boot_meta_confirm_running_app()`); automatic crash rollback with `rollback_count` tracking; instant manual rollback (`uart_flasher.py --rollback` / UART `ROLLBACK`); and `build-crash-test` rollback verification target. |

---

## Feature Comparison Matrix

| Feature | `v1` | `v1.1` | `v2` | `v2.1` | `v3` | `v4` | `v4.1` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **Framework** | Arduino-ESP32 | Arduino-ESP32 | Arduino-ESP32 | Arduino-ESP32 | Arduino-ESP32 | Arduino-ESP32 | **Native ESP-IDF `v6.1.1`** |
| **MQTT Broker** | Public EMQX | Public EMQX | Local Mosquitto | Local Mosquitto | Local Mosquitto | Local Mosquitto | Local Mosquitto |
| **Transport** | Plain TCP (`1883`) | Plain TCP (`1883`) | TLS 1.2+ (`8883`) | TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) |
| **Broker Verification** | None | None | Pinned Root CA | Pinned Root CA | Pinned Root CA | Pinned Root CA | Pinned Root CA (`ca_cert.pem`) |
| **Client Authentication** | Anonymous | Anonymous | Username / Password | Username / Password | X.509 Client Cert (`mTLS`) | X.509 Client Cert (`mTLS`) | X.509 Client Cert (`mTLS`) |
| **Topic Authorization (ACL)** | None | None | None | None | Per-CN ACL | Per-CN ACL | Per-CN ACL (`mosquitto/aclfile`) |
| **ESP32 Publishes Status** | No | Yes (`esp32/led/status`) | Yes (`led/status`) | Yes (`led/status` + `led/integrity`) | Yes (`led/status` + `led/integrity`) | Yes (`led/status` + `led/integrity`) | Yes (`led/status` + `led/integrity`) |
| **Encrypted NVS Creds** | No | No | Yes (5 fields) | Yes (5 fields + ASCII check) | Yes (3 network fields + legacy scrub) | Preserved across UART flashes | Preserved across A/B updates (TF-PSA-Crypto AES-128-CTR) |
| **Serial Provisioning / Control** | No | No | Yes (`RESET`) | Hardened (`START`/`RESTART`/`RESET`) | 3-step + `RESET` | + `BOOTLOAD` | + `BOOTLOAD` + **`ROLLBACK`** |
| **GPIO Hardware Health Probe** | No | No | No | 4-step probe, 8 fault states | 4-step probe, 8 fault states | 4-step probe, 8 fault states | 4-step ADC1 probe, 8 fault states |
| **Production / Dev Modes** | No | No | No | Yes (`PRODUCTION_MODE`) | Yes (`PRODUCTION_MODE`) | Yes (`PRODUCTION_MODE`) | Yes (Menuconfig GUI `CONFIG_APP_PRODUCTION_MODE`) |
| **Custom UART Bootloader** | No | No | No | No | No | Single app (`ota_0 @ 0x90000`) | **Dual A/B (`app_0 @ 0x070000` + `app_1 @ 0x220000`)** |
| **Auto Crash Rollback & Backup** | No | No | No | No | No | No | **Yes (Round-Robin + Stage-2 + `CMD_ROLLBACK`)** |

---

## Repository Structure (`v4.1` on `main`)

```text
.
├── CMakeLists.txt                   # Root ESP-IDF project (Main mTLS MQTT LED App)
├── sdkconfig.defaults               # 4 MB flash, custom partitions.csv, rollback enabled, mTLS defaults
├── partitions.csv                   # Custom 4 MB A/B partition table (uart_boot, app_0, app_1, boot_meta)
├── esp-idf.code-workspace           # Multi-root Antigravity IDE workspace (Main App, Bootloader, Test App)
├── .vscode/
│   ├── settings.json                # ESP-IDF v6.1.1 + esp-clangd configuration
│   ├── extensions.json              # Recommends espressif.esp-idf-extension & vscode-clangd
│   └── tasks.json                   # One-click GUI build/install/UART-flash/rollback/broker tasks
├── components/
│   └── boot_protocol/               # Shared ESP-IDF component (protocol v2, CRC-32, boot_meta A/B helpers)
├── main/
│   ├── CMakeLists.txt               # Embeds mTLS PEM certs via EMBED_TXTFILES
│   ├── idf_component.yml            # Pulls official espressif/mqtt (^1.0.0)
│   ├── Kconfig.projbuild            # Antigravity IDE Menuconfig GUI options
│   ├── app_main.c                   # Wi-Fi, NTP, mTLS MQTT client, A/B slot self-confirm & main loop
│   ├── nvs_creds.c / .h             # TF-PSA-Crypto AES-128-CTR encrypted NVS (eFuse MAC key)
│   ├── gpio_integrity.c / .h        # ADC1 oneshot + line-fitting calibration + 4-step probe
│   ├── serial_console.c / .h        # Non-blocking UART0 console (START/RESTART/RESET/BOOTLOAD/ROLLBACK)
│   └── certs/                       # ca_cert.pem + gitignored client_cert.pem / client_key.pem
├── firmware/
│   ├── bootloader/                  # Native ESP-IDF v4.1 A/B UART bootloader (factory @ 0x010000, 384 KB)
│   └── test_app/                    # Native ESP-IDF sample test app + CONFIG_TEST_APP_SIMULATE_CRASH option
├── tools/
│   ├── idf_build_and_install.sh     # Builds all targets (+ build-crash-test) & installs bootloader (no JTAG)
│   ├── uart_flasher.py              # Python v2 A/B packet flasher, slot inspector & rollback CLI
│   └── requirements.txt             # Python dependencies (pyserial)
├── hardware/
│   └── diagram.json                 # Wokwi 3-pin breadboard wiring diagram
├── mosquitto/
│   ├── mosquitto.conf               # Mosquitto mTLS broker config (port 8883 + CN identity + ACL)
│   ├── aclfile                      # Per-certificate-CN least-privilege topic ACLs
│   ├── generate_certs.sh            # Generates 4-cert mTLS PKI & exports PEMs to main/certs/
│   └── start_broker.sh              # Starts Mosquitto from the mosquitto/ directory
├── wowki_diagram.png                # Wokwi breadboard circuit diagram
├── README.md                        # Main v4.1 guide, Antigravity IDE setup & quick commands
├── PROJECT_OVERVIEW.md              # This repository overview & version comparison
├── MASTER_DOCUMENTATION.md          # Master technical documentation & milestone index
└── DOCUMENTATION.md                 # Detailed v4.1 technical specification
```

---

## Security Reminder Before Pushing to GitHub

- **`v1` & `v1.1`:** Always keep placeholder `WIFI_SSID` / `WIFI_PASSWORD` strings in `MQTT/MQTT.ino`.
- **`v2`–`v4.1`:** Never commit private keys, leaf certs, password files, generated `sdkconfig`, or compiled build outputs (`mosquitto/certs/*.key`, `mosquitto/certs/server.crt`, `mosquitto/certs/esp32.crt`, `mosquitto/certs/mqttx.crt`, `mosquitto/passwd`, `main/certs/client_cert.pem`, `main/certs/client_key.pem`, `sdkconfig`, `build/`, `firmware/*/build/`, and `firmware/*/build_crash_test/`). They are excluded via `.gitignore` and regenerated per host.
