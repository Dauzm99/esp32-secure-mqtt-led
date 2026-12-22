#pragma once

#include <stdint.h>
#include <stddef.h>

namespace BootProto {

// Frame synchronization bytes: [0xAA][0x55][TYPE:1][SEQ:2 LE][LEN:2 LE][PAYLOAD:LEN][CRC32:4 LE]
constexpr uint8_t  SYNC0            = 0xAA;
constexpr uint8_t  SYNC1            = 0x55;
constexpr uint8_t  PROTO_VERSION    = 1;
constexpr uint16_t MAX_PAYLOAD_SIZE = 1024;
constexpr uint32_t UART_BAUD        = 115200;

constexpr const char* BOOTLOADER_VERSION = "v4-boot-1.0";

// Partition metadata magic ("V4BM" in little-endian)
constexpr uint32_t BOOT_META_MAGIC   = 0x4D423456UL;
constexpr uint32_t BOOT_META_VERSION = 1UL;
constexpr uint8_t  BOOT_META_SUBTYPE = 0x40;

// Host -> Bootloader command packet types
enum PacketType : uint8_t {
  CMD_PING     = 0x01,  // Handshake + query memory regions
  CMD_BEGIN    = 0x02,  // Start firmware flash session (BeginPayload)
  CMD_DATA     = 0x03,  // Firmware binary chunk (1..MAX_PAYLOAD_SIZE bytes)
  CMD_END      = 0x04,  // Finalize write, validate flash readback + ESP32 image, store metadata
  CMD_BOOT     = 0x05,  // Validate stored app and reboot into application partition
  CMD_ABORT    = 0x06,  // Abort active transfer safely without modifying boot target
  CMD_GET_INFO = 0x07,  // Query currently stored BootMetadata

  // Bootloader -> Host response packet types
  RESP_ACK     = 0x80,  // Command accepted (optional payload)
  RESP_PONG    = 0x81,  // Handshake reply (PongPayload)
  RESP_INFO    = 0x82,  // Stored application metadata reply (InfoPayload)
  RESP_NAK     = 0x8F,  // Command rejected (NakPayload)
};

// Error codes returned inside RESP_NAK
enum ErrorCode : uint8_t {
  ERR_OK              = 0x00,
  ERR_BAD_CRC         = 0x01,  // Packet CRC32 mismatch
  ERR_BAD_SEQ         = 0x02,  // Unexpected packet sequence number
  ERR_TOO_LARGE       = 0x03,  // Firmware exceeds app partition size or payload too large
  ERR_BAD_STATE       = 0x04,  // Command invalid in current bootloader state
  ERR_FLASH_ERASE     = 0x05,  // Flash partition erase / esp_ota_begin failed
  ERR_FLASH_WRITE     = 0x06,  // Flash write / esp_ota_write failed
  ERR_SIZE_MISMATCH   = 0x07,  // Written byte count != declared image_size
  ERR_IMAGE_INVALID   = 0x08,  // ESP32 image header / esp_ota_end verification failed
  ERR_CRC_MISMATCH    = 0x09,  // Flash readback CRC32 mismatch
  ERR_SHA256_MISMATCH = 0x0A,  // Flash readback SHA-256 mismatch
  ERR_META_WRITE      = 0x0B,  // Failed to persist BootMetadata partition
  ERR_SET_BOOT        = 0x0C,  // Failed to switch active boot partition
  ERR_NO_VALID_APP    = 0x0D,  // No valid application image in app partition
  ERR_UNKNOWN_CMD     = 0x0E,  // Unrecognized command type
  ERR_BAD_PAYLOAD     = 0x0F,  // Malformed payload length
};

// Validation flags returned in VerifyResultPayload
constexpr uint32_t VALID_FLAG_SIZE      = (1UL << 0);
constexpr uint32_t VALID_FLAG_ESP_IMAGE = (1UL << 1);
constexpr uint32_t VALID_FLAG_CRC32     = (1UL << 2);
constexpr uint32_t VALID_FLAG_SHA256    = (1UL << 3);
constexpr uint32_t VALID_FLAG_METADATA  = (1UL << 4);
constexpr uint32_t VALID_FLAG_BOOT_SET  = (1UL << 5);

struct __attribute__((packed)) FrameHeader {
  uint8_t  type;
  uint16_t seq;
  uint16_t len;
};

struct __attribute__((packed)) PongPayload {
  uint8_t  proto_version;
  uint8_t  app_valid;
  uint16_t max_chunk_size;
  uint32_t boot_addr;
  uint32_t boot_size;
  uint32_t app_addr;
  uint32_t app_size;
  uint32_t uart_baud;
  char     boot_version[16];
};

struct __attribute__((packed)) BeginPayload {
  uint32_t image_size;
  uint32_t image_crc32;
  uint8_t  image_sha256[32];
  char     fw_version[32];
};

struct __attribute__((packed)) VerifyResultPayload {
  uint32_t bytes_verified;
  uint32_t computed_crc32;
  uint32_t validation_flags;
};

struct __attribute__((packed)) NakPayload {
  uint8_t  err_code;
  uint8_t  reserved;
  uint16_t expected_seq;
};

struct __attribute__((packed)) BootMetadata {
  uint32_t magic;
  uint32_t struct_version;
  uint32_t app_size;
  uint32_t app_crc32;
  uint8_t  app_sha256[32];
  char     fw_version[32];
  uint8_t  valid;
  uint8_t  reserved[3];
  uint32_t meta_crc32;
};

struct __attribute__((packed)) InfoPayload {
  uint8_t  app_valid;
  uint8_t  reserved[3];
  uint32_t app_size;
  uint32_t app_crc32;
  uint8_t  app_sha256[32];
  char     fw_version[32];
};

// Standard IEEE 802.3 CRC-32 (matches Python zlib.crc32)
inline uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len) {
  crc = ~crc;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) {
      uint32_t mask = -(crc & 1U);
      crc = (crc >> 1) ^ (0xEDB88320UL & mask);
    }
  }
  return ~crc;
}

inline uint32_t crc32Calc(const uint8_t* data, size_t len) {
  return crc32Update(0UL, data, len);
}

inline uint32_t computeMetaCrc(const BootMetadata& meta) {
  return crc32Calc(reinterpret_cast<const uint8_t*>(&meta),
                   offsetof(BootMetadata, meta_crc32));
}

}  // namespace BootProto
