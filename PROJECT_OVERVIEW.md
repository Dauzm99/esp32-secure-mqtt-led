# ESP32 MQTT LED Control (`v1` → `v3`)

![Platform](https://img.shields.io/badge/Platform-ESP32-blue)
![Protocol](https://img.shields.io/badge/Protocol-MQTT%20%2F%20mTLS%20(TLS%201.2%2B)-green)
![Broker](https://img.shields.io/badge/Broker-EMQX%20%E2%86%92%20Mosquitto-orange)
![Storage](https://img.shields.io/badge/Credentials-X.509%20mTLS%20%2B%20AES--128--CTR%20NVS-purple)

An incremental, production-oriented **ESP32 MQTT LED Control** project demonstrating the progression from a basic public-cloud MQTT subscriber (`v1`) to a locally hosted, **Mutual TLS (mTLS)** authenticated, ACL-authorized, NVS-secured, hardware-fault-detecting IoT node (`v3`).

---

## Project Evolution

```mermaid
flowchart LR
    V1["v1\nCloud EMQX (1883)\nSubscriber Only\nHardcoded Wi-Fi"]
    V11["v1.1\nCloud EMQX (1883)\nBidirectional Pub/Sub\n(esp32/led/status)"]
    V2["v2\nLocal Mosquitto (8883 TLS)\nServer-Side CA + User/Pass\nAES-128-CTR Encrypted NVS"]
    V21["v2.1\n3-Pin GPIO Health Circuit\nRetained led/integrity\nProd / Dev Build Modes"]
    V3["v3\nFull Mutual TLS (mTLS)\nX.509 Client Certs + CN Identity\nPer-CN Topic ACLs"]

    V1 --> V11 --> V2 --> V21 --> V3
```

---

## Versions Overview

| Version | Git Tag / Branch | Key Highlights |
| :--- | :--- | :--- |
| **`v1`** | [`v1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1) | Baseline ESP32 LED control over public **EMQX** (`broker.emqx.io:1883`), subscriber-only (`esp32/led`), Serial Monitor logging. |
| **`v1.1`** | [`v1.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v1.1) | **Bidirectional MQTT**: ESP32 acts as both Subscriber (`esp32/led`) and Publisher (`esp32/led/status`) with loop-safe topic separation. |
| **`v2`** | [`v2`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2) | **Local Mosquitto Broker** on Arch Linux laptop, **Server-Side TLS 1.2+ (`MQTTS:8883`)**, username/password auth (`allow_anonymous false`, `require_certificate false`), OpenSSL PKI script, and **AES-128-CTR encrypted NVS** credential storage (no hardcoded secrets). |
| **`v2.1`** | [`v2.1`](https://github.com/Dauzm99/esp32-secure-mqtt-led/tree/v2.1) | **Active GPIO Connection Health Detection** via redesigned 3-pin sensing circuit (`GPIO 2`, open-drain `GPIO 18`, `ADC1_CH7` `GPIO 35`), retained `led/integrity` telemetry, **Production vs. Development** build modes (`PRODUCTION_MODE`), and hardened NVS/Serial/TLS reliability. |
| **`v3`** | `main` *(current)* | **Full Mutual TLS (mTLS)**: Mosquitto enforces `require_certificate true`, `use_identity_as_username true`, and per-CN least-privilege topic ACLs (`mosquitto/aclfile`); OpenSSL PKI generates distinct `clientAuth` certs for ESP32 (`CN=esp32-led-subscriber`) and MQTTX (`CN=mqttx-controller`); ESP32 authenticates via `CLIENT_CERT`/`CLIENT_KEY` (gitignored `MQTT/client_cert.h`) with passwordless MQTT and 3-step encrypted NVS setup. |

---

## Feature Comparison Matrix

| Feature | `v1` | `v1.1` | `v2` | `v2.1` | `v3` |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **MQTT Broker** | Public EMQX | Public EMQX | Local Mosquitto | Local Mosquitto | Local Mosquitto |
| **Transport** | Plain TCP (`1883`) | Plain TCP (`1883`) | TLS 1.2+ (`8883`) | TLS 1.2+ (`8883`) | **Mutual TLS 1.2+ (`8883`)** |
| **Broker Verification** | None | None | Pinned Root CA | Pinned Root CA | Pinned Root CA (`ca_cert.h`) |
| **Client Authentication** | Anonymous | Anonymous | Username / Password | Username / Password | **X.509 Client Cert (`mTLS`)** |
| **Topic Authorization (ACL)** | None | None | None | None | **Per-CN ACL (`mosquitto/aclfile`)** |
| **ESP32 Publishes Status** | No | Yes (`esp32/led/status`) | Yes (`led/status`) | Yes (`led/status` + `led/integrity`) | Yes (`led/status` + `led/integrity`) |
| **Encrypted NVS Creds** | No | No | Yes (5 fields) | Yes (5 fields + ASCII check) | **Yes (3 network fields + legacy scrub)** |
| **Serial Provisioning / `RESET`** | No | No | Yes | Yes (Hardened + `RESTART`) | Yes (Streamlined 3-step + `RESTART`) |
| **GPIO Hardware Health Probe** | No | No | No | Yes (4-step probe, 8 fault states) | Yes (4-step probe, 8 fault states) |
| **Production / Dev Modes** | No | No | No | Yes (`PRODUCTION_MODE`) | Yes (`PRODUCTION_MODE`) |

---

## Repository Structure (`v3` on `main`)

```text
.
├── README.md                   # Main v3 guide, documentation index & project evolution
├── PROJECT_OVERVIEW.md         # This repository overview & version comparison
├── MASTER_DOCUMENTATION.md     # Master technical documentation & milestone index
├── DOCUMENTATION.md            # Detailed v3 technical specification
├── CODE_EXPLANATION.md         # Line-by-line code walkthrough
├── versions.txt                # Version progression notes
├── MQTT/
│   ├── MQTT.ino                # ESP32 mTLS subscriber, LED controller, GPIO monitor & Prod/Dev modes
│   ├── nvs_creds.h             # Hardened AES-128-CTR encrypted NVS helper
│   ├── ca_cert.h               # Root CA certificate header (auto-updated by generate_certs.sh)
│   ├── client_cert.h.example   # Safe template for gitignored MQTT/client_cert.h
│   └── diagram.json            # Wokwi breadboard wiring diagram
└── mosquitto/
    ├── mosquitto.conf          # Mosquitto mTLS broker config (port 8883 + CN identity + ACL)
    ├── aclfile                 # Per-certificate-CN least-privilege topic ACLs
    └── generate_certs.sh       # Generates Root CA + Server + ESP32 + MQTTX mTLS certs
```

---

## Security Reminder Before Pushing to GitHub

- **`v1` & `v1.1`:** Always keep placeholder `WIFI_SSID` / `WIFI_PASSWORD` strings in `MQTT/MQTT.ino`.
- **`v2`, `v2.1` & `v3`:** Never commit private keys, leaf certs, or password files (`mosquitto/certs/*.key`, `mosquitto/certs/server.crt`, `mosquitto/certs/esp32.crt`, `mosquitto/certs/mqttx.crt`, `mosquitto/passwd`, and especially **`MQTT/client_cert.h`**). They are excluded via `.gitignore` and regenerated per host with `./mosquitto/generate_certs.sh <BROKER_LAN_IP>`.
