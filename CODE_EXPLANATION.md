# Line-by-Line Code Explanation (`v3` — Mutual TLS / mTLS)

This document provides a complete line-by-line explanation of every source, header, configuration, ACL, script, and circuit diagram file in this project:

1. `MQTT/nvs_creds.h` — AES-128-CTR encrypted NVS network credential storage
2. `MQTT/ca_cert.h` — Embedded Root CA certificate for server verification
3. `MQTT/client_cert.h.example` *(and gitignored `MQTT/client_cert.h`)* — Embedded ESP32 mTLS client certificate & private key
4. `MQTT/MQTT.ino` — ESP32 Wi-Fi + Mutual TLS (mTLS) subscriber, LED controller, Production/Development modes & GPIO hardware integrity monitor
5. `mosquitto/mosquitto.conf` — Mosquitto Mutual TLS (mTLS) broker configuration
6. `mosquitto/aclfile` — Per-certificate-CN least-privilege topic Access Control List
7. `mosquitto/generate_certs.sh` — OpenSSL 4-certificate mTLS PKI & header generator script
8. `MQTT/diagram.json` — Wokwi breadboard circuit diagram for the ESP32 sensing hardware

---

## 1. `MQTT/nvs_creds.h` — Encrypted NVS Network Credential Storage

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1 | `#pragma once` | Header guard preventing this file from being included more than once during compilation. |
| 3–7 | `#include <Arduino.h>` ... `#include <string.h>` | Includes Arduino core, `Preferences` (NVS), `esp_random()`, mbedTLS AES, and `memchr`/`memcpy`. |
| 9–16 | `struct Credentials { wifiSsid, wifiPass, mqttHost; };` | Groups the 3 network settings in RAM (in `v3`, MQTT client authentication uses X.509 mTLS certificates rather than username/password). |
| 18–20 | `namespace NvsCreds { ... NVS_NAMESPACE = "creds";` | Wraps all NVS helpers inside `NvsCreds` using the `"creds"` partition namespace. |
| 22–31 | `inline bool isPrintableAscii(const String& value)` | Rejects any corrupted or non-printable binary bytes (`< 0x20` or `> 0x7E`) so garbled NVS data triggers re-provisioning cleanly. |
| 33–43 | `inline void deriveDeviceKey(uint8_t key[16])` | Derives a 16-byte AES-128 key unique to this physical ESP32 by XORing a constant salt (`"LED_MQTT_NVS_V2!"`) with the chip's 64-bit eFuse MAC. |
| 45–60 | `inline void aesCtrCrypt(...)` | Symmetric AES-128-CTR encryption/decryption helper via `mbedtls_aes_crypt_ctr`. |
| 62–84 | `inline bool putEncrypted(...)` | Generates a random 16-byte IV (`esp_random()`), encrypts `value` into `[IV | ciphertext]`, stores it in NVS, and returns whether all bytes were written. Removes the key if empty. |
| 86–114 | `inline String getDecrypted(...)` | Checks `prefs.isKey(keyName)` first (avoiding ESP-IDF `NOT_FOUND` log spam), verifies exact read length and absence of embedded NUL bytes, and decrypts `[IV | ciphertext]` back to a `String`. |
| 116–133 | `inline bool load(Credentials& creds)` | Opens `"creds"` cleanly without `NOT_FOUND` log noise, decrypts `"ssid"`, `"pass"`, and `"mhost"`, and verifies `wifiSsid` and `mqttHost` are non-empty and all 3 fields are printable ASCII. |
| 135–152 | `inline bool save(const Credentials& creds)` | Encrypts and persists all 3 network fields into NVS, scrubs legacy `v2`/`v2.1` `"muser"`/`"mpass"` keys if upgrading to `v3`, and returns `true` only if every write succeeded. |
| 154–160 | `inline void clear()` | Erases every key in the `"creds"` namespace. |
| 162 | `}  // namespace NvsCreds` | Closes the `NvsCreds` namespace. |

---

## 2. `MQTT/ca_cert.h` — Root CA Certificate Header

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1 | `#pragma once` | Ensures the header is included at most once per compilation unit. |
| 3–4 | `// Root CA certificate ...` | Comments noting that `mosquitto/generate_certs.sh` automatically populates this file. |
| 5 | `static const char CA_CERT[] = R"EOF(` | Starts a C++ raw string literal (`R"EOF(...)EOF"`) so multi-line PEM text can be embedded cleanly without escaping newlines. |
| 6–24 | `-----BEGIN CERTIFICATE-----` ... `-----END CERTIFICATE-----` | Root CA certificate PEM block (`ca.crt`) embedded by `mosquitto/generate_certs.sh` so the ESP32 verifies the Mosquitto TLS server. |
| 25 | `)EOF";` | Closes the raw string literal and terminates the `CA_CERT` declaration. |

---

## 3. `MQTT/client_cert.h.example` & `MQTT/client_cert.h` — ESP32 mTLS Client Cert & Key

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1 | `#pragma once` | Header guard. |
| 3–6 | Comment header | Documents that `MQTT/client_cert.h` is **gitignored** because it contains the ESP32's private key (`esp32.key`), and is generated automatically by `cd mosquitto && ./generate_certs.sh <BROKER_LAN_IP>`. |
| 8–12 | `static const char CLIENT_CERT[] = R"EOF(...)EOF";` | Embeds `mosquitto/certs/esp32.crt` (`CN=esp32-led-subscriber`, `extendedKeyUsage=clientAuth`) presented to Mosquitto during the mTLS handshake. |
| 14–18 | `static const char CLIENT_KEY[] = R"EOF(...)EOF";` | Embeds `mosquitto/certs/esp32.key` (2048-bit RSA private key, `chmod 600`) used by mbedTLS to sign the TLS `CertificateVerify` proof-of-possession message. |

---

## 4. `MQTT/MQTT.ino` — ESP32 mTLS Subscriber, LED Controller & GPIO Integrity Monitor

### Hardware Circuit Reference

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

### Line-by-Line Walkthrough

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1–7 | `#include <WiFi.h>` ... `#include "ca_cert.h"` | Includes ESP32 Wi-Fi, `WiFiClientSecure` (mTLS), `PubSubClient` (MQTT), `<time.h>` (NTP), `<esp_log.h>` (log suppression in Production mode), `nvs_creds.h`, and `ca_cert.h`. |
| 8–12 | `#if __has_include("client_cert.h") ... #else #error ... #endif` | Includes gitignored `client_cert.h` (`CLIENT_CERT` + `CLIENT_KEY`), or fails compilation with clear instructions to run `./mosquitto/generate_certs.sh <BROKER_LAN_IP>`. |
| 14–17 | `#ifndef PRODUCTION_MODE` ... `#define PRODUCTION_MODE 1` ... `#endif` | Selects the compilation mode (`1` = Production default, `0` = Development). Wrapping in `#ifndef` allows CLI overrides (`-DPRODUCTION_MODE=0`). |
| 19–27 | `#if PRODUCTION_MODE` ... `#define DEV_PRINT(...)` ... `#endif` | Defines safe `do {} while (0)` no-op macros in Production mode and `Serial.print` / `println` / `printf` in Development mode. |
| 29–37 | `constexpr ... MQTT_PORT / BUFFER_SIZE / TIMEOUT / TOPICS` | Configures mTLS port `8883`, 512-byte MQTT packet buffer, 15 s socket/TLS timeouts, `MQTT_CLIENT_ID = "esp32-led-subscriber"` (matching client cert CN & `aclfile`), `led/control`, `led/status`, and `led/integrity`. |
| 39–42 | `constexpr int LED_PIN = 2; VGND_PIN = 18; SENSE_PIN = 35;` | Assigns GPIO 2 as LED drive output, GPIO 18 as open-drain virtual GND, and GPIO 35 (`ADC1_CH7`) as the sensing input (works concurrently with Wi-Fi). |
| 44–47 | `constexpr float R1_OHMS = 330.0f; R2_OHMS = 220.0f; R3_OHMS = 10000.0f;` | Configurable starting resistor values for a standard red LED (`R2_OHMS` is also used in Development mode to estimate LED current in mA). |
| 49–55 | `constexpr ... ADC_SAMPLES / ADC_SETTLE_US / ADC_SAMPLE_DELAY_US / CONFIRM_COUNT / INTERVALS` | Configures `4` averaged ADC samples, `300 µs` settling per step, `50 µs` inter-sample delay (~2.5 ms total 4-step probe, ~0.5 ms ON pulse), `3` consecutive matching readings to confirm state changes, `5 s` periodic check interval, and `5 s` publish retry throttle. |
| 57–63 | `constexpr int THRESH_*_MV` | Configurable millivolt thresholds for idle-low max (`150 mV`), normal sink window (`250–950 mV`), float minimum (`1000 mV`), sink-to-float rise (`250 mV`), and near-rail short detection (`2500 mV`). |
| 65–75 | `enum HardwareState { ... };` | Enumerates confirmed hardware integrity states (unknown, healthy, and 7 fault classifications). |
| 77–88 | Globals (`creds`, `tlsClient`, `mqtt`, `ledCommandedOn`, integrity state) | Global credential struct, TLS/MQTT clients, commanded LED state, confirmation counters, and non-blocking `millis()` timestamps. |
| 90–94 | `void applyLedState()` | Drives `GPIO 18` `LOW` (sinking virtual GND) and restores `GPIO 2` to `ledCommandedOn`. |
| 96–118 | `const char* hardwareStateMessage(HardwareState state)` | Maps each `HardwareState` to a concise MQTT payload naming suspected pins/components. |
| 120–136 | `readSenseMilliVolts()` / `probeStateMilliVolts(...)` | Drives `(GPIO 2, GPIO 18)`, waits `300 µs`, and averages `4` calibrated `analogReadMilliVolts(SENSE_PIN)` readings. |
| 138–182 | `HardwareState measureHardwareState()` | Runs the 4-step probe (`vOffSink`, `vOnSink`, `vOnFloat`, `vOffFloat`), restores the LED via `applyLedState()`, logs readings in Development mode, and classifies faults vs `HW_OK`. |
| 184–225 | `updateHardwareIntegrity()` / `tryPublishIntegrity()` | Requires `CONFIRM_COUNT` (3) consecutive identical classifications before updating `confirmedHwState` and publishing retained to `led/integrity` (throttling failed publish retries to every 5 s). |
| 227–278 | `drainSerialInput()` / `checkSerialReset()` | Drains stale RX bytes on startup and runs a 100% non-blocking `RESET` detector that works with Newline, CR, Both NL & CR, or No line ending in both build modes. |
| 280–358 | `readLineBlocking()` / `readSerialField(...)` | Prints each prompt on its own newline (`Serial.println` + `Serial.flush()`), swallows CRLF/LFCR pairs cleanly, warns if "No line ending" is selected, supports `RESTART` (back to `[1/3]`), and never echoes secrets. |
| 360–420 | `void provisionFromSerial()` | Waits for Enter / `START` (repeating reminders every 4 s and ignoring stray port-open bytes), collects the 3 network fields (`WiFi SSID`, `WiFi Password`, `Broker IP`), and saves them encrypted in NVS. |
| 422–466 | `void setupWiFi()` | Disables plaintext Wi-Fi NVS persistence (`WiFi.persistent(false)`), connects in `WIFI_STA` mode with auto-reconnect, stays responsive to `RESET`, and never prints Wi-Fi credentials. |
| 468–483 | `void syncTime()` | Syncs UTC time via NTP (`pool.ntp.org`, `time.nist.gov`) for TLS certificate validity verification while staying responsive to `RESET`. |
| 485–516 | `logStatus(...)` / `onMqttMessage(...)` | Parses `led/control` commands (`ON`/`1`/`TRUE`, `OFF`/`0`/`FALSE`), updates `ledCommandedOn`, calls `applyLedState()`, and publishes feedback to `led/status`. |
| 518–579 | `void connectMQTT()` | Tears down stale TLS sockets (`tlsClient.stop()`), connects over mTLS via `mqtt.connect(MQTT_CLIENT_ID)` (passwordless — identity comes from `CLIENT_CERT`'s CN), logs mbedTLS error strings in Dev mode or prints `Online.` / `Offline.` in Prod mode, subscribes to `led/control`, publishes `"ESP32 connected"`, and republishes retained `led/integrity`. |
| 581–632 | `void setup()` | Silences ESP-IDF logs in Prod mode, initializes Serial (`115200`), configures GPIO 2/18 and ADC1 on GPIO 35, loads/provisions encrypted NVS, runs 3 boot integrity checks, connects Wi-Fi + NTP, configures **mTLS** (`setCACert(CA_CERT)`, `setCertificate(CLIENT_CERT)`, `setPrivateKey(CLIENT_KEY)`, `setHandshakeTimeout`), configures MQTT, and calls `connectMQTT()`. |
| 634–655 | `void loop()` | Runs non-blocking `checkSerialReset()`, maintains Wi-Fi and mTLS connections, services `mqtt.loop()`, triggers periodic `updateHardwareIntegrity()` every 5 s, and flushes `tryPublishIntegrity()`. |

---

## 5. `mosquitto/mosquitto.conf` — Mutual TLS Broker Config

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1–3 | `# Mosquitto MQTT Broker Configuration ...` | Header comments showing how to launch Mosquitto directly from the `mosquitto/` directory. |
| 6 | `listener 8883` | Opens TCP port `8883` on all interfaces for MQTTS / mTLS connections. |
| 7–9 | `cafile`, `certfile`, `keyfile` | Loads the Root CA (used to verify connecting clients' certificates) plus the broker's server certificate and private key. |
| 10 | `tls_version tlsv1.2` | Enforces TLS 1.2 or higher, disabling insecure legacy SSL/TLS versions. |
| 14 | `require_certificate true` | **Enables Mutual TLS (mTLS):** every connecting client must present a valid certificate signed by `cafile`, or the broker drops the connection during the TLS handshake. |
| 15 | `use_identity_as_username true` | Maps each client certificate's Common Name (`CN`) to its authenticated MQTT username (replaces password-file authentication). |
| 18–19 | `allow_anonymous false` / `acl_file aclfile` | Rejects unauthenticated sessions and enforces per-CN least-privilege topic permissions from `mosquitto/aclfile`. |
| 22 | `log_type all` | Logs TLS handshakes, negotiated ciphers, extracted `u'<CN>'` identities, ACL decisions, and publish/subscribe activity. |

---

## 6. `mosquitto/aclfile` — Per-Certificate-CN Topic ACL

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1–4 | Comments | Explains how `use_identity_as_username true` binds certificate CNs to ACL `user` blocks. |
| 7–10 | `user esp32-led-subscriber` + `topic read/write ...` | Allows the ESP32 (`CN=esp32-led-subscriber`) to read `led/control` and write `led/status` & `led/integrity` only. |
| 13–16 | `user mqttx-controller` + `topic write/read ...` | Allows MQTTX / CLI (`CN=mqttx-controller`) to write `led/control` and read `led/status` & `led/integrity` only. |

---

## 7. `mosquitto/generate_certs.sh` — 4-Certificate mTLS PKI Generator

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1–2 | `#!/usr/bin/env bash` / `set -euo pipefail` | Strict Bash execution mode so any OpenSSL error aborts immediately. |
| 21–27 | Path & CN variables | Resolves `SCRIPT_DIR`, `CERT_DIR`, `CA_HEADER`, `CLIENT_HEADER`, `ESP32_CN="esp32-led-subscriber"`, and `MQTTX_CN="mqttx-controller"`. |
| 29–36 | Argument validation & `mkdir -p` | Requires `<BROKER_LAN_IP>` and creates `mosquitto/certs/`. |
| 38–47 | Step 1: Root CA | Generates 2048-bit RSA `ca.key` and 10-year SHA-256 `ca.crt` with `CA:TRUE`, `keyCertSign`, `cRLSign`, and `subjectKeyIdentifier=hash`. |
| 49–72 | Step 2: Mosquitto Server Cert | Generates `server.key` + `server.crt` with `CA:FALSE`, `extendedKeyUsage=serverAuth`, and SAN (`IP:<BROKER_LAN_IP>`, `IP:127.0.0.1`, `DNS:localhost`). |
| 74–97 | Step 3: ESP32 Client Cert | Generates `esp32.key` + `esp32.crt` (`CN=esp32-led-subscriber`) with `CA:FALSE` and `extendedKeyUsage=clientAuth`. |
| 99–113 | Step 4: MQTTX Client Cert | Generates `mqttx.key` + `mqttx.crt` (`CN=mqttx-controller`) with `CA:FALSE` and `extendedKeyUsage=clientAuth`. |
| 115–130 | Cleanup & `chmod 600` | Removes temporary `.csr`/`.cnf`/`.srl` files and locks all 4 private keys plus `mosquitto/aclfile` to mode `600`. |
| 132–145 | Step 5: Export `MQTT/ca_cert.h` | Writes `CA_CERT[]` raw string literal header for the ESP32 sketch. |
| 147–166 | Step 6: Export `MQTT/client_cert.h` | Writes gitignored `CLIENT_CERT[]` and `CLIENT_KEY[]` header (`chmod 600`) for the ESP32 sketch. |
| 168–171 | Step 7: Chain & Purpose Verification | Runs `openssl verify` checking both CA signature chain and X.509 purpose (`-purpose sslserver` on `server.crt`, `-purpose sslclient` on `esp32.crt` and `mqttx.crt`). |

---

## 8. `MQTT/diagram.json` — Wokwi Circuit Diagram

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1–4 | `"version": 1`, `"author"`, `"editor": "wokwi"` | Wokwi circuit schema metadata for the 3-pin ESP32 sensing hardware. |
| 5–49 | `"parts": [ ... ]` | Declares the ESP32 DevKitC v4 (`esp`), half breadboard (`bb1`), `R1 = 330 Ω` (`r1`), red LED (`led1`), `R2 = 220 Ω` (`r2`), and `R3 = 10 kΩ` (`r3`). |
| 50–66 | `"connections": [ ... ]` | Wires Serial Monitor TX/RX and the exact sensing topology: `GPIO 2` → `R1` → `LED` → `Node S` (`bb1:17t`), `Node S` → `R2` → `GPIO 18`, `Node S` → sensing jumper (`orange`) → `GPIO 35` (`bb1:15b`), and `R3` from `GPIO 35` (`bb1:15b`) to physical `GND` (`esp:GND.1` / `bb1:bn`). |
| 67–68 | `"dependencies": {}` | No external Wokwi custom-chip dependencies required. |
