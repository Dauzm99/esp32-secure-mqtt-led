# ESP32 MQTT LED Control — Local Mosquitto (TLS) & Encrypted NVS (`v2`)

![Version](https://img.shields.io/badge/Version-v2-blue)
![Broker](https://img.shields.io/badge/Broker-Local%20Mosquitto%20(8883)-orange)
![Security](https://img.shields.io/badge/Security-Server--Side%20TLS%201.2%2B%20%2B%20User%2FPass-green)
![Storage](https://img.shields.io/badge/Credentials-AES--128--CTR%20NVS-purple)

Control an ESP32 LED from your **Arch Linux laptop** using a **self-hosted, server-side Mosquitto MQTT broker** secured with **TLS 1.2+ encryption (`MQTTS` on port `8883`)**, **Server-Side TLS Authentication** (pinned Root CA on ESP32, `require_certificate false` on Mosquitto), **MQTT username/password authentication**, and **AES-128-CTR encrypted NVS** credential storage on the ESP32—eliminating public cloud brokers and hardcoded Wi-Fi/MQTT secrets.

> For deep technical specifications, see [`DOCUMENTATION.md`](DOCUMENTATION.md) and the line-by-line walkthrough in [`CODE_EXPLANATION.md`](CODE_EXPLANATION.md).

---

## Features

- **Local Server-Side Mosquitto Broker:** Runs directly on your laptop instead of an external public broker (`broker.emqx.io`).
- **Encrypted MQTT over TLS (`MQTTS`, Port `8883`):** All communication between Mosquitto, ESP32 (`WiFiClientSecure`), and MQTTX is encrypted end-to-end with TLS 1.2+.
- **Server-Side TLS + Username/Password Auth:**
  - The ESP32 pins your self-signed Root CA (`MQTT/ca_cert.h`) to verify the Mosquitto server's identity.
  - Mosquitto does **not** request client certificates (`require_certificate false`).
  - Anonymous connections are disabled (`allow_anonymous false`); the ESP32 and MQTTX authenticate using MQTT username & password verified against `mosquitto/passwd`.
- **Encrypted NVS Credential Storage (`MQTT/nvs_creds.h`):** No hardcoded Wi-Fi or MQTT credentials in source code. On first boot, all 5 credentials are entered over Serial Monitor, encrypted with **AES-128-CTR** (`mbedtls`) using a hardware-TRNG 16-byte IV (`esp_random()`) and a key bound to the ESP32's hardware eFuse MAC, and saved in NVS (`Preferences`).
- **Runtime `RESET` & NTP Time Sync:** Type `RESET` in Serial Monitor at any time to wipe encrypted NVS and re-provision; `syncTime()` syncs UTC via NTP (with automatic fallback for offline LANs).

---

## System Architecture

```mermaid
flowchart TD
    subgraph Laptop["Your Arch Linux Laptop (<LAPTOP_LAN_IP>)"]
        MQTTX["MQTTX\n(Publisher / Subscriber)\nVerifies ca.crt + User/Pass"]
        Mosquitto["Mosquitto Broker\nPort 8883 (TLS 1.2+)\nrequire_certificate false\nallow_anonymous false"]
        MQTTX -- "MQTTS (TLS 1.2+)\nlocalhost:8883" --> Mosquitto
    end

    Router["Wi-Fi Router (LAN)"]

    subgraph ESP32["ESP32 DevKit (Subscriber + Publisher)"]
        NVS["Encrypted NVS\n(AES-128-CTR via Preferences)"]
        Client["WiFiClientSecure + PubSubClient\n(Verifies CA_CERT + User/Pass)"]
        GPIO["GPIO 2 Output\n(onMqttMessage)"]
        NVS -- "Decrypts Wi-Fi & MQTT creds\non boot" --> Client
        Client --> GPIO
    end

    LED(("LED"))

    Mosquitto -- "Wi-Fi / TLS TCP\nled/control : ON / OFF" --> Router
    Router --> Client
    Client -. "led/status : LED turned ON/OFF" .-> Router
    Router -.-> Mosquitto
    Mosquitto -.-> MQTTX
    GPIO --> LED
```

---

## Project Structure

```text
v2/
├── MQTT/
│   ├── MQTT.ino            # Main ESP32 Arduino sketch (MQTTS client + LED control + Serial provisioning)
│   ├── nvs_creds.h         # AES-128-CTR encrypted NVS helper (Wi-Fi + MQTT creds)
│   └── ca_cert.h           # Root CA certificate header (auto-updated by generate_certs.sh)
├── mosquitto/
│   ├── mosquitto.conf      # Mosquitto TLS broker config (port 8883 + password auth)
│   └── generate_certs.sh   # Generates Root CA + SAN server cert and exports MQTT/ca_cert.h
├── sys_architerture.png    # Reference system architecture diagram
├── DOCUMENTATION.md        # Extensive technical documentation
├── CODE_EXPLANATION.md     # Line-by-line explanation of all code & config files
└── README.md               # This guide
```

---

## Prerequisites

### On Your Arch Linux Laptop
Install Mosquitto and OpenSSL:
```bash
sudo pacman -S mosquitto openssl
```
Install **MQTTX** (Desktop or CLI) if not already installed (e.g., AUR `mqttx-bin`, Flatpak, or AppImage).

### In Arduino IDE
1. **Board Package:** `esp32` by Espressif Systems installed in **Boards Manager**.
2. **Library:** Install **PubSubClient** (by Nick O'Leary) from **Library Manager**.
   - `WiFi`, `WiFiClientSecure`, `Preferences`, and `mbedtls` are built into the ESP32 Arduino core.

---

## Step-by-Step Setup

### Step 1: Find Your Laptop's LAN IP Address
Make sure your laptop and ESP32 are on the **same 2.4 GHz Wi-Fi network**, then check your laptop's IPv4 address:
```bash
ip -4 addr show
```
> **Tip:** Configure a **Static DHCP Lease** for your laptop in your router so its LAN IP never changes and invalidates the server certificate's Subject Alternative Name (SAN).

### Step 2: Generate TLS Certificates (Root CA + Mosquitto Server)
Run the certificate generator script with your laptop's LAN IP:
```bash
cd mosquitto
./generate_certs.sh 192.168.1.10   # <-- replace with your laptop's LAN IP
```
This automatically generates:
- `mosquitto/certs/ca.crt` & `ca.key` — Self-signed Root CA (valid 10 years)
- `mosquitto/certs/server.crt` & `server.key` — Server certificate with SAN (`IP:<LAPTOP_IP>`, `IP:127.0.0.1`, `DNS:localhost`)
- `MQTT/ca_cert.h` — Updated automatically with `ca.crt` for embedding into the ESP32 sketch

### Step 3: Create Mosquitto Username & Password
```bash
cd mosquitto
mosquitto_passwd -c passwd esp32user
# Optional: add a separate user for MQTTX
mosquitto_passwd passwd mqttxuser
chmod 600 passwd
```

### Step 4: Allow Port `8883` Through Your Firewall
- **UFW:**
  ```bash
  sudo ufw allow 8883/tcp
  ```
- **firewalld:**
  ```bash
  sudo firewall-cmd --add-port=8883/tcp --permanent
  sudo firewall-cmd --reload
  ```

### Step 5: Start the Mosquitto Broker
Run Mosquitto from the `mosquitto/` directory with verbose logging:
```bash
cd mosquitto
mosquitto -c mosquitto.conf -v
```

<details>
<summary>Optional: Run Mosquitto as a background systemd service instead</summary>

1. Copy the config, certs, and password file into `/etc/mosquitto/`:
   ```bash
   sudo cp mosquitto/mosquitto.conf /etc/mosquitto/mosquitto.conf
   sudo cp -r mosquitto/certs /etc/mosquitto/certs
   sudo cp mosquitto/passwd /etc/mosquitto/passwd
   sudo chown -R mosquitto:mosquitto /etc/mosquitto/certs /etc/mosquitto/passwd
   sudo chmod 600 /etc/mosquitto/certs/*.key /etc/mosquitto/passwd
   ```
2. Update the four relative paths inside `/etc/mosquitto/mosquitto.conf` to absolute paths (`/etc/mosquitto/certs/...` and `/etc/mosquitto/passwd`).
3. Enable and start the service:
   ```bash
   sudo systemctl enable --now mosquitto
   sudo journalctl -u mosquitto -f
   ```

</details>

### Step 6: Upload & Provision the ESP32
1. Open [`MQTT/MQTT.ino`](MQTT/MQTT.ino) in Arduino IDE (keep `MQTT.ino`, `nvs_creds.h`, and `ca_cert.h` together in `MQTT/`).
2. Select your ESP32 board and USB port, then click **Upload**.
3. Open **Serial Monitor** at **`115200` baud** with line ending set to **Newline**.
4. On first boot, enter all 5 credentials when prompted (Wi-Fi SSID, Wi-Fi Password, Mosquitto Broker IP, MQTT Username, MQTT Password).
5. **Resetting credentials anytime:** Type `RESET` in Serial Monitor and press Enter to wipe encrypted NVS and re-run setup.

### Step 7: Configure MQTTX on Your Laptop

| Setting | Value |
| :--- | :--- |
| **Protocol** | `mqtts://` |
| **Host** | `localhost` (or `<LAPTOP_LAN_IP>`) |
| **Port** | `8883` |
| **Client ID** | Any (e.g., `mqttx_laptop`) |
| **Username / Password** | Your Mosquitto credentials |
| **SSL / TLS** | **ON** |
| **SSL Secure** | **ON** |
| **Certificate** | **Self signed** |
| **CA File** | `v2/mosquitto/certs/ca.crt` |
| **Client Certificate / Key** | *(leave empty — server-side TLS mode)* |
| **Publish Topic** | `led/control` (`ON` / `OFF`, `1` / `0`, `TRUE` / `FALSE`) |
| **Subscribe Topic** | `led/status` |

---

## Testing

### Using MQTTX
1. Connect MQTTX to `mqtts://localhost:8883` and subscribe to `led/status`.
2. Publish `ON` to `led/control` → GPIO 2 LED turns **ON**, and `led/status` receives `LED turned ON`.
3. Publish `OFF` to `led/control` → LED turns **OFF**, and `led/status` receives `LED turned OFF`.

### Quick CLI Test (Optional)
```bash
# Terminal 1: watch status replies
mosquitto_sub -h localhost -p 8883 --cafile mosquitto/certs/ca.crt \
  -u esp32user -P '<YOUR_PASSWORD>' -t 'led/status'

# Terminal 2: turn the LED ON / OFF
mosquitto_pub -h localhost -p 8883 --cafile mosquitto/certs/ca.crt \
  -u esp32user -P '<YOUR_PASSWORD>' -t 'led/control' -m 'ON'

mosquitto_pub -h localhost -p 8883 --cafile mosquitto/certs/ca.crt \
  -u esp32user -P '<YOUR_PASSWORD>' -t 'led/control' -m 'OFF'
```

---

## Troubleshooting

| Symptom / Error | Likely Cause & Fix |
| :--- | :--- |
| `Connecting to Mosquitto TLS ... failed (rc=-2)` | TCP or TLS handshake failed. Verify Mosquitto is running, port `8883/tcp` is open in firewall, `generate_certs.sh` used your laptop's **current** LAN IP, `MQTT.ino` was re-uploaded after `ca_cert.h` updated, and AP/Client Isolation is disabled on your router. |
| `failed (rc=4)` or `failed (rc=5)` | Invalid MQTT username/password. Verify `mosquitto/passwd` or type `RESET` in Serial Monitor to re-enter credentials. |
| MQTTX rejects self-signed cert | Set **Certificate = Self signed**, **CA File = `mosquitto/certs/ca.crt`**, and **Host = `localhost`**, `127.0.0.1`, or the exact `<LAPTOP_LAN_IP>` passed to `generate_certs.sh`. |
| Serial Monitor doesn't accept input | Set Serial Monitor line ending to **Newline** and baud rate to **`115200`**. |
| Laptop IP changed after reboot | Re-run `./generate_certs.sh <NEW_IP>`, re-upload `MQTT.ino`, type `RESET` in Serial Monitor, and configure a Static DHCP Lease on your router. |

---

## Security Notes

- **In-Transit Protection (MQTTS):** All MQTT traffic (credentials + payloads) is encrypted with TLS 1.2+. The ESP32 pins `CA_CERT` to reject untrusted/MITM brokers.
- **At-Rest Protection (Encrypted NVS):** Credentials are stored as `[16-byte hardware-TRNG IV | AES-128-CTR ciphertext]` keyed to the chip's eFuse MAC.
- **Keep Private Keys Out of Git:** Never commit `mosquitto/certs/ca.key`, `mosquitto/certs/server.key`, or `mosquitto/passwd`.

---

## Next Version

- See **[`v2.1`](../v2.1/README.md)** for active 3-pin GPIO hardware health detection (`led/integrity`), the redesigned sensing circuit, and Production vs. Development build modes (`PRODUCTION_MODE`).
