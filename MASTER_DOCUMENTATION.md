# ESP32 MQTT LED Control — Complete Project Documentation (`v1` → `v4.1`)

This master documentation index summarizes the end-to-end engineering evolution of the **ESP32 MQTT LED Control** project across all seven releases—from a basic public-cloud MQTT subscriber (`v1`) to a locally hosted, **Mutual TLS (mTLS)** authenticated, ACL-authorized, NVS-secured, hardware-fault-detecting IoT device (`v3`), a **custom minimal UART packet-based bootloader (`v4`)**, and now **`v4.1` on Native ESP-IDF `v6.1.1` with dual-slot A/B round-robin firmware updates, RAID-1-style backup preservation, automatic crash rollback, and instant manual rollback**.

---

## Version Documentation Index

| Version | Focus / Milestone | Reference |
| :--- | :--- | :--- |
| **`v1`** | Baseline ESP32 MQTT LED controller using public EMQX cloud broker (subscriber-only) | [`v1` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1) |
| **`v1.1`** | Bidirectional MQTT communication (ESP32 acts as both Subscriber and Publisher) | [`v1.1` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1.1) |
| **`v2`** | Local server-side Mosquitto broker, Server-Side TLS (`MQTTS:8883`), username/password auth, and AES-128-CTR encrypted NVS | [`v2` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2) |
| **`v2.1`** | Active 3-pin GPIO hardware health detection, redesigned sensing circuit, Production vs. Development modes, and hardened provisioning/networking | [`v2.1` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2.1) |
| **`v3`** | Full Mutual TLS (mTLS) with X.509 client certificates (`esp32.crt`, `mqttx.crt`), CN-based broker identity (`use_identity_as_username true`), and least-privilege topic ACLs (`mosquitto/aclfile`) | [`v3` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v3) |
| **`v4`** | Minimal Custom UART Bootloader & Python Packet Flasher (Arduino-ESP32) with separate `uart_boot` (`0x10000`) and single `app` (`0x90000`) regions, CRC-32 stop-and-wait ARQ over UART, flash read-back CRC-32/SHA-256 validation, and JTAG-free updates | [`v4` tag](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v4) |
| **`v4.1`** | **Native ESP-IDF `v6.1.1` + Dual-Slot A/B Round-Robin Bootloader & Automatic Crash Rollback** (`app_0 @ 0x070000` / `app_1 @ 0x220000`, `boot_meta @ 0x3D0000`, `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`, protocol `v2`, `CMD_ROLLBACK`, and Antigravity IDE GUI Menuconfig/Partition Table workflow) | [`DOCUMENTATION.md`](DOCUMENTATION.md) |

---

## Feature Evolution Matrix

| Capability | `v1` | `v1.1` | `v2` | `v2.1` | `v3` | `v4` | `v4.1` |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **SDK / Framework** | Arduino-ESP32 | Arduino-ESP32 | Arduino-ESP32 | Arduino-ESP32 | Arduino-ESP32 | Arduino-ESP32 | **Native ESP-IDF `v6.1.1`** |
| **MQTT Broker** | Public EMQX | Public EMQX | Local Mosquitto | Local Mosquitto | Local Mosquitto | Local Mosquitto | Local Mosquitto |
| **Transport & Port** | Plain TCP (`1883`) | Plain TCP (`1883`) | TLS 1.2+ (`8883`) | TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) | Mutual TLS 1.2+ (`8883`) |
| **Server TLS Verification** | None | None | Pinned Root CA | Pinned Root CA | Pinned Root CA | Pinned Root CA | Pinned Root CA (`ca_cert.pem`) |
| **Client Cert Required (mTLS)** | No | No | No | No | Yes | Yes | Yes (`require_certificate true`) |
| **Broker Authentication** | Anonymous | Anonymous | User + Pass | User + Pass | X.509 Client Cert CN | X.509 Client Cert CN | X.509 Client Cert CN |
| **Topic Authorization (ACL)** | None | None | None | None | Per-CN ACL | Per-CN ACL | Per-CN ACL (`mosquitto/aclfile`) |
| **ESP32 MQTT Role** | Sub only | Sub + Pub | Sub + Pub | Sub + Pub + Health | Sub + Pub + Health | Sub + Pub + Health | Sub + Pub + Health |
| **Subscribe Topic** | `esp32/led` | `esp32/led` | `led/control` | `led/control` | `led/control` *(read)* | `led/control` *(read)* | `led/control` *(ACL read-only)* |
| **Publish Topics** | *(Serial only)* | `esp32/led/status` | `led/status` | `led/status`, `led/integrity` | `led/status`, `led/integrity` | `led/status`, `led/integrity` | `led/status`, `led/integrity` *(ACL write-only)* |
| **Credential Storage** | Hardcoded | Hardcoded | AES-128-CTR NVS | Hardened NVS | Hardened NVS (3 fields) | Preserved across flashes | Preserved across A/B updates (PSA AES-128-CTR) |
| **Serial Commands** | None | None | `RESET` | `START`/`RESTART`/`RESET` | `START`/`RESTART`/`RESET` | + `BOOTLOAD` | + `BOOTLOAD` + **`ROLLBACK`** |
| **NTP Clock Sync** | No | No | Yes | Yes | Yes | Yes | Yes (offline LAN fallback) |
| **GPIO Circuit Topology** | `GPIO 2` | `GPIO 2` | `GPIO 2` | 3-pin (`2`, `18`, `35`) | 3-pin (`2`, `18`, `35`) | 3-pin (`2`, `18`, `35`) | 3-pin (`2`, `18`, `35`, ADC1 oneshot) |
| **Hardware Fault Detection** | No | No | No | 4-step, 8 states | 4-step, 8 states | 4-step, 8 states | 4-step, 8 states |
| **Production / Dev Build Modes** | No | No | No | Yes | Yes | Yes | Yes (Menuconfig GUI) |
| **Custom UART Bootloader** | No | No | No | No | No | Single app (`ota_0 @ 0x90000`) | **Dual A/B (`app_0 @ 0x070000`, `app_1 @ 0x220000`)** |
| **Auto Crash Rollback & Backup** | No | No | No | No | No | No | **Yes (Round-Robin + Stage-2 + `CMD_ROLLBACK`)** |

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
    V41["v4.1 (Native ESP-IDF)\nDual A/B Round-Robin Slots\nBackup Preservation\nAuto & Manual Rollback"]

    V1 --> V11 --> V2 --> V21 --> V3 --> V4 --> V41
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
- Migrated from the public cloud broker to a self-hosted **Mosquitto** broker on the operator's Linux host (`mosquitto.conf`, `generate_certs.sh`, `passwd`).
- Enabled **Server-Side TLS 1.2+** (`port 8883`, `require_certificate false`, `allow_anonymous false`): the ESP32 verifies the broker using a pinned self-signed Root CA (`ca_cert.h`) and authenticates via MQTT username/password over the encrypted TLS channel.
- Replaced hardcoded Wi-Fi/MQTT secrets with **AES-128-CTR encrypted NVS** (`nvs_creds.h`) using a hardware eFuse MAC-bound key and per-write hardware-TRNG 16-byte IVs, provisioned interactively via Serial Monitor with runtime `RESET`.

### `v2.1` — Hardware Integrity Monitoring & Production Hardening
- Redesigned the external LED circuit with `GPIO 2` (`R1 = 330 Ω`), open-drain virtual GND `GPIO 18` (`R2 = 220 Ω`, isolated from physical `GND`), and `ADC1_CH7` `GPIO 35` (`R3 = 10 kΩ` pull-down on ESP32 side).
- Added a non-invasive ~`2.5 ms` 4-step electrical probe (`offSink`, `onSink`, `onFloat`, `offFloat`) running at boot and every `5000 ms` with `3`-sample debouncing to detect open circuits, LED removal, virtual GND disconnects/shorts, LED/resistor shorts, and suspected GND/pull-down faults—publishing retained updates to `led/integrity`.
- Introduced `PRODUCTION_MODE` (`1` = Production, `0` = Development) to suppress ESP-IDF and sensitive network/telemetry Serial logs in production while preserving first-boot provisioning, `RESET`, and encrypted MQTT telemetry.

### `v3` — Full Mutual TLS (mTLS) & Least-Privilege Topic ACLs
- Upgraded Mosquitto from Server-Side TLS (`require_certificate false` + `passwd`) to **Full Mutual TLS (mTLS)** (`require_certificate true`, `use_identity_as_username true`, `allow_anonymous false`, `acl_file aclfile`).
- Expanded `mosquitto/generate_certs.sh` into a 4-certificate OpenSSL PKI generating distinct `extendedKeyUsage=clientAuth` X.509 certificates for the ESP32 (`CN=esp32-led-subscriber`) and MQTTX/CLI (`CN=mqttx-controller`), verified for both chain validity and X.509 purpose (`sslserver` / `sslclient`).
- Configured mutual TLS client credentials on the ESP32 (`CA_CERT`, `CLIENT_CERT`, `CLIENT_KEY`), removed shared MQTT passwords completely, enforced strict per-CN topic permissions in `mosquitto/aclfile`, and streamlined encrypted NVS provisioning to 3 network fields (`WiFi SSID`, `WiFi Password`, `Broker IP`) while scrubbing legacy `v2`/`v2.1` password keys on save.

### `v4` — Minimal Custom UART Bootloader & Python Packet Flasher (Arduino-ESP32)
- Defined a custom 4 MB flash partition table (`partitions.csv`) with strictly separate memory regions: `nvs` (`0x9000`, 20 KB), `otadata` (`0xE000`, 8 KB), `uart_boot` (`factory @ 0x10000`, 512 KB), `app` (`ota_0 @ 0x90000`, 2048 KB), and `boot_meta` (`0x290000`, 64 KB).
- Built a minimal, zero-Wi-Fi/zero-TLS UART bootloader (`bootloader/bootloader.ino` + `bootloader/protocol.h`) that receives firmware binaries in CRC-32-protected framed packets (`0xAA 0x55 | TYPE | SEQ | LEN | PAYLOAD | CRC32`) with stop-and-wait ARQ retries and sequential sector erase (`OTA_WITH_SEQUENTIAL_WRITES`).
- Built a Python CLI host flasher (`tools/uart_flasher.py`) and one-time USB-UART install helper (`tools/build_and_install.sh`) enabling JTAG-free flashing and 6-layer post-write validation (size, `esp_ota_end`, flash read-back CRC-32 & SHA-256, `BootMetadata`, and active boot partition) with seamless `BOOTLOAD`/`GPIO 0` re-entry.

### `v4.1` — Native ESP-IDF `v6.1.1` + Dual-Slot A/B Round-Robin Bootloader & Automatic Rollback
- **100% Native ESP-IDF `v6.1.1` Migration:** Rebuilt the main mTLS MQTT app (`main/`), custom UART bootloader (`firmware/bootloader/`), sample test app (`firmware/test_app/`), and shared protocol/metadata component (`components/boot_protocol/`) using native ESP-IDF APIs (`esp_mqtt_client`, `esp-tls`, TF-PSA-Crypto `PSA_ALG_CTR`/`PSA_ALG_SHA_256`, `esp_adc/adc_oneshot` + line-fitting calibration, `esp_ota_ops`, and FreeRTOS), configured for Antigravity IDE with the official ESP-IDF GUI extension (`Menuconfig`, `Partition Table Editor`, `esp-clangd`, and `.vscode/tasks.json`).
- **Dual-Slot A/B Round-Robin Partition Layout (`partitions.csv`):** Replaced the single application partition with two symmetric `1728 KB` slots — `app_0` (`ota_0 @ 0x070000`) and `app_1` (`ota_1 @ 0x220000`) — alongside `uart_boot` (`factory @ 0x010000`, `384 KB`), `nvs` (`0x009000`, `20 KB`), `otadata` (`0x00E000`, `8 KB`), and CRC-32-protected `boot_meta` (`0x3D0000`, `64 KB`).
- **RAID-1-Style Backup Preservation During Updates:** `select_round_robin_target()` in `firmware/bootloader/main/bootloader_main.c` (`v4.1-ab-1.0`, protocol `v2`) always writes incoming firmware exclusively to the **inactive** slot (`last_good_slot ^ 1`). Power loss, cable unplug, CRC errors, or invalid binaries mid-flash never disturb the confirmed working firmware in the backup slot.
- **Probation Self-Testing & Automatic Crash Rollback:** Enabled `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` across all targets. Newly flashed firmware boots in `ESP_OTA_IMG_PENDING_VERIFY` state and must pass its self-test (`MQTT_EVENT_CONNECTED` in `main/app_main.c`, or 2 s healthy uptime in `firmware/test_app`) and call `boot_meta_confirm_running_app()`. If it crashes or resets before confirming (verified live via `./tools/idf_build_and_install.sh build-crash-test`), Stage-2 marks the slot `ESP_OTA_IMG_ABORTED` and returns to `uart_boot`, which invalidates the failed slot, increments `rollback_count`, verifies the backup slot's flash CRC-32 + SHA-256, and automatically boots the backup firmware.
- **Instant Manual Rollback:** Added `CMD_ROLLBACK (0x08)` (`python3 tools/uart_flasher.py --port /dev/ttyUSB0 --rollback`) and the runtime UART `ROLLBACK` command in both `main` and `test_app`, with `ERR_NO_BACKUP_SLOT` protection when no confirmed backup slot exists.
