#include <Arduino.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>

// Minimal sample application for testing v4 UART bootloader flashing, validation, and switching.
// Runs from the separate 'app' (ota_0 @ 0x90000) memory region.

constexpr int LED_PIN      = 2;
constexpr int VGND_PIN     = 18;
constexpr int BOOT_BTN_PIN = 0;

constexpr unsigned long BLINK_INTERVAL_MS     = 500;
constexpr unsigned long HEARTBEAT_INTERVAL_MS = 2000;
constexpr unsigned long BOOT_BTN_HOLD_MS      = 2000;

unsigned long lastBlinkMs     = 0;
unsigned long lastHeartbeatMs = 0;
unsigned long bootBtnPressMs  = 0;
bool ledState                 = false;

void enterBootloader() {
  const esp_partition_t* factory = esp_partition_find_first(
      ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
  if (factory == nullptr) {
    Serial.println("[TEST_APP] ERROR: Bootloader (factory) partition not found.");
    Serial.flush();
    return;
  }
  Serial.println("[TEST_APP] Switching boot target to UART bootloader (factory @ 0x10000)...");
  Serial.flush();
  esp_ota_set_boot_partition(factory);
  delay(100);
  esp_restart();
}

void checkBootloaderTrigger() {
  static char cmdBuf[32];
  static size_t cmdLen = 0;

  while (Serial.available()) {
    int raw = Serial.read();
    if (raw < 0) {
      break;
    }
    char c = static_cast<char>(raw);
    if (c == '\r' || c == '\n') {
      if (cmdLen > 0) {
        cmdBuf[cmdLen] = '\0';
        String cmd(cmdBuf);
        cmd.trim();
        cmdLen = 0;
        if (cmd.equalsIgnoreCase("BOOTLOAD") || cmd.equalsIgnoreCase("UPDATE")) {
          enterBootloader();
        }
      }
    } else if (c >= 0x20 && c <= 0x7E && cmdLen < sizeof(cmdBuf) - 1) {
      cmdBuf[cmdLen++] = c;
    }
  }

  if (digitalRead(BOOT_BTN_PIN) == LOW) {
    if (bootBtnPressMs == 0) {
      bootBtnPressMs = millis();
    } else if (millis() - bootBtnPressMs >= BOOT_BTN_HOLD_MS) {
      enterBootloader();
    }
  } else {
    bootBtnPressMs = 0;
  }
}

void setup() {
  pinMode(LED_PIN, OUTPUT);
  pinMode(VGND_PIN, OUTPUT_OPEN_DRAIN);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  digitalWrite(VGND_PIN, LOW);
  digitalWrite(LED_PIN, LOW);

  Serial.begin(115200);
  delay(300);

  const esp_partition_t* running = esp_ota_get_running_partition();
  Serial.println();
  Serial.println("=== ESP32 v4 Sample Test Application (test_app) ===");
  if (running != nullptr) {
    Serial.printf("[TEST_APP] Running from partition '%s' @ 0x%06X (%u KB)\n",
                  running->label, running->address, running->size / 1024U);
  }
  Serial.println("[TEST_APP] Send BOOTLOAD over UART (or hold BOOT button 2s) to re-enter bootloader.");
  Serial.flush();
}

void loop() {
  checkBootloaderTrigger();

  unsigned long now = millis();
  if (now - lastBlinkMs >= BLINK_INTERVAL_MS) {
    lastBlinkMs = now;
    ledState = !ledState;
    digitalWrite(VGND_PIN, LOW);
    digitalWrite(LED_PIN, ledState ? HIGH : LOW);
  }

  if (now - lastHeartbeatMs >= HEARTBEAT_INTERVAL_MS) {
    lastHeartbeatMs = now;
    const esp_partition_t* running = esp_ota_get_running_partition();
    Serial.printf("[TEST_APP] Alive | partition=%s @ 0x%06X | LED=%s | uptime=%lu s\n",
                  running ? running->label : "?",
                  running ? running->address : 0U,
                  ledState ? "ON" : "OFF",
                  now / 1000UL);
  }
}
