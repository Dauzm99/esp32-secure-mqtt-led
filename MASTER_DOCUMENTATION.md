# ESP32 MQTT LED Control — Complete Project Documentation (`v1` → `v4`)

This master documentation index summarizes the end-to-end engineering evolution of the **ESP32 MQTT LED Control** project across all six releases—from a basic public-cloud MQTT subscriber (`v1`) to a locally hosted, **Mutual TLS (mTLS)** authenticated, ACL-authorized, NVS-secured, hardware-fault-detecting IoT device (`v3`) with a **custom minimal UART packet-based bootloader, separate flash memory regions, Python host flasher, and post-write cryptographic validation (`v4`)**.

---

## Version Documentation Index

| Version | Focus / Milestone | Reference |
| :--- | :--- | :--- |
| **`v1`** | Baseline ESP32 MQTT LED controller using public EMQX cloud broker (subscriber-only) | [`v1` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1) |
| **`v1.1`** | Bidirectional MQTT communication (ESP32 acts as both Subscriber and Publisher) | [`v1.1` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1.1) |
| **`v2`** | Local server-side Mosquitto broker, Server-Side TLS (`MQTTS:8883`), username/password auth, and AES-128-CTR encrypted NVS | [`v2` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2) |
| **`v2.1`** | Active 3-pin GPIO hardware health detection, redesigned sensing circuit, Production vs. Development modes, and hardened provisioning/networking | [`v2.1` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2.1) |
| **`v3`** | Full Mutual TLS (mTLS) with X.509 client certificates (`esp32.crt`, `mqttx.crt`), CN-based broker identity (`use_identity_as_username true`), and least-privilege topic ACLs (`mosquitto/aclfile`) | [`v3` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v3) |
| **`v4`** | **Minimal Custom UART Bootloader & Python Packet Flasher** with separate bootloader (`0x10000`) and application (`0x90000`) memory regions, framed CRC-32 stop-and-wait ARQ over UART, flash read-back CRC-32/SHA-256 validation, and JTAG-free updates | [`DOCUMENTATION.md`](DOCUMENTATION.md) |

---

## Feature Evolution Matrix

| Capability | `v1` | `v1.1` | `v2` | `v2.1` | `v3` | `v4` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **MQTT Broker** | Public EMQX (`broker.emqx.io`) | Public EMQX (`broker.emqx.io`) | Local Mosquitto | Local Mosquitto | Local Mosquitto | Local Mosquitto |
| **Transport & Port** | Plain TCP (`1883`) | Plain TCP (`1883`) | TLS 1.2+ / MQTTS (`8883`) | TLS 1.2+ / MQTTS (`8883`) | Mutual TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) |
| **Server TLS Verification** | None | None | Pinned Root CA (`ca_cert.h`) | Pinned Root CA (`ca_cert.h`) | Pinned Root CA (`ca_cert.h`) | Pinned Root CA (`ca_cert.h`) |
| **Client Cert Required (mTLS)** | No | No | No (`require_certificate false`) | No (`require_certificate false`) | Yes (`require_certificate true`) | Yes (`require_certificate true`) |
| **Broker Authentication** | Anonymous | Anonymous | Username + Password (`passwd`) | Username + Password (`passwd`) | X.509 Client Cert CN | X.509 Client Cert CN |
| **Topic Authorization (ACL)** | None | None | None | None | Per-CN ACL (`mosquitto/aclfile`) | Per-CN ACL (`mosquitto/aclfile`) |
| **ESP32 MQTT Role** | Subscriber only | Subscriber + Publisher | Subscriber + Publisher | Subscriber + Publisher + Health Monitor | Subscriber + Publisher + Health Monitor | Subscriber + Publisher + Health Monitor |
| **Subscribe Topic** | `esp32/led` | `esp32/led` | `led/control` | `led/control` | `led/control` *(ACL read-only)* | `led/control` *(ACL read-only)* |
| **Publish Topics** | *(None — Serial only)* | `esp32/led/status` | `led/status` | `led/status`, `led/integrity` (retained) | `led/status`, `led/integrity` *(ACL write-only)* | `led/status`, `led/integrity` *(ACL write-only)* |
| **Credential Storage** | Hardcoded plaintext | Hardcoded plaintext | AES-128-CTR NVS (5 fields) | Hardened AES-128-CTR NVS + ASCII check | Hardened AES-128-CTR NVS (3 fields) + `client_cert.h` | Hardened AES-128-CTR NVS (preserved across updates) |
| **Credential Provisioning** | Edit source & reflash | Edit source & reflash | First-boot Serial + `RESET` | Hardened Serial (`START`/`RESTART`) + `RESET` | Streamlined 3-step Serial + `RESET` | Streamlined 3-step Serial + `RESET` + `BOOTLOAD` |
| **NTP Clock Sync** | No | No | Yes (with offline LAN fallback) | Yes (with offline LAN fallback) | Yes (with offline LAN fallback) | Yes (with offline LAN fallback) |
| **GPIO Circuit Topology** | Single pin (`GPIO 2`) | Single pin (`GPIO 2`) | Single pin (`GPIO 2`) | 3-pin sensing (`GPIO 2`, `GPIO 18`, `GPIO 35`) | 3-pin sensing (`GPIO 2`, `GPIO 18`, `GPIO 35`) | 3-pin sensing (`GPIO 2`, `GPIO 18`, `GPIO 35`) |
| **Hardware Fault Detection** | No | No | No | 4-step ~2.5 ms probe, 3-check debounce, 8 states | 4-step ~2.5 ms probe, 3-check debounce, 8 states | 4-step ~2.5 ms probe, 3-check debounce, 8 states |
| **Production / Dev Build Modes** | No | No | No | Yes (`PRODUCTION_MODE 1` / `0`) | Yes (`PRODUCTION_MODE 1` / `0`) | Yes (`PRODUCTION_MODE 1` / `0`) |
| **Custom UART Bootloader** | No | No | No | No | No | **Yes (`uart_boot @ 0x10000`, `app @ 0x90000`, `boot_meta @ 0x290000`)** |
| **Python Packet Flasher** | No | No | No | No | No | **Yes (`tools/uart_flasher.py`, CRC-32 ARQ + SHA-256 verify)** |

---

## Architecture Progression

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

---

## Summary of Key Milestones

### `v1` — Cloud MQTT Foundation
- Established basic Wi-Fi Station connectivity and MQTT 3.1.1 control (`PubSubClient`) over `broker.emqx.io:1883`.
- Derived a unique Client ID from the ESP32's hardware eFuse MAC (`esp32_led_<hex>`).
- Mapped `ON`/`1`/`TRUE` and `OFF`/`0`/`FALSE` payloads on `esp32/led` to `GPIO 2`, with Serial Monitor logging only.

### `v1.1` — Bidirectional Telemetry
- Added `esp32/led/status` and a `logMessage()` helper so every connection event, subscription confirmation, command receipt, LED state change, and error is published back over MQTT in addition to Serial Monitor.
- Separated subscribe and publish topics to prevent infinite publish-subscribe echo loops.

### `v2` — Local TLS Broker & Encrypted NVS
- Migrated from the public cloud broker to a self-hosted **Mosquitto** broker on the operator's Arch Linux laptop (`mosquitto.conf`, `generate_certs.sh`, `passwd`).
- Enabled **Server-Side TLS 1.2+** (`port 8883`, `require_certificate false`, `allow_anonymous false`): the ESP32 verifies the broker using a pinned self-signed Root CA (`ca_cert.h`) and authenticates via MQTT username/password over the encrypted TLS channel.
- Replaced hardcoded Wi-Fi/MQTT secrets with **AES-128-CTR encrypted NVS** (`nvs_creds.h`) using a hardware eFuse MAC-bound key and per-write hardware-TRNG 16-byte IVs, provisioned interactively via Serial Monitor with runtime `RESET`.

### `v2.1` — Hardware Integrity Monitoring & Production Hardening
- Redesigned the external LED circuit with `GPIO 2` (`R1 = 330 Ω`), open-drain virtual GND `GPIO 18` (`R2 = 220 Ω`, isolated from physical `GND`), and `ADC1_CH7` `GPIO 35` (`R3 = 10 kΩ` pull-down on ESP32 side).
- Added a non-invasive ~`2.5 ms` 4-step electrical probe (`offSink`, `onSink`, `onFloat`, `offFloat`) running at boot and every `5000 ms` with `3`-sample debouncing to detect open circuits, LED removal, virtual GND disconnects/shorts, LED/resistor shorts, and suspected GND/pull-down faults—publishing retained updates to `led/integrity`.
- Introduced `PRODUCTION_MODE` (`1` = Production, `0` = Development) to suppress ESP-IDF and sensitive network/telemetry Serial logs in production while preserving first-boot provisioning, `RESET`, and encrypted MQTT telemetry.

### `v3` — Full Mutual TLS (mTLS) & Least-Privilege Topic ACLs
- Upgraded Mosquitto from Server-Side TLS (`require_certificate false` + `passwd`) to **Full Mutual TLS (mTLS)** (`require_certificate true`, `use_identity_as_username true`, `allow_anonymous false`, `acl_file aclfile`).
- Expanded `mosquitto/generate_certs.sh` into a 4-certificate OpenSSL PKI generating distinct `extendedKeyUsage=clientAuth` X.509 certificates for the ESP32 (`CN=esp32-led-subscriber`) and MQTTX/CLI (`CN=mqttx-controller`), verified for both chain validity and X.509 purpose (`sslserver` / `sslclient`).
- Configured `WiFiClientSecure` on the ESP32 with `setCACert(CA_CERT)`, `setCertificate(CLIENT_CERT)`, and `setPrivateKey(CLIENT_KEY)` (loaded from gitignored `MQTT/client_cert.h` with a `#if __has_include` compile guard and tracked `MQTT/client_cert.h.example`).
- Removed shared MQTT passwords completely: `connectMQTT()` authenticates purely via the X.509 client certificate CN, `mosquitto/aclfile` enforces strict per-CN topic permissions, and `nvs_creds.h` streamlines Serial provisioning to 3 network fields (`WiFi SSID`, `WiFi Password`, `Broker IP`) while scrubbing legacy `v2`/`v2.1` password keys on save.

### `v4` — Minimal Custom UART Bootloader & Python Packet Flasher
- Defined a custom 4 MB flash partition table (`partitions.csv`) with strictly separate memory regions: `nvs` (`0x9000`, 20 KB), `otadata` (`0xE000`, 8 KB), `uart_boot` (`factory @ 0x10000`, 512 KB), `app` (`ota_0 @ 0x90000`, 2048 KB), and `boot_meta` (`0x290000`, 64 KB).
- Built a minimal, zero-Wi-Fi/zero-TLS UART bootloader (`bootloader/bootloader.ino` + `bootloader/protocol.h`) that receives firmware binaries in CRC-32-protected framed packets (`0xAA 0x55 | TYPE | SEQ | LEN | PAYLOAD | CRC32`) with stop-and-wait ARQ retries and sequential sector erase (`OTA_WITH_SEQUENTIAL_WRITES`).
- Built a Python CLI host flasher (`tools/uart_flasher.py`) and one-time USB-UART install helper (`tools/build_and_install.sh`) enabling JTAG-free flashing and verification of any application binary (`MQTT/MQTT.ino` or `test_app/test_app.ino`).
- Enforced multi-layer validation prior to execution (`esp_ota_end` ESP32 image check, full flash read-back IEEE CRC-32 & SHA-256 verification, and CRC-32-protected `BootMetadata` persistence) before setting the active boot partition to `app` (`0x90000`) and rebooting.
- Added seamless bootloader re-entry from running applications via `BOOTLOAD`/`UPDATE` UART commands or holding the onboard `BOOT` button (`GPIO 0`).
