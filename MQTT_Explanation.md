# ESP32 MQTT LED Control — Line-by-Line Code Explanation

This document explains every line of [`MQTT.ino`](MQTT/MQTT.ino) and how it maps to the system architecture ([`sys_architeture.png`](sys_architeture.png)) and the MQTTX configuration ([`mqttx.png`](mqttx.png)).

---

## Architecture & Config Alignment

| Component | Value in `sys_architeture.png` / `mqttx.png` | Value in `MQTT.ino` |
| :--- | :--- | :--- |
| **Publisher** | Laptop (MQTTX) | Publishes `ON` / `OFF` (or `1` / `0`) to `esp32/led` |
| **Broker** | `broker.emqx.io` | `MQTT_BROKER = "broker.emqx.io"` |
| **Port / TLS** | `1883`, SSL/TLS disabled (`mqtt://`) | `MQTT_PORT = 1883` using `WiFiClient` (plain TCP) |
| **Auth** | Username & Password empty | `mqttClient.connect(clientId.c_str())` (anonymous) |
| **Keep Alive** | `60` seconds | `mqttClient.setKeepAlive(60)` |
| **Reconnect** | Auto Reconnect, `4000` ms | `delay(4000)` in `reconnect()` |
| **Subscriber** | ESP32 controlling an LED | Subscribes to `esp32/led`, drives `LED_PIN` (GPIO 2) |

> **Note on MQTT Version:** MQTTX is configured for MQTT `5.0`, while Arduino's `PubSubClient` library uses MQTT `3.1.1`. `broker.emqx.io` supports both versions simultaneously and routes messages between MQTT 5.0 publishers and MQTT 3.1.1 subscribers without any extra configuration.

---

## Line-by-Line Explanation of `MQTT.ino`

### 1. Libraries & Configuration (Lines 1–18)

- **Line 1:** `#include <WiFi.h>` — Imports the built-in ESP32 WiFi library so the board can connect to your local wireless router and reach the internet.
- **Line 2:** `#include <PubSubClient.h>` — Imports the `PubSubClient` library (by Nick O'Leary) that implements the MQTT client protocol.
- **Line 4:** `// WiFi credentials ...` — Comment marking the WiFi configuration section.
- **Line 5:** `const char* WIFI_SSID = "YOUR_WIFI_SSID";` — Stores your WiFi network name (SSID). Replace `"YOUR_WIFI_SSID"` with your actual 2.4 GHz WiFi name before flashing.
- **Line 6:** `const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";` — Stores your WiFi password. Replace `"YOUR_WIFI_PASSWORD"` with your actual password.
- **Line 8:** `// MQTT Broker configuration ...` — Comment marking the MQTT broker settings.
- **Line 9:** `const char* MQTT_BROKER = "broker.emqx.io";` — Sets the public EMQX broker hostname shown in both `sys_architeture.png` and `mqttx.png`.
- **Line 10:** `const int MQTT_PORT = 1883;` — Sets the unencrypted MQTT TCP port (`1883`), matching the `mqtt://` and `SSL/TLS` off settings in `mqttx.png`.
- **Line 11:** `const char* MQTT_TOPIC = "esp32/led";` — Defines the MQTT topic the ESP32 will listen on. You will publish messages to this exact topic from MQTTX.
- **Line 13:** `// Hardware pin for the LED ...` — Comment describing the LED GPIO pin.
- **Line 14:** `const int LED_PIN = 2;` — Assigns GPIO `2` to the LED. GPIO `2` is the built-in blue LED on most ESP32 DevKit boards; change this number if your external LED is wired to a different pin.
- **Line 16:** `// Networking and MQTT client instances` — Comment marking client object creation.
- **Line 17:** `WiFiClient espClient;` — Creates a TCP socket client over WiFi.
- **Line 18:** `PubSubClient mqttClient(espClient);` — Creates the MQTT client and binds it to `espClient` as its underlying network transport.

---

### 2. WiFi Connection Function: `setup_wifi()` (Lines 20–39)

- **Line 20:** `// Connects the ESP32 to the configured WiFi network` — Function summary comment.
- **Line 21:** `void setup_wifi() {` — Begins the `setup_wifi` function, which returns nothing (`void`).
- **Line 22:** `delay(10);` — Waits 10 milliseconds to let the serial/hardware state settle after startup.
- **Line 23:** `Serial.println();` — Prints a blank line to the Serial Monitor for readability.
- **Line 24:** `Serial.print("Connecting to WiFi: ");` — Prints a status prefix without a newline.
- **Line 25:** `Serial.println(WIFI_SSID);` — Prints the target SSID followed by a newline.
- **Line 27:** `WiFi.mode(WIFI_STA);` — Configures the ESP32 in **Station (STA)** mode so it acts as a WiFi client (rather than an access point).
- **Line 28:** `WiFi.begin(WIFI_SSID, WIFI_PASSWORD);` — Starts the asynchronous WiFi connection attempt using your credentials.
- **Line 30:** `while (WiFi.status() != WL_CONNECTED) {` — Loops until the ESP32 successfully joins the WiFi network.
- **Line 31:** `delay(500);` — Waits 500 ms between status checks so it doesn't spam the serial output.
- **Line 32:** `Serial.print(".");` — Prints a dot on each iteration as a visual progress indicator.
- **Line 33:** `}` — Ends the `while` loop once WiFi is connected.
- **Line 35:** `Serial.println();` — Moves to a new line after the dots.
- **Line 36:** `Serial.println("WiFi connected!");` — Confirms WiFi connection in the Serial Monitor.
- **Line 37:** `Serial.print("IP address: ");` — Prints a label for the assigned IP address.
- **Line 38:** `Serial.println(WiFi.localIP());` — Prints the local IPv4 address assigned by your router.
- **Line 39:** `}` — Closes `setup_wifi()`.

---

### 3. Incoming Message Handler: `mqtt_callback()` (Lines 41–64)

- **Line 41:** `// Callback triggered whenever a message arrives on a subscribed MQTT topic` — Function summary comment.
- **Line 42:** `void mqtt_callback(char* topic, byte* payload, unsigned int length) {` — Defines the callback signature required by `PubSubClient`. `topic` is the topic name, `payload` is the raw byte array of the message, and `length` is its byte count.
- **Line 43:** `String message;` — Declares an empty `String` to hold the decoded message text.
- **Line 44:** `for (unsigned int i = 0; i < length; i++) {` — Loops over every byte in `payload`.
- **Line 45:** `message += (char)payload[i];` — Casts each byte to a `char` and appends it to `message`.
- **Line 46:** `}` — Ends the payload decoding loop.
- **Line 47:** `message.trim();` — Removes any leading/trailing whitespace or newline characters (e.g., if MQTTX sends `"ON\n"`).
- **Line 48:** `message.toUpperCase();` — Converts the message to uppercase so `"on"`, `"On"`, and `"ON"` are all handled identically.
- **Line 50:** `Serial.print("Message arrived [");` — Starts logging the incoming message.
- **Line 51:** `Serial.print(topic);` — Prints the topic on which the message arrived.
- **Line 52:** `Serial.print("]: ");` — Prints closing bracket and separator.
- **Line 53:** `Serial.println(message);` — Prints the normalized message payload.
- **Line 55:** `if (message == "ON" || message == "1" || message == "TRUE") {` — Checks if the command means "turn LED on".
- **Line 56:** `digitalWrite(LED_PIN, HIGH);` — Sets GPIO 2 to `HIGH` (3.3V), turning the LED on.
- **Line 57:** `Serial.println("LED turned ON");` — Logs the state change.
- **Line 58:** `} else if (message == "OFF" || message == "0" || message == "FALSE") {` — Checks if the command means "turn LED off".
- **Line 59:** `digitalWrite(LED_PIN, LOW);` — Sets GPIO 2 to `LOW` (0V), turning the LED off.
- **Line 60:** `Serial.println("LED turned OFF");` — Logs the state change.
- **Line 61:** `} else {` — Fallback branch for unrecognized payloads.
- **Line 62:** `Serial.println("Unknown command. Send ON/OFF or 1/0.");` — Logs a helpful hint when an unexpected message is received.
- **Line 63:** `}` — Ends the `if / else if / else` block.
- **Line 64:** `}` — Closes `mqtt_callback()`.

---

### 4. Broker Reconnection Logic: `reconnect()` (Lines 66–95)

- **Line 66:** `// Reconnects to the EMQX broker if the connection drops` — Function summary comment.
- **Line 67:** `void reconnect() {` — Begins the `reconnect` function.
- **Line 68:** `while (!mqttClient.connected()) {` — Keeps trying until `mqttClient` is connected to `broker.emqx.io`.
- **Line 69:** `if (WiFi.status() != WL_CONNECTED) {` — Checks if WiFi itself has dropped.
- **Line 70:** `setup_wifi();` — Re-establishes WiFi before attempting an MQTT connection.
- **Line 71:** `}` — Ends the WiFi check.
- **Line 73:** `Serial.print("Attempting MQTT connection to ");` — Logs the start of an MQTT connection attempt.
- **Line 74:** `Serial.print(MQTT_BROKER);` — Prints `"broker.emqx.io"`.
- **Line 75:** `Serial.print("...");` — Prints ellipsis.
- **Line 77:** `// Build a unique Client ID ...` — Explains why a unique Client ID is generated.
- **Line 78:** `String clientId = "esp32_led_" + String((uint32_t)(ESP.getEfuseMac() & 0xFFFFFFFF), HEX);` — Builds a unique Client ID (e.g., `esp32_led_a1b2c3d4`) from the ESP32's hardware MAC address. Every client on `broker.emqx.io` needs a distinct Client ID; otherwise, two clients sharing an ID will kick each other off (and this avoids colliding with MQTTX's `mqttx_84c96eec`).
- **Line 80:** `if (mqttClient.connect(clientId.c_str())) {` — Attempts an anonymous MQTT connection (no username/password, matching `mqttx.png`).
- **Line 81:** `Serial.println("connected!");` — Logs successful connection.
- **Line 82:** `Serial.print("Client ID: ");` — Prints label for the generated Client ID.
- **Line 83:** `Serial.println(clientId);` — Prints the Client ID.
- **Line 85:** `mqttClient.subscribe(MQTT_TOPIC);` — Subscribes the ESP32 to `"esp32/led"` so it receives messages published by MQTTX.
- **Line 86:** `Serial.print("Subscribed to topic: ");` — Prints subscription label.
- **Line 87:** `Serial.println(MQTT_TOPIC);` — Prints `"esp32/led"`.
- **Line 88:** `} else {` — Runs if `mqttClient.connect(...)` failed.
- **Line 89:** `Serial.print("failed, rc=");` — Prints failure prefix.
- **Line 90:** `Serial.print(mqttClient.state());` — Prints the `PubSubClient` error code (e.g., `-2` = network connect failed, `5` = unauthorized) for debugging.
- **Line 91:** `Serial.println(" — retrying in 4 seconds...");` — Logs the retry interval.
- **Line 92:** `delay(4000);` — Waits `4000` ms before retrying, matching the `Reconnect Period: 4000 (ms)` setting in `mqttx.png`.
- **Line 93:** `}` — Ends the `if / else` connection check.
- **Line 94:** `}` — Ends the `while (!mqttClient.connected())` loop.
- **Line 95:** `}` — Closes `reconnect()`.

---

### 5. Arduino Entry Points: `setup()` and `loop()` (Lines 97–115)

- **Line 97:** `void setup() {` — Arduino initialization function; runs once at boot or reset.
- **Line 98:** `Serial.begin(115200);` — Starts UART serial communication at `115200` baud for debugging in the Serial Monitor.
- **Line 100:** `pinMode(LED_PIN, OUTPUT);` — Configures GPIO 2 as a digital output pin.
- **Line 101:** `digitalWrite(LED_PIN, LOW);` — Ensures the LED starts in the `OFF` state on boot.
- **Line 103:** `setup_wifi();` — Connects the ESP32 to WiFi before configuring MQTT.
- **Line 105:** `mqttClient.setServer(MQTT_BROKER, MQTT_PORT);` — Configures the broker address (`broker.emqx.io`) and port (`1883`).
- **Line 106:** `mqttClient.setKeepAlive(60);` — Sets the MQTT keep-alive ping interval to `60` seconds, matching `Keep Alive: 60 (s)` in `mqttx.png`.
- **Line 107:** `mqttClient.setCallback(mqtt_callback);` — Registers `mqtt_callback` as the function to call whenever a subscribed message arrives.
- **Line 108:** `}` — Closes `setup()`.
- **Line 110:** `void loop() {` — Arduino main loop; runs continuously after `setup()` finishes.
- **Line 111:** `if (!mqttClient.connected()) {` — Checks whether the MQTT connection is still active.
- **Line 112:** `reconnect();` — Reconnects and re-subscribes if the connection was lost or not yet established.
- **Line 113:** `}` — Ends the connection check.
- **Line 114:** `mqttClient.loop();` — Processes incoming MQTT packets (triggering `mqtt_callback` when messages arrive) and sends keep-alive pings.
- **Line 115:** `}` — Closes `loop()`.

---

## Flashing & Testing Checklist

1. **Install Library:** In Arduino IDE, open **Sketch → Include Library → Manage Libraries...**, search for **`PubSubClient`** by Nick O'Leary, and install it.
2. **Edit Credentials:** In [`MQTT.ino`](MQTT/MQTT.ino), replace `YOUR_WIFI_SSID` and `YOUR_WIFI_PASSWORD` with your 2.4 GHz WiFi credentials.
3. **Flash ESP32:** Select your ESP32 board and COM/tty port, click **Upload**, and open the Serial Monitor at **`115200` baud**.
4. **Test with MQTTX:**
   - Click **Connect** in MQTTX using the configuration shown in [`mqttx.png`](mqttx.png) (`broker.emqx.io:1883`).
   - Set the publish topic to **`esp32/led`**.
   - Publish **`ON`** (or `1`) to turn the LED on, and **`OFF`** (or `0`) to turn it off.
