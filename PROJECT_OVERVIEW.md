# ESP32 MQTT LED Control (`v1` → `v4`)

![Platform](https://img.shields.io/badge/Platform-ESP32-blue)
![Protocol](https://img.shields.io/badge/Protocol-MQTT%20%2F%20mTLS%20(TLS%201.2%2B)-green)
![Broker](https://img.shields.io/badge/Broker-EMQX%20%E2%86%92%20Mosquitto-orange)
![Bootloader](https://img.shields.io/badge/Bootloader-Custom%20UART%20Packet%20Bootloader-purple)

An incremental, production-oriented **ESP32 MQTT LED Control** project demonstrating the progression from a basic public-cloud MQTT subscriber (`v1`) to a locally hosted, **Mutual TLS (mTLS)** authenticated, ACL-authorized, NVS-secured, hardware-fault-detecting IoT node (`v3`) with a **custom minimal UART packet-based bootloader and separate flash memory regions (`v4`)**.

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

    V1 --> V11 --> V2 --> V21 --> V3 --> V4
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
| **`v4`** | `main` *(current)* | **Custom Minimal UART Bootloader & Python Packet Flasher**: Custom 4 MB partition table separating `uart_boot` (`factory @ 0x10000`, 512 KB), `app` (`ota_0 @ 0x90000`, 2048 KB), and `boot_meta` (`0x290000`, 64 KB); framed CRC-32 stop-and-wait ARQ UART packet protocol; Python CLI flasher (`tools/uart_flasher.py`); flash read-back CRC-32 + SHA-256 + ESP32 image validation before application execution; seamless `BOOTLOAD` / `GPIO 0` re-entry without JTAG. |

---

## Feature Comparison Matrix

| Feature | `v1` | `v1.1` | `v2` | `v2.1` | `v3` | `v4` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **MQTT Broker** | Public EMQX | Public EMQX | Local Mosquitto | Local Mosquitto | Local Mosquitto | Local Mosquitto |
| **Transport** | Plain TCP (`1883`) | Plain TCP (`1883`) | TLS 1.2+ (`8883`) | TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) |
| **Broker Verification** | None | None | Pinned Root CA | Pinned Root CA | Pinned Root CA (`ca_cert.h`) | Pinned Root CA (`ca_cert.h`) |
| **Client Authentication** | Anonymous | Anonymous | Username / Password | Username / Password | X.509 Client Cert (`mTLS`) | X.509 Client Cert (`mTLS`) |
| **Topic Authorization (ACL)** | None | None | None | None | Per-CN ACL (`mosquitto/aclfile`) | Per-CN ACL (`mosquitto/aclfile`) |
| **ESP32 Publishes Status** | No | Yes (`esp32/led/status`) | Yes (`led/status`) | Yes (`led/status` + `led/integrity`) | Yes (`led/status` + `led/integrity`) | Yes (`led/status` + `led/integrity`) |
| **Encrypted NVS Creds** | No | No | Yes (5 fields) | Yes (5 fields + ASCII check) | Yes (3 network fields + legacy scrub) | Yes (preserved across UART flashes) |
| **Serial Provisioning / `RESET`** | No | No | Yes | Yes (Hardened + `RESTART`) | Yes (3-step + `RESTART`) | Yes (3-step + `RESTART` + `BOOTLOAD`) |
| **GPIO Hardware Health Probe** | No | No | No | Yes (4-step probe, 8 fault states) | Yes (4-step probe, 8 fault states) | Yes (4-step probe, 8 fault states) |
| **Production / Dev Modes** | No | No | No | Yes (`PRODUCTION_MODE`) | Yes (`PRODUCTION_MODE`) | Yes (`PRODUCTION_MODE`) |
| **Separate Boot/App Regions** | No | No | No | No | No | **Yes (`0x10000` / `0x90000` / `0x290000`)** |
| **Python UART Packet Flasher** | No | No | No | No | No | **Yes (CRC-32 ARQ + SHA-256 read-back verify)** |

---

## Repository Structure (`v4` on `main`)

```text
.
├── README.md                   # Main v4 guide, documentation index & project evolution
├── PROJECT_OVERVIEW.md         # This repository overview & version comparison
├── MASTER_DOCUMENTATION.md     # Master technical documentation & milestone index
├── DOCUMENTATION.md            # Detailed v4 technical specification
├── partitions.csv              # Custom 4 MB partition table (uart_boot, app, boot_meta)
├── bootloader/
│   ├── bootloader.ino          # Minimal custom UART bootloader (factory @ 0x10000)
│   ├── protocol.h              # Binary packet protocol, CRC-32 & BootMetadata definitions
│   └── partitions.csv          # Partition table copy for Arduino builds
├── MQTT/
│   ├── MQTT.ino                # Main v4 app (mTLS LED controller + BOOTLOAD/GPIO0 entry)
│   ├── nvs_creds.h             # Hardened AES-128-CTR encrypted NVS helper
│   ├── ca_cert.h               # Root CA certificate header (auto-updated by generate_certs.sh)
│   ├── client_cert.h.example   # Safe template for gitignored MQTT/client_cert.h
│   ├── diagram.json            # Wokwi breadboard wiring diagram
│   └── partitions.csv          # Partition table copy for Arduino builds
├── test_app/
│   ├── test_app.ino            # Minimal sample app for testing UART flashing & app switching
│   └── partitions.csv          # Partition table copy for Arduino builds
├── tools/
│   ├── uart_flasher.py         # Python packet-based UART firmware flasher & verifier
│   ├── build_and_install.sh    # Build helper & one-time USB-UART bootloader installer
│   └── requirements.txt        # Python dependencies (pyserial)
└── mosquitto/
    ├── mosquitto.conf          # Mosquitto mTLS broker config (port 8883 + CN identity + ACL)
    ├── aclfile                 # Per-certificate-CN least-privilege topic ACLs
    ├── generate_certs.sh       # Generates Root CA + Server + ESP32 + MQTTX mTLS certs
    └── start_broker.sh         # Starts Mosquitto from the mosquitto/ directory
```

---

## Security Reminder Before Pushing to GitHub

- **`v1` & `v1.1`:** Always keep placeholder `WIFI_SSID` / `WIFI_PASSWORD` strings in `MQTT/MQTT.ino`.
- **`v2`–`v4`:** Never commit private keys, leaf certs, password files, or compiled build outputs (`mosquitto/certs/*.key`, `mosquitto/certs/server.crt`, `mosquitto/certs/esp32.crt`, `mosquitto/certs/mqttx.crt`, `mosquitto/passwd`, `MQTT/client_cert.h`, and `build/`). They are excluded via `.gitignore` and regenerated per host.
