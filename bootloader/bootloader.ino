#include <Arduino.h>
#include <string.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <mbedtls/sha256.h>
#include "protocol.h"

using namespace BootProto;

namespace {

// Hardware pins (compatible with the v3 3-pin LED circuit and ESP32 DevKit BOOT button)
constexpr int LED_PIN      = 2;
constexpr int VGND_PIN     = 18;
constexpr int BOOT_BTN_PIN = 0;

// Timing parameters
constexpr unsigned long AUTO_BOOT_WAIT_MS = 5000;  // Wait window for UART host handshake when a valid app exists
constexpr unsigned long FRAME_TIMEOUT_MS  = 1500;  // Per-frame inter-byte timeout
constexpr size_t        FLASH_VERIFY_BUF  = 4096;  // 4 KB chunk size for flash read-back verification

// Partition handles resolved from custom partitions.csv
const esp_partition_t* g_bootPart = nullptr;  // factory  @ 0x10000
const esp_partition_t* g_appPart  = nullptr;  // ota_0    @ 0x90000
const esp_partition_t* g_metaPart = nullptr;  // boot_meta @ 0x290000

// Bootloader session state
bool              g_stayInBootloader = false;
bool              g_hostConnected    = false;  // Suppresses ASCII logs once binary host protocol starts
bool              g_transferActive   = false;
bool              g_appValidated     = false;
esp_ota_handle_t  g_otaHandle        = 0;
BeginPayload      g_activeBegin      = {};
uint32_t          g_bytesWritten     = 0;
uint16_t          g_expectedSeq      = 0;
bool              g_hasWrittenPacket = false;
uint16_t          g_lastWrittenSeq   = 0;
unsigned long     g_bootStartMs      = 0;
unsigned long     g_lastLedToggleMs  = 0;
bool              g_ledState         = false;

// Binary packet RX state machine
enum RxState : uint8_t {
  RX_WAIT_SYNC0,
  RX_WAIT_SYNC1,
  RX_READ_HEADER,
  RX_READ_PAYLOAD,
  RX_READ_CRC,
};

RxState       g_rxState = RX_WAIT_SYNC0;
FrameHeader   g_rxHeader = {};
uint8_t       g_rxHeaderBuf[sizeof(FrameHeader)] = {};
uint8_t       g_rxPayload[MAX_PAYLOAD_SIZE] = {};
uint8_t       g_rxCrcBuf[4] = {};
size_t        g_rxPos = 0;
unsigned long g_rxLastByteMs = 0;

uint8_t g_verifyBuf[FLASH_VERIFY_BUF];

void setLed(bool on) {
  g_ledState = on;
  digitalWrite(VGND_PIN, LOW);
  digitalWrite(LED_PIN, on ? HIGH : LOW);
}

void bootLog(const char* msg) {
  if (!g_hostConnected) {
    Serial.println(msg);
    Serial.flush();
  }
}

void sendFrame(uint8_t type, uint16_t seq, const void* payload, uint16_t len) {
  FrameHeader hdr;
  hdr.type = type;
  hdr.seq  = seq;
  hdr.len  = len;

  uint32_t crc = crc32Update(0UL, reinterpret_cast<const uint8_t*>(&hdr), sizeof(hdr));
  if (len > 0 && payload != nullptr) {
    crc = crc32Update(crc, reinterpret_cast<const uint8_t*>(payload), len);
  }

  const uint8_t sync[2] = {SYNC0, SYNC1};
  Serial.write(sync, sizeof(sync));
  Serial.write(reinterpret_cast<const uint8_t*>(&hdr), sizeof(hdr));
  if (len > 0 && payload != nullptr) {
    Serial.write(reinterpret_cast<const uint8_t*>(payload), len);
  }
  Serial.write(reinterpret_cast<const uint8_t*>(&crc), sizeof(crc));
  Serial.flush();
}

void sendAck(uint16_t seq, const void* payload = nullptr, uint16_t len = 0) {
  sendFrame(RESP_ACK, seq, payload, len);
}

void sendNak(uint16_t seq, ErrorCode err, uint16_t expectedSeq = 0) {
  NakPayload nak;
  nak.err_code     = static_cast<uint8_t>(err);
  nak.reserved     = 0;
  nak.expected_seq = expectedSeq;
  sendFrame(RESP_NAK, seq, &nak, sizeof(nak));
}

void abortActiveTransfer() {
  if (g_transferActive) {
    esp_ota_abort(g_otaHandle);
    g_otaHandle = 0;
    g_transferActive = false;
  }
  g_bytesWritten = 0;
  g_expectedSeq = 0;
  g_hasWrittenPacket = false;
  g_lastWrittenSeq = 0;
}

bool readBootMetadata(BootMetadata& meta) {
  memset(&meta, 0, sizeof(meta));
  if (g_metaPart == nullptr) {
    return false;
  }
  if (esp_partition_read(g_metaPart, 0, &meta, sizeof(meta)) != ESP_OK) {
    return false;
  }
  if (meta.magic != BOOT_META_MAGIC || meta.struct_version != BOOT_META_VERSION || meta.valid != 1) {
    return false;
  }
  return meta.meta_crc32 == computeMetaCrc(meta);
}

bool invalidateBootMetadata() {
  if (g_metaPart == nullptr) {
    return false;
  }
  return esp_partition_erase_range(g_metaPart, 0, 4096) == ESP_OK;
}

bool saveBootMetadata(const BootMetadata& meta) {
  if (g_metaPart == nullptr) {
    return false;
  }
  if (esp_partition_erase_range(g_metaPart, 0, 4096) != ESP_OK) {
    return false;
  }
  return esp_partition_write(g_metaPart, 0, &meta, sizeof(meta)) == ESP_OK;
}

// Reads back the entire written application image directly from the app flash partition
// and independently verifies ESP32 header magic, IEEE CRC-32, and SHA-256.
ErrorCode verifyAppFlash(uint32_t expectedSize,
                         uint32_t expectedCrc32,
                         const uint8_t expectedSha256[32],
                         uint32_t* outComputedCrc = nullptr) {
  if (g_appPart == nullptr || expectedSize <= 24 || expectedSize > g_appPart->size) {
    return ERR_SIZE_MISMATCH;
  }

  mbedtls_sha256_context shaCtx;
  mbedtls_sha256_init(&shaCtx);
  mbedtls_sha256_starts(&shaCtx, 0);  // 0 = SHA-256

  uint32_t runningCrc = 0;
  uint32_t offset = 0;
  bool headerChecked = false;

  while (offset < expectedSize) {
    size_t toRead = expectedSize - offset;
    if (toRead > sizeof(g_verifyBuf)) {
      toRead = sizeof(g_verifyBuf);
    }

    if (esp_partition_read(g_appPart, offset, g_verifyBuf, toRead) != ESP_OK) {
      mbedtls_sha256_free(&shaCtx);
      return ERR_IMAGE_INVALID;
    }

    if (!headerChecked) {
      // ESP32 app image header starts with magic 0xE9 and 1..16 segments
      uint8_t magic = g_verifyBuf[0];
      uint8_t segCount = g_verifyBuf[1];
      if (magic != 0xE9 || segCount == 0 || segCount > 16) {
        mbedtls_sha256_free(&shaCtx);
        return ERR_IMAGE_INVALID;
      }
      headerChecked = true;
    }

    runningCrc = crc32Update(runningCrc, g_verifyBuf, toRead);
    mbedtls_sha256_update(&shaCtx, g_verifyBuf, toRead);
    offset += toRead;

    if ((offset & 0x3FFFU) == 0) {
      yield();
    }
  }

  uint8_t computedSha256[32];
  mbedtls_sha256_finish(&shaCtx, computedSha256);
  mbedtls_sha256_free(&shaCtx);

  if (outComputedCrc != nullptr) {
    *outComputedCrc = runningCrc;
  }

  if (runningCrc != expectedCrc32) {
    return ERR_CRC_MISMATCH;
  }
  if (memcmp(computedSha256, expectedSha256, 32) != 0) {
    return ERR_SHA256_MISMATCH;
  }
  return ERR_OK;
}

bool validateStoredApp(BootMetadata* outMeta = nullptr) {
  BootMetadata meta;
  if (!readBootMetadata(meta)) {
    return false;
  }
  ErrorCode rc = verifyAppFlash(meta.app_size, meta.app_crc32, meta.app_sha256);
  if (rc != ERR_OK) {
    return false;
  }
  if (outMeta != nullptr) {
    *outMeta = meta;
  }
  return true;
}

void bootApplicationNow() {
  if (g_appPart == nullptr) {
    return;
  }
  if (esp_ota_set_boot_partition(g_appPart) != ESP_OK) {
    bootLog("[BOOT] ERROR: Failed to set active boot partition.");
    g_stayInBootloader = true;
    return;
  }
  bootLog("[BOOT] Application validated. Jumping to app partition (0x90000)...");
  setLed(false);
  Serial.flush();
  delay(120);
  esp_restart();
}

void handlePing(uint16_t seq) {
  g_hostConnected = true;
  g_stayInBootloader = true;

  PongPayload pong;
  memset(&pong, 0, sizeof(pong));
  pong.proto_version  = PROTO_VERSION;
  pong.app_valid      = g_appValidated ? 1 : 0;
  pong.max_chunk_size = MAX_PAYLOAD_SIZE;
  pong.boot_addr      = g_bootPart ? g_bootPart->address : 0;
  pong.boot_size      = g_bootPart ? g_bootPart->size : 0;
  pong.app_addr       = g_appPart ? g_appPart->address : 0;
  pong.app_size       = g_appPart ? g_appPart->size : 0;
  pong.uart_baud      = UART_BAUD;
  strncpy(pong.boot_version, BOOTLOADER_VERSION, sizeof(pong.boot_version) - 1);

  sendFrame(RESP_PONG, seq, &pong, sizeof(pong));
}

void handleGetInfo(uint16_t seq) {
  g_hostConnected = true;
  g_stayInBootloader = true;

  InfoPayload info;
  memset(&info, 0, sizeof(info));

  BootMetadata meta;
  if (validateStoredApp(&meta)) {
    g_appValidated = true;
    info.app_valid = 1;
    info.app_size  = meta.app_size;
    info.app_crc32 = meta.app_crc32;
    memcpy(info.app_sha256, meta.app_sha256, 32);
    memcpy(info.fw_version, meta.fw_version, sizeof(info.fw_version));
  } else {
    g_appValidated = false;
    info.app_valid = 0;
  }

  sendFrame(RESP_INFO, seq, &info, sizeof(info));
}

void handleBegin(uint16_t seq, const uint8_t* payload, uint16_t len) {
  g_hostConnected = true;
  g_stayInBootloader = true;

  if (len != sizeof(BeginPayload)) {
    sendNak(seq, ERR_BAD_PAYLOAD, 0);
    return;
  }
  if (g_appPart == nullptr) {
    sendNak(seq, ERR_BAD_STATE, 0);
    return;
  }

  abortActiveTransfer();

  BeginPayload req;
  memcpy(&req, payload, sizeof(req));
  req.fw_version[sizeof(req.fw_version) - 1] = '\0';

  if (req.image_size <= 24 || req.image_size > g_appPart->size) {
    sendNak(seq, ERR_TOO_LARGE, 0);
    return;
  }

  // Invalidate previous metadata first so an interrupted flash cannot boot a partial image
  invalidateBootMetadata();
  g_appValidated = false;

#ifdef OTA_WITH_SEQUENTIAL_WRITES
  // Erase flash sectors lazily as chunks arrive so CMD_BEGIN returns immediately even for 2 MB apps
  esp_err_t err = esp_ota_begin(g_appPart, OTA_WITH_SEQUENTIAL_WRITES, &g_otaHandle);
#else
  esp_err_t err = esp_ota_begin(g_appPart, req.image_size, &g_otaHandle);
#endif
  if (err != ESP_OK) {
    sendNak(seq, ERR_FLASH_ERASE, 0);
    return;
  }

  g_activeBegin      = req;
  g_transferActive   = true;
  g_bytesWritten     = 0;
  g_expectedSeq      = 0;
  g_hasWrittenPacket = false;
  g_lastWrittenSeq   = 0;

  sendAck(seq);
}

void handleData(uint16_t seq, const uint8_t* payload, uint16_t len) {
  if (!g_transferActive) {
    sendNak(seq, ERR_BAD_STATE, g_expectedSeq);
    return;
  }
  if (len == 0 || len > MAX_PAYLOAD_SIZE) {
    sendNak(seq, ERR_BAD_PAYLOAD, g_expectedSeq);
    return;
  }

  // Idempotent duplicate handling if host missed our previous ACK and retransmitted
  if (g_hasWrittenPacket && seq == g_lastWrittenSeq) {
    sendAck(seq);
    return;
  }

  if (seq != g_expectedSeq) {
    sendNak(seq, ERR_BAD_SEQ, g_expectedSeq);
    return;
  }

  if (g_bytesWritten + len > g_activeBegin.image_size) {
    sendNak(seq, ERR_TOO_LARGE, g_expectedSeq);
    return;
  }

  esp_err_t err = esp_ota_write(g_otaHandle, payload, len);
  if (err != ESP_OK) {
    abortActiveTransfer();
    sendNak(seq, ERR_FLASH_WRITE, g_expectedSeq);
    return;
  }

  g_bytesWritten     += len;
  g_lastWrittenSeq    = seq;
  g_hasWrittenPacket  = true;
  g_expectedSeq       = static_cast<uint16_t>(g_expectedSeq + 1);

  // Toggle LED every 8 packets for visual transfer progress
  if ((seq & 0x07U) == 0) {
    setLed(!g_ledState);
  }

  sendAck(seq);
}

void handleEnd(uint16_t seq) {
  if (!g_transferActive) {
    sendNak(seq, ERR_BAD_STATE, g_expectedSeq);
    return;
  }

  uint32_t flags = 0;

  // 1. Exact transfer length check
  if (g_bytesWritten != g_activeBegin.image_size) {
    abortActiveTransfer();
    sendNak(seq, ERR_SIZE_MISMATCH, g_expectedSeq);
    return;
  }
  flags |= VALID_FLAG_SIZE;

  // 2. Finalize OTA handle & invoke ESP-IDF esp_image_verify (magic, segments, checksum, SHA)
  esp_err_t endErr = esp_ota_end(g_otaHandle);
  g_otaHandle = 0;
  g_transferActive = false;
  if (endErr != ESP_OK) {
    sendNak(seq, ERR_IMAGE_INVALID, g_expectedSeq);
    return;
  }
  flags |= VALID_FLAG_ESP_IMAGE;

  // 3. Independent flash read-back verification (CRC-32 + SHA-256 directly from app partition)
  uint32_t computedCrc = 0;
  ErrorCode vErr = verifyAppFlash(g_activeBegin.image_size,
                                  g_activeBegin.image_crc32,
                                  g_activeBegin.image_sha256,
                                  &computedCrc);
  if (vErr != ERR_OK) {
    sendNak(seq, vErr, g_expectedSeq);
    return;
  }
  flags |= (VALID_FLAG_CRC32 | VALID_FLAG_SHA256);

  // 4. Persist CRC32-protected BootMetadata into dedicated boot_meta partition
  BootMetadata meta;
  memset(&meta, 0, sizeof(meta));
  meta.magic          = BOOT_META_MAGIC;
  meta.struct_version = BOOT_META_VERSION;
  meta.app_size       = g_activeBegin.image_size;
  meta.app_crc32      = g_activeBegin.image_crc32;
  memcpy(meta.app_sha256, g_activeBegin.image_sha256, 32);
  memcpy(meta.fw_version, g_activeBegin.fw_version, sizeof(meta.fw_version));
  meta.fw_version[sizeof(meta.fw_version) - 1] = '\0';
  meta.valid          = 1;
  meta.meta_crc32     = computeMetaCrc(meta);

  if (!saveBootMetadata(meta)) {
    sendNak(seq, ERR_META_WRITE, g_expectedSeq);
    return;
  }
  flags |= VALID_FLAG_METADATA;

  // 5. Switch active boot partition to validated app partition (ota_0)
  if (esp_ota_set_boot_partition(g_appPart) != ESP_OK) {
    sendNak(seq, ERR_SET_BOOT, g_expectedSeq);
    return;
  }
  flags |= VALID_FLAG_BOOT_SET;
  g_appValidated = true;

  VerifyResultPayload result;
  result.bytes_verified   = g_activeBegin.image_size;
  result.computed_crc32   = computedCrc;
  result.validation_flags = flags;
  sendAck(seq, &result, sizeof(result));
}

void handleBoot(uint16_t seq) {
  g_hostConnected = true;
  if (g_transferActive) {
    sendNak(seq, ERR_BAD_STATE, g_expectedSeq);
    return;
  }
  if (!g_appValidated && !validateStoredApp()) {
    sendNak(seq, ERR_NO_VALID_APP, 0);
    return;
  }
  if (esp_ota_set_boot_partition(g_appPart) != ESP_OK) {
    sendNak(seq, ERR_SET_BOOT, 0);
    return;
  }

  sendAck(seq);
  setLed(false);
  Serial.flush();
  delay(150);
  esp_restart();
}

void handleAbort(uint16_t seq) {
  g_hostConnected = true;
  g_stayInBootloader = true;
  abortActiveTransfer();
  sendAck(seq);
}

void dispatchFrame(const FrameHeader& hdr, const uint8_t* payload) {
  switch (hdr.type) {
    case CMD_PING:
      handlePing(hdr.seq);
      break;
    case CMD_BEGIN:
      handleBegin(hdr.seq, payload, hdr.len);
      break;
    case CMD_DATA:
      handleData(hdr.seq, payload, hdr.len);
      break;
    case CMD_END:
      handleEnd(hdr.seq);
      break;
    case CMD_BOOT:
      handleBoot(hdr.seq);
      break;
    case CMD_ABORT:
      handleAbort(hdr.seq);
      break;
    case CMD_GET_INFO:
      handleGetInfo(hdr.seq);
      break;
    default:
      sendNak(hdr.seq, ERR_UNKNOWN_CMD, g_expectedSeq);
      break;
  }
}

void pollUartFrames() {
  unsigned long now = millis();
  if (g_rxState != RX_WAIT_SYNC0 && (now - g_rxLastByteMs >= FRAME_TIMEOUT_MS)) {
    g_rxState = RX_WAIT_SYNC0;
    g_rxPos = 0;
  }

  while (Serial.available()) {
    int raw = Serial.read();
    if (raw < 0) {
      break;
    }
    uint8_t b = static_cast<uint8_t>(raw);
    g_rxLastByteMs = millis();

    switch (g_rxState) {
      case RX_WAIT_SYNC0:
        if (b == SYNC0) {
          g_rxState = RX_WAIT_SYNC1;
        }
        break;

      case RX_WAIT_SYNC1:
        if (b == SYNC1) {
          g_rxState = RX_READ_HEADER;
          g_rxPos = 0;
        } else if (b != SYNC0) {
          g_rxState = RX_WAIT_SYNC0;
        }
        break;

      case RX_READ_HEADER:
        g_rxHeaderBuf[g_rxPos++] = b;
        if (g_rxPos == sizeof(FrameHeader)) {
          memcpy(&g_rxHeader, g_rxHeaderBuf, sizeof(FrameHeader));
          if (g_rxHeader.len > MAX_PAYLOAD_SIZE) {
            sendNak(g_rxHeader.seq, ERR_TOO_LARGE, g_expectedSeq);
            g_rxState = RX_WAIT_SYNC0;
            g_rxPos = 0;
          } else if (g_rxHeader.len == 0) {
            g_rxState = RX_READ_CRC;
            g_rxPos = 0;
          } else {
            g_rxState = RX_READ_PAYLOAD;
            g_rxPos = 0;
          }
        }
        break;

      case RX_READ_PAYLOAD:
        g_rxPayload[g_rxPos++] = b;
        if (g_rxPos == g_rxHeader.len) {
          g_rxState = RX_READ_CRC;
          g_rxPos = 0;
        }
        break;

      case RX_READ_CRC:
        g_rxCrcBuf[g_rxPos++] = b;
        if (g_rxPos == 4) {
          uint32_t rxCrc = 0;
          memcpy(&rxCrc, g_rxCrcBuf, sizeof(rxCrc));

          uint32_t calcCrc = crc32Update(0UL, g_rxHeaderBuf, sizeof(FrameHeader));
          if (g_rxHeader.len > 0) {
            calcCrc = crc32Update(calcCrc, g_rxPayload, g_rxHeader.len);
          }

          g_rxState = RX_WAIT_SYNC0;
          g_rxPos = 0;

          if (rxCrc != calcCrc) {
            sendNak(g_rxHeader.seq, ERR_BAD_CRC, g_expectedSeq);
          } else {
            dispatchFrame(g_rxHeader, g_rxPayload);
          }
        }
        break;
    }
  }
}

}  // namespace

void setup() {
  pinMode(LED_PIN, OUTPUT);
  pinMode(VGND_PIN, OUTPUT_OPEN_DRAIN);
  pinMode(BOOT_BTN_PIN, INPUT_PULLUP);
  setLed(true);

  Serial.setRxBufferSize(4096);
  Serial.begin(UART_BAUD);
  delay(150);

  g_bootPart = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr);
  g_appPart  = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
  g_metaPart = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                        static_cast<esp_partition_subtype_t>(BOOT_META_SUBTYPE),
                                        "boot_meta");

  Serial.println();
  Serial.printf("[BOOT] ESP32 Minimal UART Bootloader (%s)\n", BOOTLOADER_VERSION);
  if (g_bootPart && g_appPart) {
    Serial.printf("[BOOT] Bootloader region : %-10s @ 0x%06X (%u KB)\n",
                  g_bootPart->label, g_bootPart->address, g_bootPart->size / 1024U);
    Serial.printf("[BOOT] Application region: %-10s @ 0x%06X (%u KB)\n",
                  g_appPart->label, g_appPart->address, g_appPart->size / 1024U);
  } else {
    Serial.println("[BOOT] ERROR: Custom partition table missing bootloader/app regions!");
  }

  BootMetadata meta;
  g_appValidated = validateStoredApp(&meta);
  bool bootBtnHeld = (digitalRead(BOOT_BTN_PIN) == LOW);

  if (bootBtnHeld) {
    g_stayInBootloader = true;
    Serial.println("[BOOT] BOOT button held -> staying in UART update mode.");
  } else if (g_appValidated) {
    Serial.printf("[BOOT] Valid app detected: '%s' (%u bytes, CRC32=0x%08X)\n",
                  meta.fw_version, meta.app_size, meta.app_crc32);
    Serial.printf("[BOOT] Waiting %lu ms for Python UART host (or auto-booting app)...\n",
                  AUTO_BOOT_WAIT_MS);
  } else {
    g_stayInBootloader = true;
    Serial.println("[BOOT] No valid application found -> waiting for UART firmware packets...");
  }
  Serial.flush();

  g_bootStartMs = millis();
  g_lastLedToggleMs = g_bootStartMs;
}

void loop() {
  pollUartFrames();

  unsigned long now = millis();

  // Hold BOOT button during wait window to latch into bootloader mode
  if (!g_stayInBootloader && digitalRead(BOOT_BTN_PIN) == LOW) {
    g_stayInBootloader = true;
    bootLog("[BOOT] BOOT button pressed -> latched in UART update mode.");
  }

  // If a validated app is present and no host handshake arrived during the boot window, execute it
  if (!g_stayInBootloader && g_appValidated && (now - g_bootStartMs >= AUTO_BOOT_WAIT_MS)) {
    bootApplicationNow();
  }

  // Heartbeat LED indicator when not actively streaming packets
  if (!g_transferActive) {
    unsigned long interval = g_stayInBootloader ? 500 : 150;
    if (now - g_lastLedToggleMs >= interval) {
      g_lastLedToggleMs = now;
      setLed(!g_ledState);
    }
  }
}
