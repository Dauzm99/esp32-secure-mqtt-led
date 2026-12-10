# ESP32 MQTT LED Control — Complete Project Documentation (`v1` → `v2.1`)

This master documentation index summarizes the end-to-end engineering evolution of the **ESP32 MQTT LED Control** project across all four releases—from a basic public-cloud MQTT subscriber (`v1`) to a locally hosted, TLS-encrypted, NVS-secured, hardware-fault-detecting IoT device with Production/Development build modes (`v2.1`).

---

## Version Documentation Index

| Version | Focus / Milestone | Detailed Documentation |
| :--- | :--- | :--- |
| **`v1`** | Baseline ESP32 MQTT LED controller using public EMQX cloud broker (subscriber-only) | [`v1/DOCUMENTATION.md`](v1/DOCUMENTATION.md) |
| **`v1.1`** | Bidirectional MQTT communication (ESP32 acts as both Subscriber and Publisher) | [`v1.1/DOCUMENTATION.md`](v1.1/DOCUMENTATION.md) |
| **`v2`** | Local server-side Mosquitto broker, Server-Side TLS (`MQTTS:8883`), username/password auth, and AES-128-CTR encrypted NVS | [`v2/DOCUMENTATION.md`](v2/DOCUMENTATION.md) |
| **`v2.1`** | Active 3-pin GPIO hardware health detection, redesigned sensing circuit, Production vs. Development modes, and hardened provisioning/networking | [`v2.1/DOCUMENTATION.md`](v2.1/DOCUMENTATION.md) |

---

## Feature Evolution Matrix

| Capability | `v1` | `v1.1` | `v2` | `v2.1` |
| :--- | :---: | :---: | :---: | :---: |
| **MQTT Broker** | Public EMQX (`broker.emqx.io`) | Public EMQX (`broker.emqx.io`) | Local Mosquitto (Arch Linux laptop) | Local Mosquitto (Arch Linux laptop) |
| **Transport & Port** | Plain TCP (`1883`) | Plain TCP (`1883`) | TLS 1.2+ / MQTTS (`8883`) | TLS 1.2+ / MQTTS (`8883`) |
| **Server TLS Verification** | None | None | Pinned Self-Signed Root CA (`ca_cert.h`) | Pinned Self-Signed Root CA (`ca_cert.h`) |
| **Client Cert Required (mTLS)** | No | No | No (`require_certificate false`) | No (`require_certificate false`) |
| **Broker Authentication** | Anonymous | Anonymous | Username + Password (`passwd`) | Username + Password (`passwd`) |
| **ESP32 MQTT Role** | Subscriber only | Subscriber + Publisher | Subscriber + Publisher | Subscriber + Publisher + Health Monitor |
| **Subscribe Topic** | `esp32/led` | `esp32/led` | `led/control` | `led/control` |
| **Publish Topics** | *(None — Serial only)* | `esp32/led/status` | `led/status` | `led/status`, `led/integrity` (retained) |
| **Credential Storage** | Hardcoded plaintext | Hardcoded plaintext | AES-128-CTR Encrypted NVS (`nvs_creds.h`) | Hardened AES-128-CTR Encrypted NVS + ASCII validation |
| **Credential Provisioning** | Edit source & reflash | Edit source & reflash | First-boot Serial + runtime `RESET` | Hardened Serial (`START`/`RESTART`) + non-blocking `RESET` |
| **NTP Clock Sync** | No | No | Yes (with offline LAN fallback) | Yes (with offline LAN fallback) |
| **GPIO Circuit Topology** | Single pin (`GPIO 2`) | Single pin (`GPIO 2`) | Single pin (`GPIO 2`) | 3-pin sensing (`GPIO 2`, `GPIO 18` Open-Drain, `GPIO 35` ADC1 + `R1`/`R2`/`R3`) |
| **Hardware Fault Detection** | No | No | No | 4-step ~2.5 ms probe, 3-check debounce, 8 classified states |
| **Production / Dev Build Modes** | No | No | No | Yes (`PRODUCTION_MODE 1` / `0`) |

---

## Architecture Progression

```mermaid
flowchart LR
    V1["v1\nCloud EMQX (1883)\nSubscriber Only\nHardcoded Creds"]
    V11["v1.1\nCloud EMQX (1883)\nBidirectional Pub/Sub\n(esp32/led/status)"]
    V2["v2\nLocal Mosquitto (8883 TLS)\nServer-Side CA + User/Pass\nAES-128-CTR Encrypted NVS"]
    V21["v2.1\n3-Pin GPIO Health Circuit\nRetained led/integrity\nProd / Dev Build Modes"]

    V1 --> V11 --> V2 --> V21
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
