# Line-by-Line Code Explanation

This document provides a complete line-by-line explanation of every source, header, configuration, and script file in this project:

1. `MQTT/nvs_creds.h` — AES-128-CTR encrypted NVS credential storage
2. `MQTT/ca_cert.h` — Embedded Root CA certificate for TLS verification
3. `MQTT/MQTT.ino` — ESP32 Wi-Fi + MQTTS (TLS) subscriber + LED controller
4. `mosquitto/mosquitto.conf` — Server-side Mosquitto TLS broker configuration
5. `mosquitto/generate_certs.sh` — OpenSSL certificate generation script

---

## 1. `MQTT/nvs_creds.h` — Encrypted NVS Credential Storage

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1 | `#pragma once` | Header guard preventing this file from being included more than once during compilation. |
| 3 | `#include <Arduino.h>` | Includes core Arduino types and utilities (`String`, `uint8_t`, `ESP`). |
| 4 | `#include <Preferences.h>` | Includes the ESP32 Arduino wrapper around Non-Volatile Storage (NVS) for persisting key-value pairs in flash memory. |
| 5 | `#include <esp_system.h>` | Exposes `esp_random()`, the ESP32 hardware True Random Number Generator (TRNG). |
| 6 | `#include <mbedtls/aes.h>` | Includes ESP32's built-in mbedTLS AES library used for AES-128-CTR encryption and decryption. |
| 8 | `struct Credentials {` | Starts defining a struct to group all Wi-Fi and MQTT settings in RAM. |
| 9 | `  String wifiSsid;` | Holds the Wi-Fi network name (SSID). |
| 10 | `  String wifiPass;` | Holds the Wi-Fi password. |
| 11 | `  String mqttHost;` | Holds the laptop's LAN IP address where Mosquitto is running. |
| 12 | `  String mqttUser;` | Holds the Mosquitto broker username. |
| 13 | `  String mqttPass;` | Holds the Mosquitto broker password. |
| 14 | `};` | Closes the `Credentials` struct definition. |
| 16 | `namespace NvsCreds {` | Wraps all NVS helper functions inside `NvsCreds` to avoid global name collisions. |
| 18 | `constexpr const char* NVS_NAMESPACE = "creds";` | Names the NVS partition namespace (`"creds"`) where encrypted credential blobs are stored. |
| 20 | `// Derives a 16-byte AES-128 key ...` | Comment describing the chip-bound key derivation helper. |
| 21 | `inline void deriveDeviceKey(uint8_t key[16]) {` | Declares an inline function that fills a 16-byte AES-128 key unique to this physical ESP32 chip. |
| 22–25 | `  const uint8_t salt[16] = { ... };` | Defines a 16-byte constant salt (`"LED_MQTT_NVS_V2!"` in ASCII hex) mixed with the chip's MAC address. |
| 26 | `  uint64_t mac = ESP.getEfuseMac();` | Reads the factory-burned 64-bit unique eFuse MAC address from the ESP32 silicon. |
| 27 | `  for (int i = 0; i < 16; i++) {` | Iterates over each of the 16 key bytes. |
| 28 | `    key[i] = salt[i] ^ (uint8_t)((mac >> ((i % 8) * 8)) & 0xFF);` | XORs each byte of `salt` with a byte from `mac` (repeating every 8 bytes) to build a 128-bit device-specific key. |
| 29–30 | `  }` / `}` | Closes the loop and `deriveDeviceKey`. |
| 32 | `// AES-128-CTR encrypt/decrypt helper ...` | Comment noting that Counter (CTR) mode uses the same transformation for both encryption and decryption. |
| 33 | `inline void aesCtrCrypt(const uint8_t iv[16], const uint8_t* in, uint8_t* out, size_t len) {` | Encrypts or decrypts `len` bytes from `in` into `out` using the 16-byte initialization vector `iv`. |
| 34 | `  uint8_t key[16];` | Stack buffer to hold the 128-bit derived AES key. |
| 35 | `  uint8_t nonce[16];` | Mutable copy of the 16-byte IV/counter (incremented internally by mbedTLS during CTR operation). |
| 36 | `  uint8_t streamBlock[16] = {0};` | Zero-initialized 16-byte keystream scratch block required by `mbedtls_aes_crypt_ctr`. |
| 37 | `  size_t ncOff = 0;` | Starting byte offset inside `streamBlock`. |
| 39 | `  deriveDeviceKey(key);` | Populates `key` with the board-specific 16-byte AES key. |
| 40 | `  memcpy(nonce, iv, 16);` | Copies `iv` into `nonce` so the caller's IV buffer remains untouched. |
| 42 | `  mbedtls_aes_context ctx;` | Declares the mbedTLS AES context object. |
| 43 | `  mbedtls_aes_init(&ctx);` | Initializes the AES context. |
| 44 | `  mbedtls_aes_setkey_enc(&ctx, key, 128);` | Loads the 128-bit encryption key schedule (CTR mode always uses encryption schedule for both directions). |
| 45 | `  mbedtls_aes_crypt_ctr(&ctx, len, &ncOff, nonce, streamBlock, in, out);` | Runs AES-128-CTR across `len` bytes, writing the result to `out`. |
| 46 | `  mbedtls_aes_free(&ctx);` | Releases and zeroes out the AES context. |
| 47 | `}` | Ends `aesCtrCrypt`. |
| 49 | `// Encrypts a string with a fresh random 16-byte IV ...` | Comment explaining the `[IV | ciphertext]` storage format. |
| 50 | `inline void putEncrypted(Preferences& prefs, const char* keyName, const String& value) {` | Encrypts `value` and writes it into NVS under `keyName`. |
| 51 | `  if (value.length() == 0) {` | Checks whether the input string is empty (e.g., an open Wi-Fi network with no password). |
| 52 | `    prefs.remove(keyName);` | Removes any old entry for `keyName` from NVS so stale data is not left behind. |
| 53 | `    return;` | Exits early because there is nothing to encrypt. |
| 54 | `  }` | Closes the empty-value guard. |
| 56 | `  size_t len = value.length();` | Stores the plaintext byte length. |
| 57 | `  uint8_t* buf = new uint8_t[16 + len];` | Allocates a buffer holding the 16-byte random IV followed by `len` bytes of ciphertext. |
| 59 | `  // Fill 16-byte IV using ESP32 hardware TRNG` | Comment explaining random IV generation. |
| 60 | `  for (int i = 0; i < 16; i += 4) {` | Loops 4 times (4 bytes per iteration) to fill 16 bytes. |
| 61 | `    uint32_t r = esp_random();` | Pulls 4 random bytes from the ESP32 hardware RNG. |
| 62 | `    memcpy(buf + i, &r, 4);` | Copies those 4 bytes into `buf[0..15]`. |
| 63 | `  }` | Closes the IV generation loop. |
| 65 | `  aesCtrCrypt(buf, reinterpret_cast<const uint8_t*>(value.c_str()), buf + 16, len);` | Encrypts `value` using `buf[0..15]` as IV and writes ciphertext to `buf[16 .. 16+len-1]`. |
| 66 | `  prefs.putBytes(keyName, buf, 16 + len);` | Writes the `[IV | ciphertext]` byte array into NVS under `keyName`. |
| 67 | `  delete[] buf;` | Frees the allocated buffer to avoid heap leaks. |
| 68 | `}` | Ends `putEncrypted`. |
| 70 | `// Reads [IV | ciphertext] from NVS ...` | Comment describing decryption on read. |
| 71 | `inline String getDecrypted(Preferences& prefs, const char* keyName) {` | Reads and decrypts the blob stored at `keyName`, returning it as a `String`. |
| 72 | `  size_t totalLen = prefs.getBytesLength(keyName);` | Queries the stored byte count (`0` if the key is missing). |
| 73 | `  if (totalLen <= 16) {` | Ensures the blob exists and contains at least 1 byte of ciphertext after the 16-byte IV. |
| 74 | `    return "";` | Returns an empty string if missing or malformed. |
| 75 | `  }` | Closes the length check. |
| 77 | `  size_t dataLen = totalLen - 16;` | Calculates ciphertext/plaintext length by subtracting the 16-byte IV header. |
| 78 | `  uint8_t* buf = new uint8_t[totalLen];` | Allocates a buffer for reading `[IV | ciphertext]` from NVS. |
| 79 | `  uint8_t* plain = new uint8_t[dataLen + 1];` | Allocates a buffer for the decrypted text plus 1 byte for the null terminator `'\0'`. |
| 81 | `  prefs.getBytes(keyName, buf, totalLen);` | Copies the stored blob from NVS into `buf`. |
| 82 | `  aesCtrCrypt(buf, buf + 16, plain, dataLen);` | Decrypts `buf + 16` with IV `buf[0..15]` into `plain`. |
| 83 | `  plain[dataLen] = '\0';` | Null-terminates the decrypted buffer so it is a valid C string. |
| 85 | `  String result(reinterpret_cast<char*>(plain));` | Converts the null-terminated plaintext into an Arduino `String`. |
| 86 | `  delete[] buf;` | Frees the ciphertext buffer. |
| 87 | `  delete[] plain;` | Frees the plaintext buffer. |
| 88 | `  return result;` | Returns the decrypted value. |
| 89 | `}` | Ends `getDecrypted`. |
| 91 | `inline bool load(Credentials& creds) {` | Loads and decrypts all saved credentials into `creds`; returns `true` if valid credentials exist. |
| 92 | `  Preferences prefs;` | Creates an NVS `Preferences` handle. |
| 93 | `  if (!prefs.begin(NVS_NAMESPACE, true)) {` | Opens `"creds"` in read-only mode (`true`). Fails on first boot before the namespace exists. |
| 94 | `    return false;` | Tells the caller to trigger first-time provisioning. |
| 95 | `  }` | Closes the `begin` check. |
| 96 | `  creds.wifiSsid = getDecrypted(prefs, "ssid");` | Decrypts and loads the Wi-Fi SSID. |
| 97 | `  creds.wifiPass = getDecrypted(prefs, "pass");` | Decrypts and loads the Wi-Fi password. |
| 98 | `  creds.mqttHost = getDecrypted(prefs, "mhost");` | Decrypts and loads the Mosquitto broker IP address. |
| 99 | `  creds.mqttUser = getDecrypted(prefs, "muser");` | Decrypts and loads the MQTT username. |
| 100 | `  creds.mqttPass = getDecrypted(prefs, "mpass");` | Decrypts and loads the MQTT password. |
| 101 | `  prefs.end();` | Closes the NVS namespace handle. |
| 102 | `  return creds.wifiSsid.length() > 0 && creds.mqttHost.length() > 0;` | Confirms both required settings (Wi-Fi SSID and broker IP) were present; otherwise triggers setup. |
| 103 | `}` | Ends `load`. |
| 105 | `inline void save(const Credentials& creds) {` | Encrypts and stores all five fields in NVS. |
| 106 | `  Preferences prefs;` | Creates an NVS `Preferences` handle. |
| 107 | `  prefs.begin(NVS_NAMESPACE, false);` | Opens `"creds"` in read-write mode (`false`), creating it if needed. |
| 108 | `  putEncrypted(prefs, "ssid", creds.wifiSsid);` | Encrypts and stores Wi-Fi SSID. |
| 109 | `  putEncrypted(prefs, "pass", creds.wifiPass);` | Encrypts and stores Wi-Fi password. |
| 110 | `  putEncrypted(prefs, "mhost", creds.mqttHost);` | Encrypts and stores Mosquitto broker IP. |
| 111 | `  putEncrypted(prefs, "muser", creds.mqttUser);` | Encrypts and stores MQTT username. |
| 112 | `  putEncrypted(prefs, "mpass", creds.mqttPass);` | Encrypts and stores MQTT password. |
| 113 | `  prefs.end();` | Closes the NVS namespace handle. |
| 114 | `}` | Ends `save`. |
| 116 | `inline void clear() {` | Wipes all stored credentials from NVS. |
| 117 | `  Preferences prefs;` | Creates an NVS `Preferences` handle. |
| 118 | `  prefs.begin(NVS_NAMESPACE, false);` | Opens `"creds"` in read-write mode. |
| 119 | `  prefs.clear();` | Erases every key in the `"creds"` namespace. |
| 120 | `  prefs.end();` | Closes the NVS namespace handle. |
| 121 | `}` | Ends `clear`. |
| 123 | `}  // namespace NvsCreds` | Closes the `NvsCreds` namespace. |

---

## 2. `MQTT/ca_cert.h` — Root CA Certificate Header

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1 | `#pragma once` | Ensures the header is included at most once per compilation unit. |
| 3–4 | `// Root CA certificate ...` | Comments noting that `mosquitto/generate_certs.sh` automatically populates this file. |
| 5 | `static const char CA_CERT[] = R"EOF(` | Starts a C++ raw string literal (`R"EOF(...)EOF"`) so multi-line PEM text can be embedded cleanly without escaping newlines. |
| 6–8 | `-----BEGIN CERTIFICATE-----` ... `-----END CERTIFICATE-----` | Placeholder PEM block replaced with your real Root CA certificate (`ca.crt`) when you run `generate_certs.sh`. |
| 9 | `)EOF";` | Closes the raw string literal and terminates the `CA_CERT` declaration. |

---

## 3. `MQTT/MQTT.ino` — ESP32 MQTTS Subscriber & LED Controller

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1 | `#include <WiFi.h>` | Includes the ESP32 Wi-Fi library for connecting to your router in Station (`WIFI_STA`) mode. |
| 2 | `#include <WiFiClientSecure.h>` | Includes the ESP32 TLS/SSL TCP client (backed by mbedTLS) for encrypted MQTT connections. |
| 3 | `#include <PubSubClient.h>` | Includes the lightweight Arduino MQTT client library (`PubSubClient`). |
| 4 | `#include <time.h>` | Includes standard C time functions (`time()`, `configTime()`) used to sync UTC time for TLS certificate date verification. |
| 5 | `#include "nvs_creds.h"` | Includes our local AES-128-CTR encrypted NVS helper header. |
| 6 | `#include "ca_cert.h"` | Includes our Root CA certificate (`CA_CERT`) used to authenticate the laptop's Mosquitto server. |
| 8 | `// MQTT over TLS (MQTTS) configuration ...` | Section comment for MQTT constants. |
| 9 | `constexpr uint16_t MQTT_PORT = 8883;` | Sets the standard encrypted MQTT over TLS (MQTTS) port `8883`. |
| 10 | `constexpr const char* MQTT_CLIENT_ID = "esp32-led-subscriber";` | Unique client ID sent by the ESP32 when connecting to Mosquitto. |
| 11 | `constexpr const char* MQTT_CONTROL_TOPIC = "led/control";` | Topic the ESP32 subscribes to for LED commands (`ON`/`OFF`), matching `sys_architerture.png`. |
| 12 | `constexpr const char* MQTT_STATUS_TOPIC = "led/status";` | Topic where the ESP32 publishes status feedback back to MQTTX/subscribers. |
| 14 | `// Hardware pin for the LED ...` | Comment describing the LED GPIO pin. |
| 15 | `constexpr int LED_PIN = 2;` | Uses GPIO 2 (the onboard LED on most ESP32 DevKit boards). |
| 17 | `Credentials creds;` | Global struct holding decrypted Wi-Fi and Mosquitto credentials loaded from NVS. |
| 18 | `WiFiClientSecure tlsClient;` | Global TLS-encrypted TCP socket client used as the transport layer for MQTT. |
| 19 | `PubSubClient mqtt(tlsClient);` | Global MQTT client bound to `tlsClient`, so all MQTT packets travel encrypted over TLS. |
| 21 | `// Checks if the user typed RESET ...` | Comment explaining the runtime credential reset helper. |
| 22 | `void checkSerialReset() {` | Non-blocking helper that checks Serial input for the `RESET` command. |
| 23–25 | `  if (!Serial.available()) { return; }` | Returns immediately if no bytes are waiting on the Serial port. |
| 26 | `  String cmd = Serial.readStringUntil('\n');` | Reads the incoming line up to the newline character. |
| 27 | `  cmd.trim();` | Removes whitespace and carriage returns (`\r`). |
| 28 | `  if (cmd.equalsIgnoreCase("RESET")) {` | Checks if the user typed `RESET` (case-insensitive). |
| 29 | `    Serial.println("Clearing NVS credentials and restarting...");` | Prints confirmation before wiping credentials. |
| 30 | `    NvsCreds::clear();` | Erases all encrypted credentials from NVS flash. |
| 31 | `    delay(500);` | Brief delay so the Serial message finishes transmitting before reboot. |
| 32 | `    ESP.restart();` | Reboots the ESP32 so it enters first-time Serial setup on next boot. |
| 33–34 | `  }` / `}` | Closes the `if` block and `checkSerialReset`. |
| 36 | `// Reads a single line from the Serial Monitor ...` | Comment describing interactive Serial input helper. |
| 37 | `String readSerialLine(const char* prompt, bool allowEmpty = false) {` | Prints `prompt` and waits until the user enters a newline-terminated value. |
| 38 | `  while (true) {` | Loops until valid input is received. |
| 39 | `    Serial.print(prompt);` | Displays the prompt label (e.g., `"WiFi SSID: "`). |
| 40–42 | `    while (!Serial.available()) { delay(10); }` | Waits idly (yielding to ESP32 background tasks) until input arrives. |
| 43 | `    String line = Serial.readStringUntil('\n');` | Reads the entered line up to `\n`. |
| 44 | `    line.trim();` | Strips leading/trailing whitespace and `\r`. |
| 45 | `    Serial.println(line.length() > 0 ? "[received]" : "[empty]");` | Prints `[received]` instead of echoing the raw value so passwords stay hidden in Serial logs. |
| 46–48 | `    if (allowEmpty \|\| line.length() > 0) { return line; }` | Returns the string if non-empty or if empty input is explicitly permitted. |
| 49 | `    Serial.println("Value cannot be empty. Please try again.");` | Re-prompts when a required field is left blank. |
| 50–51 | `  }` / `}` | Closes the loop and `readSerialLine`. |
| 53 | `// Prompts for credentials on first boot ...` | Comment describing first-boot provisioning. |
| 54 | `void provisionFromSerial() {` | Guides the user through entering Wi-Fi and Mosquitto credentials via Serial Monitor. |
| 55–56 | `  Serial.println(...);` | Prints setup banner and reminds the user to enable `Newline` line endings. |
| 58 | `  creds.wifiSsid = readSerialLine("WiFi SSID: ");` | Prompts for the required Wi-Fi SSID. |
| 59 | `  creds.wifiPass = readSerialLine("WiFi Password: ", true);` | Prompts for the Wi-Fi password (empty allowed for open networks). |
| 60 | `  creds.mqttHost = readSerialLine("Mosquitto Broker IP (Laptop LAN IP): ");` | Prompts for your Arch Linux laptop's LAN IP address. |
| 61 | `  creds.mqttUser = readSerialLine("MQTT Username: ");` | Prompts for the Mosquitto username created with `mosquitto_passwd`. |
| 62 | `  creds.mqttPass = readSerialLine("MQTT Password: ");` | Prompts for the Mosquitto password. |
| 64 | `  NvsCreds::save(creds);` | Encrypts all five values using AES-128-CTR and saves them to NVS flash. |
| 65 | `  Serial.println("Credentials encrypted and saved to NVS!\n");` | Confirms encrypted save completed. |
| 66 | `}` | Ends `provisionFromSerial`. |
| 68 | `// Connects the ESP32 to the Wi-Fi router ...` | Comment describing Wi-Fi setup. |
| 69 | `void setupWiFi() {` | Connects the ESP32 to your router in Station mode. |
| 70–71 | `  Serial.print("Connecting to WiFi: "); Serial.println(creds.wifiSsid);` | Logs the target Wi-Fi SSID. |
| 73 | `  WiFi.mode(WIFI_STA);` | Sets Wi-Fi radio to Station (client) mode. |
| 74 | `  WiFi.begin(creds.wifiSsid.c_str(), creds.wifiPass.c_str());` | Starts connecting using the decrypted SSID and password from NVS. |
| 76 | `  int attempts = 0;` | Counts 500 ms connection poll cycles. |
| 77 | `  while (WiFi.status() != WL_CONNECTED) {` | Waits until the ESP32 associates with Wi-Fi and gets an IP address. |
| 78–79 | `    delay(500); Serial.print(".");` | Pauses 500 ms and prints a progress dot. |
| 80–82 | `    if (++attempts == 30) { Serial.println(...); }` | After 15 seconds, reminds the user they can type `RESET` if the Wi-Fi credentials were mistyped. |
| 83 | `    checkSerialReset();` | Allows typing `RESET` even while stuck trying to join Wi-Fi. |
| 84 | `  }` | Closes the Wi-Fi wait loop. |
| 86 | `  Serial.println("\nWiFi connected!");` | Logs Wi-Fi connection success. |
| 87–88 | `  Serial.print("ESP32 IP: "); Serial.println(WiFi.localIP());` | Displays the IP address assigned to the ESP32 by your router. |
| 89 | `}` | Ends `setupWiFi`. |
| 91 | `// Syncs UTC time via NTP ...` | Comment explaining why NTP time sync helps TLS verification. |
| 92 | `void syncTime() {` | Syncs the ESP32's clock from NTP servers so mbedTLS can verify certificate `notBefore`/`notAfter` dates. |
| 93 | `  Serial.print("Syncing time via NTP");` | Logs start of NTP sync. |
| 94 | `  configTime(0, 0, "pool.ntp.org", "time.nist.gov");` | Configures SNTP with UTC offset `0` using two public NTP pools. |
| 96 | `  for (int i = 0; i < 20; i++) {` | Polls for up to 5 seconds (`20 * 250 ms`). |
| 97 | `    if (time(nullptr) > 1700000000) {` | Checks whether Unix time has jumped past Nov 2023 (confirming NTP succeeded). |
| 98–99 | `      Serial.println(" done!"); return;` | Logs completion and returns immediately once synced. |
| 100 | `    }` | Closes the time check. |
| 101–102 | `    delay(250); Serial.print(".");` | Waits 250 ms and prints a progress dot. |
| 103 | `  }` | Closes the NTP polling loop. |
| 104 | `  Serial.println(" skipped (offline LAN).");` | Continues gracefully if the LAN has no internet access. |
| 105 | `}` | Ends `syncTime`. |
| 107 | `// Prints a message to Serial and publishes it ...` | Comment describing status logging helper. |
| 108 | `void logStatus(const String& msg) {` | Prints a status message locally and sends it over MQTT. |
| 109 | `  Serial.println(msg);` | Writes `msg` to Serial Monitor. |
| 110–112 | `  if (mqtt.connected()) { mqtt.publish(MQTT_STATUS_TOPIC, msg.c_str()); }` | Publishes `msg` to `led/status` if the MQTT connection is active. |
| 113 | `}` | Ends `logStatus`. |
| 115 | `// Callback triggered whenever a message arrives ...` | Comment describing the MQTT message callback. |
| 116 | `void onMqttMessage(char* topic, byte* payload, unsigned int length) {` | `PubSubClient` callback executed whenever Mosquitto delivers a message on `led/control`. |
| 117 | `  String message;` | Creates an empty Arduino `String` to hold the incoming payload. |
| 118 | `  message.reserve(length);` | Pre-allocates exact memory for `length` bytes to avoid heap fragmentation. |
| 119–121 | `  for (unsigned int i = 0; i < length; i++) { message += static_cast<char>(payload[i]); }` | Copies `length` payload bytes into `message` (necessary because `PubSubClient` payloads are not null-terminated). |
| 122 | `  message.trim();` | Strips surrounding whitespace or newlines. |
| 123 | `  message.toUpperCase();` | Normalizes the command to uppercase so `on`, `On`, and `ON` behave identically. |
| 125 | `  Serial.printf("Message arrived [%s]: %s\n", topic, message.c_str());` | Logs the topic and normalized command to Serial Monitor. |
| 127–129 | `  if (message == "ON" \|\| message == "1" \|\| message == "TRUE") { digitalWrite(LED_PIN, HIGH); logStatus("LED turned ON"); }` | Drives GPIO 2 `HIGH` (LED ON) and reports `"LED turned ON"` on `led/status`. |
| 130–132 | `  } else if (message == "OFF" \|\| message == "0" \|\| message == "FALSE") { digitalWrite(LED_PIN, LOW); logStatus("LED turned OFF"); }` | Drives GPIO 2 `LOW` (LED OFF) and reports `"LED turned OFF"` on `led/status`. |
| 133–135 | `  } else { logStatus("Unknown command. Send ON/OFF or 1/0."); }` | Reports unrecognized payloads back to Serial and `led/status`. |
| 136 | `}` | Ends `onMqttMessage`. |
| 138 | `// Connects to the laptop's Mosquitto broker over TLS ...` | Comment explaining the MQTT reconnect loop. |
| 139 | `void connectMQTT() {` | Connects (or reconnects) the ESP32 to Mosquitto over TLS and subscribes to `led/control`. |
| 140 | `  while (!mqtt.connected()) {` | Retries until an encrypted MQTT session is established. |
| 141–143 | `    if (WiFi.status() != WL_CONNECTED) { return; }` | Exits early if Wi-Fi dropped so `loop()` can reconnect Wi-Fi first. |
| 145–146 | `    Serial.printf("Connecting to Mosquitto TLS (%s:%u)... ", ...);` | Logs the broker IP and port `8883` being contacted. |
| 148–150 | `    bool ok = mqtt.connect(MQTT_CLIENT_ID, creds.mqttUser.c_str(), creds.mqttPass.c_str());` | Performs the TLS handshake (verifying Mosquitto's server cert against `CA_CERT`) and sends MQTT `CONNECT` with username/password. |
| 151 | `    if (ok) {` | Checks whether TLS + MQTT authentication succeeded. |
| 152 | `      Serial.println("connected!");` | Confirms connection in Serial Monitor. |
| 153 | `      mqtt.subscribe(MQTT_CONTROL_TOPIC);` | Subscribes to `led/control` on Mosquitto to receive commands from MQTTX. |
| 154 | `      Serial.printf("Subscribed to topic: %s\n", MQTT_CONTROL_TOPIC);` | Logs the subscribed topic. |
| 155 | `      logStatus("ESP32 connected");` | Publishes an online announcement to `led/status`. |
| 156 | `    } else {` | Runs if TCP, TLS verification, or MQTT username/password failed. |
| 157–158 | `      Serial.printf("failed (rc=%d). Retrying in 3s... ", mqtt.state());` | Prints the `PubSubClient` return code (`-2` = TLS/network error, `4` = bad credentials, `5` = unauthorized). |
| 159–162 | `      for (int i = 0; i < 30; i++) { checkSerialReset(); delay(100); }` | Waits 3 seconds in 100 ms steps while staying responsive to the Serial `RESET` command. |
| 163–165 | `    }` / `  }` / `}` | Closes the `else`, `while`, and `connectMQTT`. |
| 167 | `void setup() {` | Arduino initialization function, executed once on boot. |
| 168 | `  Serial.begin(115200);` | Initializes USB Serial Monitor at 115200 baud. |
| 169 | `  delay(500);` | Short pause so Serial Monitor is ready to capture startup messages. |
| 171 | `  pinMode(LED_PIN, OUTPUT);` | Configures GPIO 2 as a digital output. |
| 172 | `  digitalWrite(LED_PIN, LOW);` | Starts with the LED turned OFF. |
| 174 | `  // Load encrypted credentials from NVS ...` | Comment describing credential initialization. |
| 175–176 | `  if (!NvsCreds::load(creds)) { provisionFromSerial(); }` | Loads and decrypts credentials from NVS; if missing, launches interactive Serial setup. |
| 177–180 | `  } else { Serial.println(...); Serial.println(...); }` | Confirms NVS load succeeded and reminds the user about the `RESET` command. |
| 182 | `  setupWiFi();` | Connects to your Wi-Fi router. |
| 183 | `  syncTime();` | Syncs UTC time via NTP for TLS certificate validity checks. |
| 185 | `  // Pin our Root CA certificate ...` | Comment explaining TLS server authentication. |
| 186 | `  tlsClient.setCACert(CA_CERT);` | Loads your self-signed Root CA certificate into `WiFiClientSecure` so the ESP32 rejects untrusted or spoofed brokers. |
| 188 | `  mqtt.setServer(creds.mqttHost.c_str(), MQTT_PORT);` | Configures `PubSubClient` with your laptop's IP address and TLS port `8883`. |
| 189 | `  mqtt.setCallback(onMqttMessage);` | Registers `onMqttMessage` to handle incoming subscribed payloads. |
| 191 | `  connectMQTT();` | Establishes the initial encrypted MQTT connection and subscribes to `led/control`. |
| 192 | `}` | Ends `setup()`. |
| 194 | `void loop() {` | Arduino main loop, runs continuously after `setup()`. |
| 195 | `  checkSerialReset();` | Checks if the user typed `RESET` in Serial Monitor to clear NVS and reboot. |
| 197–199 | `  if (WiFi.status() != WL_CONNECTED) { setupWiFi(); }` | Reconnects to Wi-Fi automatically if the wireless link drops. |
| 201–203 | `  if (!mqtt.connected()) { connectMQTT(); }` | Reconnects to Mosquitto over TLS automatically if the broker restarts or disconnects. |
| 205 | `  mqtt.loop();` | Keeps the MQTT session alive (pings) and dispatches incoming `led/control` messages to `onMqttMessage`. |
| 206 | `}` | Ends `loop()`. |

---

## 4. `mosquitto/mosquitto.conf` — Server-Side Mosquitto Broker Config

| Line | Code | Explanation |
| :---: | :--- | :--- |
| 1–3 | `# Mosquitto MQTT Broker Configuration ...` | Header comments showing how to launch Mosquitto directly from the `mosquitto/` directory. |
| 5 | `# Encrypted MQTT over TLS (port 8883) ...` | Section comment for the TLS listener. |
| 6 | `listener 8883` | Opens TCP port `8883` on all interfaces so both your ESP32 (over Wi-Fi LAN) and MQTTX (locally) can connect over TLS. |
| 7 | `cafile certs/ca.crt` | Points Mosquitto to the Root CA certificate generated by `generate_certs.sh`. |
| 8 | `certfile certs/server.crt` | Points Mosquitto to the server certificate presented to clients during the TLS handshake. |
| 9 | `keyfile certs/server.key` | Points Mosquitto to the server's private key (kept secret on your laptop). |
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
| 4–11 | `# Generates a self-signed CA ...` | Usage documentation explaining how to pass your laptop's LAN IP address. |
| 13 | `SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"` | Resolves the absolute path of the `mosquitto/` directory regardless of where the script is invoked from. |
| 14 | `CERT_DIR="$SCRIPT_DIR/certs"` | Sets the output directory (`mosquitto/certs/`) for generated keys and certificates. |
| 15 | `CA_HEADER="$SCRIPT_DIR/../MQTT/ca_cert.h"` | Sets the path to the ESP32 sketch header that will receive the Root CA certificate. |
| 17 | `BROKER_IP="${1:-}"` | Reads the first CLI argument (your laptop's LAN IP), defaulting to empty if omitted. |
| 18–22 | `if [[ -z "$BROKER_IP" ]]; then ... exit 1; fi` | Prints usage instructions and exits with status `1` if no IP address was provided. |
| 24 | `mkdir -p "$CERT_DIR"` | Creates `mosquitto/certs/` if it does not already exist. |
| 26 | `echo "==> 1. Generating Root CA key and certificate..."` | Prints step 1 status message. |
| 27 | `openssl genrsa -out "$CERT_DIR/ca.key" 2048` | Generates a 2048-bit RSA private key for your self-signed Certificate Authority (CA). |
| 28–34 | `openssl req -x509 -new -nodes -key ... -addext ... -out "$CERT_DIR/ca.crt"` | Creates a 10-year (`3650` days) SHA-256 self-signed Root CA certificate with `CA:TRUE` and `keyCertSign` extensions required by modern TLS/mbedTLS clients. |
| 36 | `echo "==> 2. Generating Mosquitto server key and CSR ..."` | Prints step 2 status message. |
| 37 | `openssl genrsa -out "$CERT_DIR/server.key" 2048` | Generates a 2048-bit RSA private key for the Mosquitto broker. |
| 38–41 | `openssl req -new -key ... -subj "/CN=$BROKER_IP" -out "$CERT_DIR/server.csr"` | Creates a Certificate Signing Request (CSR) with Common Name set to your laptop's LAN IP. |
| 43 | `echo "==> 3. Signing server certificate with SAN ..."` | Prints step 3 status message. |
| 44–49 | `cat > "$CERT_DIR/san.cnf" <<EOF ... EOF` | Writes an X.509 v3 extension file marking this as a TLS server certificate (`CA:FALSE`, `serverAuth`) valid for your laptop's LAN IP, `127.0.0.1`, and `localhost` via `subjectAltName`. |
| 51–58 | `openssl x509 -req -in ... -CA ... -extfile "$CERT_DIR/san.cnf"` | Signs the Mosquitto server CSR with your Root CA to produce `server.crt` (valid 10 years). |
| 60 | `rm -f "$CERT_DIR/server.csr" "$CERT_DIR/san.cnf" "$CERT_DIR/ca.srl"` | Removes temporary CSR, extension config, and serial files after signing. |
| 61 | `chmod 600 "$CERT_DIR/ca.key" "$CERT_DIR/server.key"` | Restricts private key file permissions so only your user can read/write them. |
| 63 | `echo "==> 4. Exporting CA certificate to $CA_HEADER..."` | Prints step 4 status message. |
| 64–76 | `{ cat <<'EOF' ... cat "$CERT_DIR/ca.crt" ... } > "$CA_HEADER"` | Automatically writes `MQTT/ca_cert.h` containing `ca.crt` wrapped in a C++ raw string literal (`static const char CA_CERT[]`). |
| 78 | `echo "==> 5. Verifying certificate chain..."` | Prints step 5 status message. |
| 79 | `openssl verify -CAfile "$CERT_DIR/ca.crt" "$CERT_DIR/server.crt"` | Verifies that `server.crt` chains cleanly to `ca.crt` (should print `OK`). |
| 81–86 | `echo ...` | Prints a summary listing where each generated file is used. |
