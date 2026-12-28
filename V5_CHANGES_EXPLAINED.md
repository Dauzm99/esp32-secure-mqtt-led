# LED Control v5 · How the ESP32 updates itself over Wi-Fi

**From the `v4.1` tag to the `v5` working tree · Main application version `v5.0.0`**

In v4.1 you could turn the light on from across the room, but changing its program meant plugging in a cable. **In v5 the running LED app can fetch its replacement over Wi-Fi, check the copy in flash and give it a trial run.** The two application slots and the cable recovery route are still there.

Start with [the robot story](#1-explain-it-like-im-five) or [the intern walkthrough](#2-explain-it-like-im-a-new-intern). To look something up, jump to [the slot example](#follow-the-bookmark-from-a-to-b), [the status messages](#read-the-status-messages), [the commands](#try-it-on-a-board) or [the file-by-file changes](#what-changed-in-each-file).

> [!tip] Reading the pictures
> In Obsidian, switch to **Reading view**. In a flowchart, follow the arrows and answer each diamond. In a sequence diagram, read down the page. Each column belongs to a different participant.

## 1. Explain it like I'm five

### The robot across the room

Remember the little robot with the red light? It keeps two books of instructions, **A** and **B**. Today it's reading A. A has a green sticker because the robot has tried those instructions and they work.

You have a new trick for the robot. Last time, you plugged in a cable and a little librarian inside the robot copied the new pages into B. This time the robot already knows how to collect pages by itself.

You give the mail helper a tiny note. It says, “Here's where to find the new book, and here's the special mark the book should have.” The helper delivers the note. The robot goes straight to your laptop for the pages.

```mermaid
sequenceDiagram
    participant You as You
    participant Mail as Mail helper
    participant Bot as Robot
    participant Desk as Laptop library
    You->>Mail: Please deliver this address and special mark
    Mail->>Bot: Here is the note
    Bot->>Desk: May I have the new book?
    Desk->>Bot: Let us check each other's badges
    Desk-->>Bot: Here are the pages
    Bot->>Bot: Copy them into B while using A
```

Why check two badges? The robot wants to know it's talking to the right library. The library wants to know it's giving the book to a robot that's allowed to have it.

### Did we copy the book properly?

Imagine you copy a whole page and your pencil stops working halfway through. Looking at the page you copied **from** won't show you the problem. You have to look at the page you **wrote**.

The robot reads B back, makes a special mark from all its pages and compares it with the mark on the note. If they don't match, it keeps reading A. Whatever used to be in B may already be gone.

```mermaid
flowchart TD
    copy["Copy the pages into B"] --> readBack["Read back what the pencil wrote"]
    readBack --> match{"Do the marks match?"}
    match -->|No| stay["Keep using A"]
    match -->|Yes| ready["Finish checking the book"]
    ready -->|Checks pass| tryB["Move the bookmark and try B"]
    style stay fill:#dcfce7,stroke:#15803d,color:#14532d
    style tryB fill:#fef3c7,stroke:#b45309,color:#78350f
```

### What if the new book forgets how to call home?

Suppose every word arrived perfectly, but the new instructions tell the robot to call the wrong house. The robot might keep trying forever. That's why there is a second test.

The robot wakes up with B. Once it has the details it needs to call home, it starts a little clock. It normally has **90 seconds** to reach the mail helper and show its badge. If it gets through, B earns a green sticker. If time runs out, the robot restarts without giving B a sticker. The helper that chooses the book can bring back A.

```mermaid
flowchart TD
    trial["Try B for the first time"] --> result{"What happens?"}
    result -->|Calls home| good["Give B a green sticker"]
    result -->|Clock runs out| reset["Wake up again without a sticker"]
    result -->|Restarts too soon| reset
    reset --> old["Open the working book A"]
    old --> news["Tell you what happened when back online"]
    good --> next["Keep A until the next update needs its pages"]
    style good fill:#dcfce7,stroke:#15803d,color:#14532d
    style reset fill:#fee2e2,stroke:#b91c1c,color:#7f1d1d
```

You can also ask, “Which book are you reading?” That's **INFO**. If B works but you liked A better, you can say **ROLLBACK**. The robot can switch back if A is still there and has its sticker. It doesn't need to fetch the book again.

One last puzzle. How does a robot that only knows the old cable trick learn to fetch books? **Use the cable to teach it v5 once.** Keep the cable handy in case the robot can't hear the mail helper.

## 2. Explain it like I'm a new intern

### What v5 adds to v4.1

**OTA** means *over the air*. Here the firmware is a compiled ESP32 application file ending in `.bin`. The operator initiates the update, but the ESP32 opens the connection that fetches the file. We'll follow one update from **A** (`app_0`) to **B** (`app_1`).

| Question | v4.1 | v5 |
|---|---|---|
| Who writes the replacement? | The separate `uart_boot` program receives packets over USB serial. | The running LED app can also use ESP-IDF's HTTPS OTA functions. |
| How does the operator ask for an update? | Run `uart_flasher.py` with a serial port. | Publish a short MQTT command with a URL and expected digest, or let `ota_server.py --trigger` do it. |
| Where do the bytes go? | The UART bootloader chooses the other slot and verifies its contents. | HTTPS streams into the other slot in the same flash layout. The app reads that slot back before selecting it. |
| What counts as success? | The main app confirms on an authenticated MQTT connection. A reset during trial can trigger rollback. | The same confirmation point now has a configurable deadline and a remote confirmation event. |
| What if Stage-2 goes straight back to A? | The recovery logic inside `uart_boot` may never run. | A v5 app also checks for this case on startup, repairs the slot record and reports the recovery once connected. |
| Can I inspect or switch slots? | UART tools and local serial rollback. | Also available over MQTT while an OTA-capable app is online. |

The robot's **mail helper** is Mosquitto, the MQTT broker. The **library** is a Python HTTPS server. The **badges** are certificates. The **special mark** is a SHA-256 digest calculated from the file. A **green sticker** means the application has confirmed that it passed its startup test.

### Follow one update across the network

The same laptop can run the operator tool, Mosquitto and the HTTPS server. They have different jobs. Look for the one arrow carrying the actual firmware.

```mermaid
sequenceDiagram
    participant Cli as Operator
    participant M as Mosquitto
    participant E as ESP32
    participant H as HTTPS server
    Cli->>M: Subscribe to led/ota/status
    Cli->>M: Publish update with URL, SHA-256 and version
    M->>E: led/ota/command
    E-->>M: ota_start for app_1
    E->>H: Authenticated GET on port 8443
    H-->>E: Firmware bytes
    E-->>M: ota_progress
    E->>E: Read app_1 back and verify it
    E-->>M: ota_verifying and then ota_rebooting
    E->>E: Restart into app_1
    E->>M: Reconnect over mTLS on port 8883
    E-->>M: slot_confirmed
    M-->>Cli: Forward confirmation
```

Mosquitto forwards available status events to subscribed operators throughout the update. If MQTT works but port `8443` is unreachable, you can see `ota_start` followed by a connection error. The board received the note but couldn't collect the file.

#### Who can send what?

**Mutual TLS (mTLS)** means both ends present certificates. On the MQTT side, [Mosquitto's configuration](mosquitto/mosquitto.conf) uses the client certificate's common name (CN) as the username. The [access control list](mosquitto/aclfile) grants these additional permissions.

| Certificate CN | `led/ota/command` | `led/ota/status` |
|---|---|---|
| `mqttx-controller` on the operator's machine | Publish | Subscribe |
| `esp32-led-subscriber` on the ESP32 | Subscribe | Publish |

The HTTPS server separately requires TLS 1.2 or later, a client certificate trusted by `ca.crt` and an allowed CN. Its default list contains `esp32-led-subscriber`. A trusted client with the wrong CN gets HTTP 403. A client without a trusted certificate fails during the TLS handshake, before an HTTP request can be handled.

The board uses the same embedded CA certificate, client certificate and private key for both connections. The server uses `server.crt` and `server.key`. The address in the HTTPS URL must match a name or IP in that certificate's Subject Alternative Name (SAN). The operator uses `mqttx.crt` and `mqttx.key` for MQTT.

**What the digest proves.** A match tells the board that the bytes it read from flash match the digest supplied in the authorized command. The command supplies both the URL and the digest. This comparison alone gives no independent proof of who authored the firmware. The manager also doesn't require the version label to increase.

### How the laptop prepares the update

Open [`tools/ota_server.py`](tools/ota_server.py) at `main()`. Follow the calls in this order.

1. **Pick a mode.** `--info` and `--rollback` branch straight to `run_mqtt_only_command()`. Neither needs a binary or a running HTTPS server. Otherwise the script prepares a file to serve.
2. **Inspect the file.** `inspect_firmware()` reads it into memory. It checks for more than 24 bytes, at most `0x1B0000` bytes, first byte `0xE9` and a segment count from 1 to 16. These inexpensive checks catch mistakes such as pointing at a text file. The script calculates CRC-32 with `zlib` and SHA-256 with `hashlib`.
3. **Prepare the server.** `build_ssl_context()` loads the certificates and sets `CERT_REQUIRED`. `make_handler_class()` gives the request handler access to the same bytes the script just inspected. Rebuilding the file on disk won't change an already running server's copy.
4. **Offer the file.** `GET /firmware/<filename>` and `GET /firmware.bin` serve the binary in 4,096-byte writes. `HEAD` on either route returns headers, including size, digest, CRC and version. `GET /manifest.json` returns a short description. The ESP32 uses the URL in the command directly. It doesn't fetch this manifest first.
5. **Send the note.** Without `--trigger`, the tool prints a payload for MQTTX and keeps serving. With it, the tool starts `mosquitto_sub` before invoking `mosquitto_pub` so it can catch early replies. The HTTP server and status reader run on separate threads. Press Ctrl+C to stop them after the trial.

Here is the shape of a command for the **existing local build** inspected while writing this guide. The address is illustrative. Always use the payload generated for the binary you're serving.

```json
{
  "cmd": "update",
  "url": "https://192.168.1.103:8443/firmware/esp32_secure_mqtt_led.bin",
  "sha256": "6cef5591558c8793627a87a3deca95ea8eff3bc6f26540e5f3b8815a9fd7187b",
  "version": "v5.0.0"
}
```

That file contained **932,928 bytes**. Its first two bytes were `E9 06` and its CRC-32 was `0x17E20D11`. Those are file measurements, not a hardware test. A different build can have a different digest even when the label stays the same.

### How the ESP32 reads the note

In [`app_main.c`](main/app_main.c), `app_main()` initializes the crypto library, persistent storage (NVS), serial console and GPIOs. It reconciles the boot records, then calls `ota_manager_init()` with three certificate/key pointers and a function named `mqtt_publish_ota_status`. Passing a function this way gives the manager a **callback** it can use to send JSON through the app's existing MQTT client.

When the broker connects, `mqtt_event_handler()` subscribes to `led/control` at QoS 0 and `led/ota/command` at QoS 1. On `MQTT_EVENT_DATA` it compares the topic length and contents before handing the message to the right function.

```mermaid
flowchart TD
    msg["MQTT_EVENT_DATA"] --> topic{"Which topic?"}
    topic -->|led/control| led["handle_mqtt_command"]
    led --> light["Change the LED as before"]
    topic -->|led/ota/command| parse["ota_manager_handle_command"]
    parse --> action{"Which request?"}
    action -->|INFO or STATUS| info["Read slot records and reply"]
    action -->|ROLLBACK| back["Check the other slot"]
    action -->|Update| check["Check URL and digest"]
    check -->|Accepted and idle| worker["Start the HTTPS worker"]
    check -->|Invalid or busy| fail["Publish ota_error"]
    style worker fill:#dbeafe,stroke:#2563eb,color:#1e3a8a
    style fail fill:#fee2e2,stroke:#b91c1c,color:#7f1d1d
```

In [`ota_manager_handle_command()`](main/ota_manager.c#L739), a local `char payload[512]` holds up to **511 bytes** plus the terminating zero. The MQTT buffer grew from 1,024 to 2,048 bytes, but this smaller limit still applies. Long input gets truncated. Keep the request short and flat.

| Input on the command topic | Code path |
|---|---|
| `INFO`, `STATUS`, `{"cmd":"info"}` or `{"cmd":"status"}` | `ota_manager_publish_info()` reads the current state. This works even during a download. |
| `ROLLBACK` or `{"cmd":"rollback"}` | `handle_remote_rollback()` tries to select the other confirmed slot. |
| `{"cmd":"update", ...}` or a JSON object with a URL and no `cmd` | Parse the update fields, then try to start one worker. |
| Blank input, an unknown command or an invalid field | Blank input is ignored. Unrecognized commands and failed required-field checks produce a parse error. |

The parser trims surrounding whitespace. Command values are case-insensitive. Field names such as `url` are case-sensitive. `json_extract_string()` scans for quoted string properties and handles simple escapes. It doesn't validate an entire JSON document.

- `url` must start with `https://` and fit in 256 bytes including the terminator.
- `sha256` is required by default. `parse_hex_sha256()` turns 64 hexadecimal characters into 32 bytes. For example, `6c` becomes one byte by shifting `6` left four bits and combining it with `c`. An invalid character fails before a download begins.
- `version` is an optional label. The Python tool sends up to 31 characters. Use short ASCII labels to fit the board's 32-byte field. If the label is empty, the worker uses the image's built-in version, then `ota-v5` as a fallback.

#### Why launch a worker?

If the MQTT callback downloaded the entire file itself, it would be busy when other messages arrived. The callback instead reserves the job and starts a FreeRTOS task. These lines from [the end of the handler](main/ota_manager.c#L827) run after the checks.

```c
s_ota_in_progress = true;
s_active_req = req;
xSemaphoreGive(s_state_mutex);

BaseType_t ok = xTaskCreate(ota_worker_task, "https_ota", OTA_TASK_STACK_SIZE,
                            NULL, OTA_TASK_PRIORITY, NULL);
```

The **mutex** lets one caller at a time inspect and reserve the shared job. The structure assignment copies the URL, label and digest out of the callback's local variables. The code then releases the mutex before creating the task. The worker has a 10,240-byte stack, priority 5 and static scratch buffers it can reuse because only one update runs at a time.

A second update and a remote rollback are refused while the worker is active. A task creation failure clears the busy flag. The main loop still polls the serial console and tries to publish pending integrity results. It skips its regular five-second GPIO measurement during OTA. The LED command handler remains available while MQTT is connected.
