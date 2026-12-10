# ESP32 MQTT LED Control (`v1` → `v2.1`)

![Platform](https://img.shields.io/badge/Platform-ESP32-blue)
![Protocol](https://img.shields.io/badge/Protocol-MQTT%20%2F%20MQTTS%20(TLS%201.2%2B)-green)
![Broker](https://img.shields.io/badge/Broker-EMQX%20%E2%86%92%20Mosquitto-orange)
![Storage](https://img.shields.io/badge/Credentials-AES--128--CTR%20NVS-purple)

An incremental, production-oriented **ESP32 MQTT LED Control** project demonstrating the progression from a basic public-cloud MQTT subscriber (`v1`) to a locally hosted, TLS-encrypted, NVS-secured, hardware-fault-detecting IoT node (`v2.1`).

---

## Project Evolution

```mermaid
flowchart LR
    V1["v1\nCloud EMQX (1883)\nSubscriber Only\nHardcoded Wi-Fi"]
    V11["v1.1\nCloud EMQX (1883)\nBidirectional Pub/Sub\n(esp32/led/status)"]
    V2["v2\nLocal Mosquitto (8883 TLS)\nServer-Side CA + User/Pass\nAES-128-CTR Encrypted NVS"]
    V21["v2.1\n3-Pin GPIO Health Circuit\nRetained led/integrity\nProd / Dev Build Modes"]

    V1 --> V11 --> V2 --> V21
```

---

## Versions Overview

| Version | Directory | Key Highlights |
| :--- | :--- | :--- |
| **`v1`** | [`v1/`](v1/README.md) | Baseline ESP32 LED control over public **EMQX** (`broker.emqx.io:1883`), subscriber-only (`esp32/led`), Serial Monitor logging. |
| **`v1.1`** | [`v1.1/`](v1.1/README.md) | **Bidirectional MQTT**: ESP32 acts as both Subscriber (`esp32/led`) and Publisher (`esp32/led/status`) with loop-safe topic separation. |
| **`v2`** | [`v2/`](v2/README.md) | **Local Mosquitto Broker** on Arch Linux laptop, **Server-Side TLS 1.2+ (`MQTTS:8883`)**, username/password auth (`allow_anonymous false`, `require_certificate false`), OpenSSL PKI script, and **AES-128-CTR encrypted NVS** credential storage (no hardcoded secrets). |
| **`v2.1`** | [`v2.1/`](v2.1/README.md) | **Active GPIO Connection Health Detection** via redesigned 3-pin sensing circuit (`GPIO 2`, open-drain `GPIO 18`, `ADC1_CH7` `GPIO 35`), retained `led/integrity` telemetry, **Production vs. Development** build modes (`PRODUCTION_MODE`), and hardened NVS/Serial/TLS reliability. |

---

## Feature Comparison Matrix

| Feature | `v1` | `v1.1` | `v2` | `v2.1` |
| :--- | :---: | :---: | :---: | :---: |
| **MQTT Broker** | Public EMQX | Public EMQX | Local Mosquitto | Local Mosquitto |
| **Transport** | Plain TCP (`1883`) | Plain TCP (`1883`) | TLS 1.2+ (`8883`) | TLS 1.2+ (`8883`) |
| **Broker Verification** | None | None | Pinned Root CA (`ca_cert.h`) | Pinned Root CA (`ca_cert.h`) |
| **Client Authentication** | Anonymous | Anonymous | Username / Password | Username / Password |
| **ESP32 Publishes Status** | No | Yes (`esp32/led/status`) | Yes (`led/status`) | Yes (`led/status` + `led/integrity`) |
| **Encrypted NVS Creds** | No | No | Yes (AES-128-CTR) | Yes (AES-128-CTR + ASCII validation) |
| **Serial Provisioning / `RESET`** | No | No | Yes | Yes (Hardened + `RESTART`) |
| **GPIO Hardware Health Probe** | No | No | No | Yes (4-step probe, 8 fault states) |
| **Production / Dev Modes** | No | No | No | Yes (`PRODUCTION_MODE`) |

---

## Repository Structure

```text
.
├── README.md               # This repository overview
├── DOCUMENTATION.md        # Master technical documentation & version matrix
├── versions.txt            # Original version notes
├── v1/                     # Cloud EMQX subscriber-only LED control
│   ├── README.md
│   ├── DOCUMENTATION.md
│   └── MQTT/MQTT.ino
├── v1.1/                   # Cloud EMQX bidirectional subscriber + publisher
│   ├── README.md
│   ├── DOCUMENTATION.md
│   └── MQTT/MQTT.ino
├── v2/                     # Local TLS Mosquitto broker + encrypted NVS
│   ├── README.md
│   ├── DOCUMENTATION.md
│   ├── MQTT/               # MQTT.ino, nvs_creds.h, ca_cert.h
│   └── mosquitto/          # mosquitto.conf, generate_certs.sh
└── v2.1/                   # GPIO health detection + circuit redesign + Prod/Dev modes
    ├── README.md
    ├── DOCUMENTATION.md
    ├── MQTT/               # MQTT.ino, nvs_creds.h, ca_cert.h, diagram.json
    └── mosquitto/          # mosquitto.conf, generate_certs.sh
```

---

## Security Reminder Before Pushing to GitHub

- **`v1` & `v1.1`:** Replace any personal `WIFI_SSID` / `WIFI_PASSWORD` strings in `v1/MQTT/MQTT.ino` and `v1.1/MQTT/MQTT.ino` with placeholders before committing to a public repository.
- **`v2` & `v2.1`:** Never commit private keys or password hashes (`mosquitto/certs/ca.key`, `mosquitto/certs/server.key`, `mosquitto/passwd`). Add them to `.gitignore` and regenerate them per host with `./generate_certs.sh <LAPTOP_LAN_IP>`.
