#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Frame synchronization bytes:
// [0xAA][0x55][TYPE:1][SEQ:2 LE][LEN:2 LE][PAYLOAD:LEN][CRC32:4 LE]
#define BOOT_PROTO_SYNC0            0xAAU
#define BOOT_PROTO_SYNC1            0x55U
#define BOOT_PROTO_VERSION          2U
#define BOOT_PROTO_MAX_PAYLOAD_SIZE 1024U
#define BOOT_PROTO_UART_BAUD        115200U

#define BOOT_PROTO_BOOTLOADER_VER   "v4.1-ab-1.0"

// Partition metadata magic ("V4BM" in little-endian), v2 = A/B dual-slot round-robin
#define BOOT_META_MAGIC             0x4D423456UL
#define BOOT_META_VERSION           2UL
#define BOOT_META_SUBTYPE           0x40U
#define BOOT_SLOT_NONE              0xFFU

// Host -> Bootloader command packet types
typedef enum {
    CMD_PING     = 0x01,  // Handshake + query bootloader & A/B slot regions
    CMD_BEGIN    = 0x02,  // Start firmware flash into the inactive A/B slot
    CMD_DATA     = 0x03,  // Firmware binary chunk (1..BOOT_PROTO_MAX_PAYLOAD_SIZE bytes)
    CMD_END      = 0x04,  // Finalize write, validate flash read-back + ESP32 image, update A/B metadata
    CMD_BOOT     = 0x05,  // Validate active slot and reboot into it (probation if unconfirmed)
    CMD_ABORT    = 0x06,  // Abort active transfer safely without touching backup slot
    CMD_GET_INFO = 0x07,  // Query full A/B metadata for both app_0 and app_1
    CMD_ROLLBACK = 0x08,  // Switch active slot to the backup A/B slot and reboot

    // Bootloader -> Host response packet types
    RESP_ACK     = 0x80,  // Command accepted (optional payload)
    RESP_PONG    = 0x81,  // Handshake reply (boot_pong_payload_t)
    RESP_INFO    = 0x82,  // Full A/B slot metadata reply (boot_info_payload_t)
    RESP_NAK     = 0x8F,  // Command rejected (boot_nak_payload_t)
} boot_packet_type_t;

// Error codes returned inside RESP_NAK
typedef enum {
    BOOT_ERR_OK              = 0x00,
    BOOT_ERR_BAD_CRC         = 0x01,
    BOOT_ERR_BAD_SEQ         = 0x02,
    BOOT_ERR_TOO_LARGE       = 0x03,
    BOOT_ERR_BAD_STATE       = 0x04,
    BOOT_ERR_FLASH_ERASE     = 0x05,
    BOOT_ERR_FLASH_WRITE     = 0x06,
    BOOT_ERR_SIZE_MISMATCH   = 0x07,
    BOOT_ERR_IMAGE_INVALID   = 0x08,
    BOOT_ERR_CRC_MISMATCH    = 0x09,
    BOOT_ERR_SHA256_MISMATCH = 0x0A,
    BOOT_ERR_META_WRITE      = 0x0B,
    BOOT_ERR_SET_BOOT        = 0x0C,
    BOOT_ERR_NO_VALID_APP    = 0x0D,
    BOOT_ERR_UNKNOWN_CMD     = 0x0E,
    BOOT_ERR_BAD_PAYLOAD     = 0x0F,
    BOOT_ERR_NO_BACKUP_SLOT  = 0x10,
} boot_error_code_t;

// Validation flags returned in boot_verify_result_t
#define BOOT_VALID_FLAG_SIZE      (1UL << 0)
#define BOOT_VALID_FLAG_ESP_IMAGE (1UL << 1)
#define BOOT_VALID_FLAG_CRC32     (1UL << 2)
#define BOOT_VALID_FLAG_SHA256    (1UL << 3)
#define BOOT_VALID_FLAG_METADATA  (1UL << 4)
#define BOOT_VALID_FLAG_BOOT_SET  (1UL << 5)

typedef struct __attribute__((packed)) {
    uint8_t  type;
    uint16_t seq;
    uint16_t len;
} boot_frame_header_t;

typedef struct __attribute__((packed)) {
    uint8_t  valid;            // 1 if flashed & passed 6-layer validation
    uint8_t  confirmed;        // 1 if booted & confirmed healthy (not pending verification)
    uint8_t  reserved[2];
    uint32_t app_size;
    uint32_t app_crc32;
    uint8_t  app_sha256[32];
    char     fw_version[32];
} boot_slot_meta_t;

typedef struct __attribute__((packed)) {
    uint32_t         magic;
    uint32_t         struct_version;
    uint8_t          active_slot;      // 0 = app_0, 1 = app_1, 0xFF = none
    uint8_t          last_good_slot;   // Confirmed backup slot (0, 1, or 0xFF)
    uint8_t          pending_slot;     // Slot currently under probation (0, 1, or 0xFF)
    uint8_t          rollback_count;   // Number of automatic rollbacks recorded
    boot_slot_meta_t slots[2];         // slots[0] = app_0 (ota_0), slots[1] = app_1 (ota_1)
    uint32_t         meta_crc32;
} boot_ab_metadata_t;

typedef struct __attribute__((packed)) {
    uint8_t  proto_version;     // 2 (A/B round-robin)
    uint8_t  active_slot;       // 0, 1, or 0xFF
    uint8_t  last_good_slot;    // 0, 1, or 0xFF
    uint8_t  target_slot;       // Next round-robin flash slot (0 or 1)
    uint8_t  slot_valid[2];     // [slot0_valid, slot1_valid]
    uint8_t  slot_confirmed[2]; // [slot0_confirmed, slot1_confirmed]
    uint16_t max_chunk_size;    // 1024
    uint16_t rollback_count;    // Total automatic rollbacks
    uint32_t boot_addr;         // 0x010000
    uint32_t boot_size;         // 0x060000
    uint32_t slot0_addr;        // 0x070000
    uint32_t slot1_addr;        // 0x220000
    uint32_t slot_size;         // 0x1B0000
    uint32_t uart_baud;         // 115200
    char     boot_version[16];  // "v4.1-ab-1.0"
} boot_pong_payload_t;

typedef struct __attribute__((packed)) {
    uint32_t image_size;
    uint32_t image_crc32;
    uint8_t  image_sha256[32];
    char     fw_version[32];
} boot_begin_payload_t;

typedef struct __attribute__((packed)) {
    uint32_t bytes_verified;
    uint32_t computed_crc32;
    uint32_t validation_flags;
    uint8_t  target_slot;       // 0 = app_0, 1 = app_1
    uint8_t  backup_slot;       // 0, 1, or 0xFF
    uint8_t  reserved[2];
} boot_verify_result_t;

typedef struct __attribute__((packed)) {
    uint8_t  err_code;
    uint8_t  reserved;
    uint16_t expected_seq;
} boot_nak_payload_t;

typedef struct __attribute__((packed)) {
    uint8_t          active_slot;
    uint8_t          last_good_slot;
    uint8_t          pending_slot;
    uint8_t          rollback_count;
    boot_slot_meta_t slots[2];
} boot_info_payload_t;

// Standard IEEE 802.3 CRC-32 (matches Python zlib.crc32)
static inline uint32_t boot_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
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

static inline uint32_t boot_crc32_calc(const uint8_t *data, size_t len)
{
    return boot_crc32_update(0UL, data, len);
}

static inline uint32_t boot_ab_meta_compute_crc(const boot_ab_metadata_t *meta)
{
    return boot_crc32_calc((const uint8_t *)meta, offsetof(boot_ab_metadata_t, meta_crc32));
}

#ifdef __cplusplus
}
#endif
