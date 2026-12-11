# Line-by-Line Code Explanation

This document provides a complete line-by-line explanation of every source, header, configuration, script, and circuit diagram file in this project:

1. `MQTT/nvs_creds.h` — AES-128-CTR encrypted NVS credential storage
2. `MQTT/ca_cert.h` — Embedded Root CA certificate for TLS verification
3. `MQTT/MQTT.ino` — ESP32 Wi-Fi + MQTTS (TLS) subscriber, LED controller, Production/Development modes & GPIO hardware integrity monitor
4. `mosquitto/mosquitto.conf` — Server-side Mosquitto TLS broker configuration
5. `mosquitto/generate_certs.sh` — OpenSSL certificate generation script
6. `MQTT/diagram.json` — Wokwi breadboard circuit diagram for the ESP32 sensing hardware

---

## 1. `MQTT/nvs_creds.h` — Encrypted NVS Credential Storage

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1 | `#pragma once` | Header guard preventing this file from being included more than once during compilation. |
| 3–7 | `#include <Arduino.h>` ... `#include <string.h>` | Includes Arduino core, `Preferences` (NVS), `esp_random()`, mbedTLS AES, and `memchr`/`memcpy`. |
| 9–15 | `struct Credentials { ... };` | Groups all Wi-Fi and MQTT settings (`wifiSsid`, `wifiPass`, `mqttHost`, `mqttUser`, `mqttPass`) in RAM. |
| 17–19 | `namespace NvsCreds { ... NVS_NAMESPACE = "creds";` | Wraps all NVS helpers inside `NvsCreds` using the `"creds"` partition namespace. |
| 21–30 | `inline bool isPrintableAscii(const String& value)` | Rejects any corrupted or non-printable binary bytes (`< 0x20` or `> 0x7E`) so garbled NVS data triggers re-provisioning cleanly. |
| 32–42 | `inline void deriveDeviceKey(uint8_t key[16])` | Derives a 16-byte AES-128 key unique to this physical ESP32 by XORing a constant salt (`"LED_MQTT_NVS_V2!"`) with the chip's 64-bit eFuse MAC. |
| 44–59 | `inline void aesCtrCrypt(...)` | Symmetric AES-128-CTR encryption/decryption helper via `mbedtls_aes_crypt_ctr`. |
| 61–83 | `inline bool putEncrypted(...)` | Generates a random 16-byte IV (`esp_random()`), encrypts `value` into `[IV | ciphertext]`, stores it in NVS, and returns whether all bytes were written. Removes the key if empty. |
| 85–113 | `inline String getDecrypted(...)` | Checks `prefs.isKey(keyName)` first (avoiding ESP-IDF `NOT_FOUND` log spam), verifies exact read length and absence of embedded NUL bytes, and decrypts `[IV | ciphertext]` back to a `String`. |
| 115–138 | `inline bool load(Credentials& creds)` | Opens `"creds"` cleanly without `NOT_FOUND` log noise, decrypts all 5 fields, and verifies required fields (`wifiSsid`, `mqttHost`, `mqttUser`, `mqttPass`) are non-empty and all fields are printable ASCII. |
| 140–152 | `inline bool save(const Credentials& creds)` | Encrypts and persists all 5 fields into NVS, returning `true` only if every write succeeded. |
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

## 3. `MQTT/MQTT.ino` — ESP32 MQTTS Subscriber, LED Controller & GPIO Integrity Monitor

### Hardware Circuit & `suggested_circuit.png` Reference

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

- **Starting resistor values (standard red LED, `Vf ≈ 1.8–2.1 V`):** `R1 = 330 Ω` (current limiting), `R2 = 220 Ω` (current sensing), `R3 = 10 kΩ` (external pull-down between `GPIO 35` and `GND` on the ESP32 side of the sensing jumper). `GPIO 18` is an open-drain virtual GND and is **not** connected directly to physical `GND`.
- **Supporting reference (`suggested_circuit.png`, referenced as `suggest_circuit.png`):** Matches this exact topology and resistor set. Note visually in `suggested_circuit.png` that the horizontal wire from `GPIO 18` crosses over the `R3` resistor rectangle without a junction dot—no connection is intended there; the non-crossing diagram above avoids that visual overlap.
- **Key limitations:** Open faults on `GPIO 2`, `GPIO 35` (jumper), `R1`, a removed/reversed LED, or `Node S` shorted to `GND` are electrically indistinguishable (`~0 V` at `GPIO 35`) and are reported as suspected causes. Physical `GND`/`R3` disconnection is not guaranteed via parasitic capacitance and is reported only as a suspected fault. Total 4-step probe time is `~2.5 ms` (`300 µs` settle + `4 × 50 µs` sample spacing per step, ~0.5 ms ON sink pulse), and thresholds (`THRESH_*_MV`) should be experimentally calibrated if LED color or resistor values change. See [`README.md`](README.md#hardware-verification-procedure) for the full bench verification procedure.

### Line-by-Line Walkthrough

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1–7 | `#include <WiFi.h>` ... `#include "ca_cert.h"` | Includes ESP32 Wi-Fi, `WiFiClientSecure` (TLS), `PubSubClient` (MQTT), `<time.h>` (NTP), `<esp_log.h>` (log suppression in Production mode), `nvs_creds.h`, and `ca_cert.h`. |
| 9–12 | `#ifndef PRODUCTION_MODE` ... `#define PRODUCTION_MODE 0` ... `#endif` | Selects the compilation mode (`1` = Production, `0` = Development). Wrapping in `#ifndef` also allows CLI overrides (`-DPRODUCTION_MODE=1`). |
| 14–22 | `#if PRODUCTION_MODE` ... `#define DEV_PRINT(...)` ... `#endif` | Defines safe `do {} while (0)` no-op macros in Production mode and `Serial.print` / `println` / `printf` in Development mode. |
| 24–32 | `constexpr ... MQTT_PORT / BUFFER_SIZE / TIMEOUT / TOPICS` | Configures MQTTS port `8883`, 512-byte MQTT packet buffer, 15 s socket/TLS timeouts, client ID, `led/control`, `led/status`, and `led/integrity`. |
| 34–37 | `constexpr int LED_PIN = 2; VGND_PIN = 18; SENSE_PIN = 35;` | Assigns GPIO 2 as LED drive output, GPIO 18 as open-drain virtual GND, and GPIO 35 (`ADC1_CH7`) as the sensing input (works concurrently with Wi-Fi). |
| 39–42 | `constexpr float R1_OHMS = 330.0f; R2_OHMS = 220.0f; R3_OHMS = 10000.0f;` | Configurable starting resistor values for a standard red LED (`R2_OHMS` is also used in Development mode to estimate LED current in mA). |
| 44–50 | `constexpr ... ADC_SAMPLES / ADC_SETTLE_US / ADC_SAMPLE_DELAY_US / CONFIRM_COUNT / INTERVALS` | Configures `4` averaged ADC samples, `300 µs` settling per step, `50 µs` inter-sample delay (~2.5 ms total 4-step probe, ~0.5 ms ON sink pulse to minimize visible LED flash), `3` consecutive readings to confirm fault/recovery, `5 s` periodic runtime check interval, and `5 s` retry throttle after a failed MQTT publish. |
| 52–58 | `constexpr int THRESH_*_MV` | Configurable millivolt thresholds for idle-low max (`150 mV`), normal sink window (`250–950 mV`), float minimum (`1000 mV`), sink-to-float rise (`250 mV`), and near-rail short detection (`2500 mV`). |
| 60–70 | `enum HardwareState { ... };` | Enumerates confirmed hardware integrity states: unknown, healthy, open circuit/LED removed, virtual GND open, suspected short, virtual GND stuck low, unexpected voltage when LOW, suspected GND/pull-down fault, and unexpected electrical response. |
| 72–83 | Globals (`creds`, `tlsClient`, `mqtt`, `ledCommandedOn`, integrity state) | Global credential struct, TLS/MQTT clients, commanded LED state, confirmation counters, and non-blocking `millis()` timestamps. |
| 85–89 | `void applyLedState()` | Drives `GPIO 18` `LOW` (sinking virtual GND) and restores `GPIO 2` to `ledCommandedOn`. |
| 91–113 | `const char* hardwareStateMessage(HardwareState state)` | Maps each `HardwareState` to a concise MQTT payload naming suspected pins/components whenever faults are electrically indistinguishable. |
| 115–131 | `readSenseMilliVolts()` / `probeStateMilliVolts(...)` | Drives `(GPIO 2, GPIO 18)`, waits `300 µs`, and averages `4` calibrated `analogReadMilliVolts(SENSE_PIN)` readings. |
| 133–177 | `HardwareState measureHardwareState()` | Measures `vOffSink`, `vOnSink`, `vOnFloat`, and `vOffFloat`, restores the commanded LED state via `applyLedState()`, logs readings in Development mode, and classifies faults vs `HW_OK`. |
| 179–220 | `updateHardwareIntegrity()` / `tryPublishIntegrity()` | Requires `CONFIRM_COUNT` (3) consecutive identical classifications before updating `confirmedHwState` and publishing retained to `led/integrity` (throttling failed publish retries to every 5 s). |
| 222–273 | `drainSerialInput()` / `checkSerialReset()` | Drains stale RX bytes on startup and runs a 100% non-blocking `RESET` detector that works with Newline, CR, Both NL & CR, or even No line ending in both build modes. |
| 275–353 | `readLineBlocking()` / `readSerialField(...)` | Prints each prompt on its own newline (`Serial.println` + `Serial.flush()` for Arduino IDE 2.x compatibility), handles `\n`, `\r`, and `\r\n` cleanly without leaking paired bytes into the next prompt, ignores control noise, warns if "No line ending" is selected, supports typing `RESTART`, and never echoes credentials. |
| 355–417 | `void provisionFromSerial()` | Waits for the user to press Enter / send `START` (repeating the readiness banner every 4 s, ignoring stray non-printable port-open bytes, and falling back after 1.5 s if printable text was sent with "No line ending"), collects all 5 credentials (with `RESTART` support and no secret echoing), and saves them encrypted in NVS. |
| 419–463 | `void setupWiFi()` | Disables plaintext Wi-Fi NVS persistence (`WiFi.persistent(false)`), connects in `WIFI_STA` mode with auto-reconnect and periodic retries (every 30 ticks / ~15 s), stays responsive to `RESET`, prints `Offline. Type RESET to reconfigure.` in Production mode after 60 ticks, and never prints Wi-Fi SSID or password in either mode. |
| 465–480 | `void syncTime()` | Syncs UTC time via NTP (`pool.ntp.org`, `time.nist.gov`) for TLS certificate validity verification while staying responsive to `RESET`. |
| 482–513 | `logStatus(...)` / `onMqttMessage(...)` | Parses `led/control` commands (`ON`/`1`/`TRUE`, `OFF`/`0`/`FALSE`), updates `ledCommandedOn`, calls `applyLedState()`, and publishes feedback to `led/status` (Serial logs Development-only). |
| 515–577 | `void connectMQTT()` | Tears down stale TLS sockets (`tlsClient.stop()`), connects over TLS (`8883`), logs both `mqtt.state()` and `tlsClient.lastError(...)` on failure in Development mode (or prints `Online.` / non-sensitive `Offline. Type RESET to reconfigure.` after 5 failures in Production mode), subscribes to `led/control`, publishes `"ESP32 connected"`, and republishes retained `led/integrity`. |
| 579–626 | `void setup()` | Silences ESP-IDF logs in Production mode, initializes Serial (`115200` with 1 s settle delay), configures GPIO 2/18 and ADC1 on GPIO 35 cleanly (without `periman` GPIO conflict), loads or provisions encrypted NVS credentials, runs the 3 initial boot integrity checks (`delay(20)` apart), connects Wi-Fi + NTP, configures TLS/MQTT buffers and timeouts, and calls `connectMQTT()`. |
| 628–649 | `void loop()` | Runs non-blocking `checkSerialReset()`, maintains Wi-Fi and MQTTS connections, services `mqtt.loop()`, triggers periodic `updateHardwareIntegrity()` every 5 s, and flushes `tryPublishIntegrity()`. |

---

## 4. `mosquitto/mosquitto.conf` — Server-Side Mosquitto Broker Config

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1–3 | `# Mosquitto MQTT Broker Configuration ...` | Header comments showing how to launch Mosquitto directly from the `mosquitto/` directory. |
| 5 | `# Encrypted MQTT over TLS (port 8883) ...` | Section comment for the TLS listener. |
| 6 | `listener 8883` | Opens TCP port `8883` on all interfaces so both the ESP32 (over Wi-Fi LAN) and MQTTX (locally) can connect over TLS. |
| 7 | `cafile certs/ca.crt` | Points Mosquitto to the Root CA certificate generated by `generate_certs.sh`. |
| 8 | `certfile certs/server.crt` | Points Mosquitto to the server certificate presented to clients during the TLS handshake. |
| 9 | `keyfile certs/server.key` | Points Mosquitto to the server's private key (kept private on the broker host). |
| 10 | `tls_version tlsv1.2` | Enforces TLS 1.2 or higher, disabling insecure legacy SSL/TLS versions. |
| 11 | `require_certificate false` | Enables server-side TLS (clients verify Mosquitto, while clients authenticate using username/password instead of client certificates). |
| 13 | `# Require username/password authentication ...` | Section comment for access control. |
| 14 | `allow_anonymous false` | Rejects any client that tries to connect without a valid username and password. |
| 15 | `password_file passwd` | Path to the hashed password file created with `mosquitto_passwd`. |
| 17 | `# Print connection, auth, and publish/subscribe activity ...` | Section comment for logging. |
| 18 | `log_type all` | Logs connections, TLS errors, auth results, subscriptions, and publishes for straightforward debugging. |

---

## 5. `mosquitto/generate_certs.sh` — TLS Certificate Generator Script

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1 | `#!/usr/bin/env bash` | Uses the system's `bash` interpreter via `env`. |
| 2 | `set -euo pipefail` | Strict shell mode: exits immediately on any command failure (`-e`), unset variable (`-u`), or pipeline error (`-o pipefail`). |
| 4–11 | `# Generates a self-signed CA ...` | Usage documentation explaining how to pass the broker host's LAN IP address. |
| 13 | `SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"` | Resolves the absolute path of the `mosquitto/` directory regardless of where the script is invoked from. |
| 14 | `CERT_DIR="$SCRIPT_DIR/certs"` | Sets the output directory (`mosquitto/certs/`) for generated keys and certificates. |
| 15 | `CA_HEADER="$SCRIPT_DIR/../MQTT/ca_cert.h"` | Sets the path to the ESP32 sketch header that will receive the Root CA certificate. |
| 17 | `BROKER_IP="${1:-}"` | Reads the first CLI argument (the broker host's LAN IP), defaulting to empty if omitted. |
| 18–22 | `if [[ -z "$BROKER_IP" ]]; then ... exit 1; fi` | Prints usage instructions and exits with status `1` if no IP address was provided. |
| 24 | `mkdir -p "$CERT_DIR"` | Creates `mosquitto/certs/` if it does not already exist. |
| 26 | `echo "==> 1. Generating Root CA key and certificate..."` | Prints step 1 status message. |
| 27 | `openssl genrsa -out "$CERT_DIR/ca.key" 2048` | Generates a 2048-bit RSA private key for the self-signed Certificate Authority (CA). |
| 28–34 | `openssl req -x509 -new -nodes -key ... -addext ... -out "$CERT_DIR/ca.crt"` | Creates a 10-year (`3650` days) SHA-256 self-signed Root CA certificate with `CA:TRUE` and `keyCertSign` extensions required by modern TLS/mbedTLS clients. |
| 36 | `echo "==> 2. Generating Mosquitto server key and CSR ..."` | Prints step 2 status message. |
| 37 | `openssl genrsa -out "$CERT_DIR/server.key" 2048` | Generates a 2048-bit RSA private key for the Mosquitto broker. |
| 38–41 | `openssl req -new -key ... -subj "/CN=$BROKER_IP" -out "$CERT_DIR/server.csr"` | Creates a Certificate Signing Request (CSR) with Common Name set to the broker host's LAN IP. |
| 43 | `echo "==> 3. Signing server certificate with SAN ..."` | Prints step 3 status message. |
| 44–49 | `cat > "$CERT_DIR/san.cnf" <<EOF ... EOF` | Writes an X.509 v3 extension file marking this as a TLS server certificate (`CA:FALSE`, `serverAuth`) valid for the broker host's LAN IP, `127.0.0.1`, and `localhost` via `subjectAltName`. |
| 51–58 | `openssl x509 -req -in ... -CA ... -extfile "$CERT_DIR/san.cnf"` | Signs the Mosquitto server CSR with the Root CA to produce `server.crt` (valid 10 years). |
| 60 | `rm -f "$CERT_DIR/server.csr" "$CERT_DIR/san.cnf" "$CERT_DIR/ca.srl"` | Removes temporary CSR, extension config, and serial files after signing. |
| 61 | `chmod 600 "$CERT_DIR/ca.key" "$CERT_DIR/server.key"` | Restricts private key file permissions so only the owning user can read/write them. |
| 63 | `echo "==> 4. Exporting CA certificate to $CA_HEADER..."` | Prints step 4 status message. |
| 64–76 | `{ cat <<'EOF' ... cat "$CERT_DIR/ca.crt" ... } > "$CA_HEADER"` | Automatically writes `MQTT/ca_cert.h` containing `ca.crt` wrapped in a C++ raw string literal (`static const char CA_CERT[]`). |
| 78 | `echo "==> 5. Verifying certificate chain..."` | Prints step 5 status message. |
| 79 | `openssl verify -CAfile "$CERT_DIR/ca.crt" "$CERT_DIR/server.crt"` | Verifies that `server.crt` chains cleanly to `ca.crt` (should print `OK`). |
| 81–86 | `echo ...` | Prints a summary listing where each generated file is used. |

---

## 6. `MQTT/diagram.json` — Wokwi Circuit Diagram

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1–4 | `"version": 1`, `"author"`, `"editor": "wokwi"` | Wokwi circuit schema metadata for ESP32 LED Control v2.1. |
| 5–49 | `"parts": [ ... ]` | Declares the ESP32 DevKitC v4 (`esp`), half breadboard (`bb1`), `R1 = 330 Ω` (`r1`), red LED (`led1`), `R2 = 220 Ω` (`r2`), and `R3 = 10 kΩ` (`r3`). |
| 50–66 | `"connections": [ ... ]` | Wires Serial Monitor TX/RX and the exact sensing topology: `GPIO 2` → `R1` → `LED` → `Node S` (`bb1:17t`), `Node S` → `R2` → `GPIO 18`, `Node S` → sensing jumper (`orange`) → `GPIO 35` (`bb1:15b`), and `R3` from `GPIO 35` (`bb1:15b`) to physical `GND` (`esp:GND.1` / `bb1:bn`). |
| 67–68 | `"dependencies": {}` | No external Wokwi custom-chip dependencies required. |
