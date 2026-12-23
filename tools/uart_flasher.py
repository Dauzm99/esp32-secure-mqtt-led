#!/usr/bin/env python3
"""ESP32 v4.1 Custom A/B UART Bootloader — Python Packet-Based Firmware Flasher.

Transmits compiled ESP32 application binaries (.bin) to the minimal custom
A/B round-robin bootloader over UART using CRC32-protected framed packets with
stop-and-wait ARQ retries, full flash read-back CRC32/SHA-256 validation,
automatic backup preservation in the inactive slot, and rollback support —
no JTAG or esptool required after the one-time bootloader installation.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import struct
import sys
import time
import zlib
from dataclasses import dataclass
from typing import List, Optional, Tuple

import serial

# Protocol constants (must match components/boot_protocol/include/boot_protocol.h)
SYNC0 = 0xAA
SYNC1 = 0x55
PROTO_VERSION = 2
DEFAULT_BAUD = 115200
DEFAULT_CHUNK_SIZE = 1024
SLOT_NONE = 0xFF

CMD_PING = 0x01
CMD_BEGIN = 0x02
CMD_DATA = 0x03
CMD_END = 0x04
CMD_BOOT = 0x05
CMD_ABORT = 0x06
CMD_GET_INFO = 0x07
CMD_ROLLBACK = 0x08

RESP_ACK = 0x80
RESP_PONG = 0x81
RESP_INFO = 0x82
RESP_NAK = 0x8F

ERROR_NAMES = {
    0x00: "ERR_OK",
    0x01: "ERR_BAD_CRC",
    0x02: "ERR_BAD_SEQ",
    0x03: "ERR_TOO_LARGE",
    0x04: "ERR_BAD_STATE",
    0x05: "ERR_FLASH_ERASE",
    0x06: "ERR_FLASH_WRITE",
    0x07: "ERR_SIZE_MISMATCH",
    0x08: "ERR_IMAGE_INVALID",
    0x09: "ERR_CRC_MISMATCH",
    0x0A: "ERR_SHA256_MISMATCH",
    0x0B: "ERR_META_WRITE",
    0x0C: "ERR_SET_BOOT",
    0x0D: "ERR_NO_VALID_APP",
    0x0E: "ERR_UNKNOWN_CMD",
    0x0F: "ERR_BAD_PAYLOAD",
    0x10: "ERR_NO_BACKUP_SLOT",
}

VALID_FLAGS = [
    (1 << 0, "SIZE"),
    (1 << 1, "ESP32_IMAGE"),
    (1 << 2, "FLASH_CRC32"),
    (1 << 3, "FLASH_SHA256"),
    (1 << 4, "BOOT_META"),
    (1 << 5, "BOOT_PARTITION"),
]

# Distinct sequence IDs for control commands so their ACKs never alias CMD_DATA seq=0
SEQ_ROLLBACK = 0xFFFB
SEQ_INFO = 0xFFFC
SEQ_BOOT = 0xFFFD
SEQ_BEGIN = 0xFFFE
SEQ_END = 0xFFFF

HDR_FMT = "<BHH"
SLOT_META_FMT = "<BB2sII32s32s"  # 76 bytes
PONG_FMT = "<BBBBBBBBHHIIIIII16s"  # 52 bytes
BEGIN_FMT = "<II32s32s"  # 72 bytes
VERIFY_FMT = "<IIIBB2s"  # 16 bytes
NAK_FMT = "<BBH"  # 4 bytes
INFO_HDR_FMT = "<BBBB"  # 4 bytes + 2 * 76 bytes = 156 bytes


@dataclass
class PongInfo:
    proto_version: int
    active_slot: int
    last_good_slot: int
    target_slot: int
    slot_valid: Tuple[bool, bool]
    slot_confirmed: Tuple[bool, bool]
    max_chunk_size: int
    rollback_count: int
    boot_addr: int
    boot_size: int
    slot0_addr: int
    slot1_addr: int
    slot_size: int
    uart_baud: int
    boot_version: str


@dataclass
class SlotMeta:
    valid: bool
    confirmed: bool
    app_size: int
    app_crc32: int
    app_sha256: bytes
    fw_version: str


@dataclass
class AbInfo:
    active_slot: int
    last_good_slot: int
    pending_slot: int
    rollback_count: int
    slots: List[SlotMeta]


class BootloaderError(RuntimeError):
    """Raised when the UART bootloader returns an error or times out."""


def crc32_ieee(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def slot_name(slot: int) -> str:
    if slot == 0:
        return "app_0 (ota_0)"
    if slot == 1:
        return "app_1 (ota_1)"
    return "NONE"


def pack_frame(pkt_type: int, seq: int, payload: bytes = b"", corrupt_crc: bool = False) -> bytes:
    header = struct.pack(HDR_FMT, pkt_type, seq & 0xFFFF, len(payload))
    crc = crc32_ieee(header + payload)
    if corrupt_crc:
        crc ^= 0xDEADBEEF
    return bytes([SYNC0, SYNC1]) + header + payload + struct.pack("<I", crc)


def decode_error(err_code: int) -> str:
    return ERROR_NAMES.get(err_code, f"ERR_UNKNOWN(0x{err_code:02X})")


def decode_validation_flags(flags: int) -> str:
    names = [label for bit, label in VALID_FLAGS if flags & bit]
    return ", ".join(names) if names else "NONE"


class UartBootloaderClient:
    def __init__(self, port: str, baud: int = DEFAULT_BAUD) -> None:
        self.port = port
        self.baud = baud
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = baud
        self.ser.timeout = 0.05
        self.ser.write_timeout = 5.0
        self.ser.dtr = False
        self.ser.rts = False
        self._rx_buf = bytearray()

    def clear_rx_buffer(self) -> None:
        self._rx_buf.clear()
        self.ser.reset_input_buffer()

    def __enter__(self) -> "UartBootloaderClient":
        self.ser.open()
        time.sleep(0.1)
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        if self.ser.is_open:
            self.ser.close()

    def pulse_reset(self) -> None:
        self.ser.dtr = False
        self.ser.rts = True
        time.sleep(0.1)
        self.ser.rts = False
        time.sleep(0.35)

    def send_bootload_trigger(self) -> None:
        self.clear_rx_buffer()
        self.ser.write(b"\r\nBOOTLOAD\r\n")
        self.ser.flush()

    def _try_pop_frame(self) -> Optional[Tuple[int, int, bytes]]:
        buf = self._rx_buf
        while True:
            idx = buf.find(bytes([SYNC0, SYNC1]))
            if idx < 0:
                if len(buf) > 1:
                    del buf[:-1]
                return None
            if idx > 0:
                del buf[:idx]

            if len(buf) < 2 + struct.calcsize(HDR_FMT):
                return None

            pkt_type, seq, payload_len = struct.unpack_from(HDR_FMT, buf, 2)
            if payload_len > DEFAULT_CHUNK_SIZE:
                del buf[:1]
                continue

            total_len = 2 + struct.calcsize(HDR_FMT) + payload_len + 4
            if len(buf) < total_len:
                return None

            frame_body = bytes(buf[2 : 2 + struct.calcsize(HDR_FMT) + payload_len])
            (rx_crc,) = struct.unpack_from("<I", buf, 2 + struct.calcsize(HDR_FMT) + payload_len)
            del buf[:total_len]

            if crc32_ieee(frame_body) != rx_crc:
                continue

            payload = frame_body[struct.calcsize(HDR_FMT) :]
            return pkt_type, seq, payload

    def read_frame(self, timeout_s: float) -> Optional[Tuple[int, int, bytes]]:
        frame = self._try_pop_frame()
        if frame is not None:
            return frame

        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            chunk = self.ser.read(self.ser.in_waiting or 1)
            if not chunk:
                continue
            self._rx_buf.extend(chunk)
            frame = self._try_pop_frame()
            if frame is not None:
                return frame

        return None

    def transact(
        self,
        pkt_type: int,
        seq: int,
        payload: bytes = b"",
        timeout_s: float = 2.5,
        retries: int = 5,
        corrupt_first_attempt: bool = False,
    ) -> Tuple[int, int, bytes, int]:
        last_reason = "timeout"
        expected_seq = seq & 0xFFFF
        for attempt in range(retries + 1):
            corrupt = corrupt_first_attempt and (attempt == 0)
            frame = pack_frame(pkt_type, seq, payload, corrupt_crc=corrupt)
            self.ser.write(frame)
            self.ser.flush()

            attempt_deadline = time.monotonic() + timeout_s
            while True:
                remaining = attempt_deadline - time.monotonic()
                if remaining <= 0:
                    last_reason = f"timeout waiting for reply to seq={seq}"
                    break

                resp = self.read_frame(remaining)
                if resp is None:
                    last_reason = f"timeout waiting for reply to seq={seq}"
                    break

                r_type, r_seq, r_payload = resp
                # Discard trailing RESP_PONG frames queued during connect() handshake
                if r_type == RESP_PONG and pkt_type != CMD_PING:
                    continue

                if r_type == RESP_NAK:
                    if r_seq != expected_seq:
                        continue
                    err_code = r_payload[0] if len(r_payload) >= 1 else 0xFF
                    exp_seq = struct.unpack_from("<H", r_payload, 2)[0] if len(r_payload) >= 4 else 0
                    err_name = decode_error(err_code)
                    if err_code == 0x01:  # ERR_BAD_CRC -> retryable
                        last_reason = f"NAK {err_name} on seq={seq} (retrying)"
                        break
                    raise BootloaderError(
                        f"Bootloader rejected cmd=0x{pkt_type:02X} seq={seq}: {err_name} (expected_seq={exp_seq})"
                    )

                if r_seq != expected_seq:
                    last_reason = f"seq mismatch (got {r_seq}, expected {expected_seq})"
                    continue

                return r_type, r_seq, r_payload, attempt

        raise BootloaderError(f"Transfer failed after {retries} retries: {last_reason}")

    def connect(self, timeout_s: float = 12.0, trigger_app: bool = True, reset_board: bool = False) -> PongInfo:
        if reset_board:
            print("[HOST] Pulsing ESP32 reset via RTS...")
            self.pulse_reset()

        deadline = time.monotonic() + timeout_s
        last_trigger = 0.0
        ping_seq = 0

        while time.monotonic() < deadline:
            now = time.monotonic()
            if trigger_app and (now - last_trigger >= 2.5):
                self.send_bootload_trigger()
                last_trigger = now
                time.sleep(0.25)

            self.ser.write(pack_frame(CMD_PING, ping_seq))
            self.ser.flush()
            resp = self.read_frame(0.35)
            if resp is not None:
                r_type, _, r_payload = resp
                if r_type == RESP_PONG and len(r_payload) == struct.calcsize(PONG_FMT):
                    # Let any queued trailing RESP_PONG replies from earlier pings flush cleanly
                    time.sleep(0.08)
                    self.clear_rx_buffer()
                    (
                        proto_ver,
                        active_slot,
                        last_good_slot,
                        target_slot,
                        s0_valid,
                        s1_valid,
                        s0_conf,
                        s1_conf,
                        max_chunk,
                        rollback_count,
                        boot_addr,
                        boot_size,
                        slot0_addr,
                        slot1_addr,
                        slot_size,
                        uart_baud,
                        boot_ver_raw,
                    ) = struct.unpack(PONG_FMT, r_payload)
                    return PongInfo(
                        proto_version=proto_ver,
                        active_slot=active_slot,
                        last_good_slot=last_good_slot,
                        target_slot=target_slot,
                        slot_valid=(bool(s0_valid), bool(s1_valid)),
                        slot_confirmed=(bool(s0_conf), bool(s1_conf)),
                        max_chunk_size=max_chunk,
                        rollback_count=rollback_count,
                        boot_addr=boot_addr,
                        boot_size=boot_size,
                        slot0_addr=slot0_addr,
                        slot1_addr=slot1_addr,
                        slot_size=slot_size,
                        uart_baud=uart_baud,
                        boot_version=boot_ver_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace"),
                    )
            ping_seq = (ping_seq + 1) & 0xFFFF

        raise BootloaderError(
            "Timed out waiting for ESP32 v4.1 A/B UART bootloader. "
            "Install bootloader first (or hold BOOT button and press RESET)."
        )

    def get_info(self) -> AbInfo:
        self.clear_rx_buffer()
        r_type, _, r_payload, _ = self.transact(CMD_GET_INFO, SEQ_INFO, timeout_s=15.0, retries=2)
        expected_len = struct.calcsize(INFO_HDR_FMT) + 2 * struct.calcsize(SLOT_META_FMT)
        if r_type != RESP_INFO or len(r_payload) != expected_len:
            raise BootloaderError(f"Unexpected RESP_INFO response: type=0x{r_type:02X}, len={len(r_payload)}")

        active_slot, last_good_slot, pending_slot, rollback_count = struct.unpack_from(INFO_HDR_FMT, r_payload, 0)
        offset = struct.calcsize(INFO_HDR_FMT)
        slots: List[SlotMeta] = []
        for _ in range(2):
            valid, confirmed, _, app_size, app_crc32, app_sha256, fw_ver_raw = struct.unpack_from(
                SLOT_META_FMT, r_payload, offset
            )
            offset += struct.calcsize(SLOT_META_FMT)
            slots.append(
                SlotMeta(
                    valid=bool(valid),
                    confirmed=bool(confirmed),
                    app_size=app_size,
                    app_crc32=app_crc32,
                    app_sha256=app_sha256,
                    fw_version=fw_ver_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace"),
                )
            )
        return AbInfo(
            active_slot=active_slot,
            last_good_slot=last_good_slot,
            pending_slot=pending_slot,
            rollback_count=rollback_count,
            slots=slots,
        )

    def flash_firmware(
        self,
        firmware_path: str,
        fw_version: Optional[str],
        chunk_size: int,
        retries: int,
        pong: PongInfo,
        inject_crc_fault_seq: Optional[int] = None,
    ) -> Tuple[int, int, int, int, int, float, int]:
        with open(firmware_path, "rb") as f:
            fw_data = f.read()

        if len(fw_data) <= 24:
            raise BootloaderError(f"Firmware file too small ({len(fw_data)} bytes).")
        if fw_data[0] != 0xE9:
            raise BootloaderError(
                f"Invalid ESP32 firmware image: first byte is 0x{fw_data[0]:02X} (expected 0xE9)."
            )
        if len(fw_data) > pong.slot_size:
            raise BootloaderError(
                f"Firmware ({len(fw_data)} bytes) exceeds A/B slot capacity ({pong.slot_size} bytes)."
            )

        if chunk_size <= 0:
            raise BootloaderError(f"Invalid chunk size: {chunk_size} (must be >= 1).")
        eff_chunk = min(chunk_size, pong.max_chunk_size)
        img_size = len(fw_data)
        img_crc32 = crc32_ieee(fw_data)
        img_sha256 = hashlib.sha256(fw_data).digest()
        ver_label = (fw_version or os.path.basename(firmware_path))[:31]
        ver_bytes = ver_label.encode("ascii", errors="replace").ljust(32, b"\x00")
        total_packets = (img_size + eff_chunk - 1) // eff_chunk
        if total_packets >= SEQ_ROLLBACK:
            raise BootloaderError(
                f"Chunk size {eff_chunk} B requires {total_packets} packets (exceeds 16-bit sequence space)."
            )

        target_addr = pong.slot0_addr if pong.target_slot == 0 else pong.slot1_addr
        print(f"[HOST] Firmware file     : {firmware_path}")
        print(f"[HOST] Version label     : {ver_label}")
        print(f"[HOST] Round-robin target: {slot_name(pong.target_slot)} @ 0x{target_addr:06X}")
        print(f"[HOST] Untouched backup  : {slot_name(pong.last_good_slot)}")
        print(f"[HOST] Image size        : {img_size:,} bytes ({total_packets} packets x {eff_chunk} B)")
        print(f"[HOST] Image CRC32       : 0x{img_crc32:08X}")
        print(f"[HOST] Image SHA-256     : {img_sha256.hex()}")
        print(f"[HOST] Preparing inactive slot {slot_name(pong.target_slot)} (CMD_BEGIN)...")

        self.clear_rx_buffer()
        begin_payload = struct.pack(BEGIN_FMT, img_size, img_crc32, img_sha256, ver_bytes)
        r_type, _, _, _ = self.transact(CMD_BEGIN, SEQ_BEGIN, begin_payload, timeout_s=20.0, retries=2)
        if r_type != RESP_ACK:
            raise BootloaderError(f"Unexpected reply to CMD_BEGIN: 0x{r_type:02X}")

        print("[HOST] Streaming firmware packets over UART...")
        t_start = time.monotonic()
        total_retries = 0

        for pkt_idx in range(total_packets):
            offset = pkt_idx * eff_chunk
            chunk = fw_data[offset : offset + eff_chunk]
            seq = pkt_idx & 0xFFFF
            corrupt_once = inject_crc_fault_seq is not None and pkt_idx == inject_crc_fault_seq

            if corrupt_once:
                print(f"\n[TEST] Injecting intentional CRC32 fault on packet #{pkt_idx} to test NAK + ARQ retry...")

            r_type, _, _, used_retries = self.transact(
                CMD_DATA,
                seq,
                chunk,
                timeout_s=3.0,
                retries=retries,
                corrupt_first_attempt=corrupt_once,
            )
            if r_type != RESP_ACK:
                raise BootloaderError(f"Unexpected reply to CMD_DATA seq={seq}: 0x{r_type:02X}")
            total_retries += used_retries

            sent = min(offset + len(chunk), img_size)
            pct = (sent * 100.0) / img_size
            elapsed = max(time.monotonic() - t_start, 1e-3)
            kbps = (sent / 1024.0) / elapsed
            if pkt_idx == total_packets - 1 or (pkt_idx % 8 == 0) or corrupt_once:
                bar_len = 28
                filled = int(bar_len * sent / img_size)
                bar = "#" * filled + "-" * (bar_len - filled)
                sys.stdout.write(
                    f"\r[HOST] [{bar}] {pct:5.1f}% | {sent:,}/{img_size:,} B | "
                    f"pkt {pkt_idx + 1}/{total_packets} | {kbps:5.1f} KB/s | retries={total_retries}"
                )
                sys.stdout.flush()

        elapsed_total = time.monotonic() - t_start
        print()
        print("[HOST] Finalizing & verifying flash read-back on ESP32 (CMD_END)...")

        r_type, _, r_payload, _ = self.transact(CMD_END, SEQ_END, timeout_s=20.0, retries=1)
        if r_type != RESP_ACK or len(r_payload) != struct.calcsize(VERIFY_FMT):
            raise BootloaderError(f"Validation failed or unexpected reply to CMD_END: 0x{r_type:02X}")

        bytes_verified, computed_crc32, flags, flashed_slot, backup_slot, _ = struct.unpack(VERIFY_FMT, r_payload)
        if bytes_verified != img_size or computed_crc32 != img_crc32:
            raise BootloaderError(
                f"Host/device verification mismatch: verified={bytes_verified}, crc=0x{computed_crc32:08X}"
            )

        print(
            f"[HOST] Validation PASSED : {bytes_verified:,} bytes in {slot_name(flashed_slot)} | "
            f"CRC32=0x{computed_crc32:08X} | backup={slot_name(backup_slot)} | "
            f"checks=[{decode_validation_flags(flags)}]"
        )
        return bytes_verified, computed_crc32, flags, flashed_slot, backup_slot, elapsed_total, total_retries

    def boot_app(self) -> None:
        print("[HOST] Commanding bootloader to execute validated slot in probation mode (CMD_BOOT)...")
        self.clear_rx_buffer()
        r_type, _, _, _ = self.transact(CMD_BOOT, SEQ_BOOT, timeout_s=10.0, retries=2)
        if r_type != RESP_ACK:
            raise BootloaderError(f"Unexpected reply to CMD_BOOT: 0x{r_type:02X}")
        print("[HOST] Boot command acknowledged — ESP32 is rebooting into target A/B slot!")

    def rollback(self) -> None:
        print("[HOST] Commanding bootloader to roll back to backup A/B slot (CMD_ROLLBACK)...")
        self.clear_rx_buffer()
        r_type, _, r_payload, _ = self.transact(CMD_ROLLBACK, SEQ_ROLLBACK, timeout_s=15.0, retries=1)
        if r_type != RESP_ACK:
            raise BootloaderError(f"Rollback failed: 0x{r_type:02X}")
        if len(r_payload) >= 2:
            new_slot, old_slot = r_payload[0], r_payload[1]
            print(f"[HOST] Rollback acknowledged: {slot_name(old_slot)} -> {slot_name(new_slot)}! Rebooting...")
        else:
            print("[HOST] Rollback acknowledged — rebooting into backup slot!")

    def monitor(self, duration_s: float) -> None:
        print(f"\n--- UART Monitor ({self.port} @ {self.baud} baud, {duration_s:.1f}s) ---")
        deadline = time.monotonic() + duration_s
        while time.monotonic() < deadline:
            data = self.ser.read(self.ser.in_waiting or 1)
            if data:
                sys.stdout.write(data.decode("utf-8", errors="replace"))
                sys.stdout.flush()
        print("\n--- End UART Monitor ---")


def format_slot_tags(idx: int, pong: PongInfo) -> str:
    tags = []
    if pong.active_slot == idx:
        tags.append("ACTIVE")
    if pong.last_good_slot == idx:
        tags.append("BACKUP/GOOD")
    if pong.target_slot == idx:
        tags.append("NEXT-TARGET")
    if pong.slot_valid[idx]:
        tags.append("CONFIRMED" if pong.slot_confirmed[idx] else "PENDING")
    else:
        tags.append("EMPTY")
    return ", ".join(tags)


def print_pong(pong: PongInfo) -> None:
    print(f"[BOOT] Connected         : {pong.boot_version} (protocol v{pong.proto_version}, max_chunk={pong.max_chunk_size} B)")
    print(f"[BOOT] Bootloader region : 0x{pong.boot_addr:06X} - 0x{pong.boot_addr + pong.boot_size - 1:06X} ({pong.boot_size // 1024} KB)")
    print(
        f"[BOOT] Slot app_0 (ota_0): 0x{pong.slot0_addr:06X} - 0x{pong.slot0_addr + pong.slot_size - 1:06X} "
        f"({pong.slot_size // 1024} KB) [{format_slot_tags(0, pong)}]"
    )
    print(
        f"[BOOT] Slot app_1 (ota_1): 0x{pong.slot1_addr:06X} - 0x{pong.slot1_addr + pong.slot_size - 1:06X} "
        f"({pong.slot_size // 1024} KB) [{format_slot_tags(1, pong)}]"
    )
    print(f"[BOOT] Auto-rollbacks    : {pong.rollback_count}")


def print_ab_info(info: AbInfo) -> None:
    print(
        f"[INFO] Active={slot_name(info.active_slot)} | LastGood={slot_name(info.last_good_slot)} | "
        f"Pending={slot_name(info.pending_slot)} | Rollbacks={info.rollback_count}"
    )
    for idx, slot in enumerate(info.slots):
        if slot.valid:
            state = "CONFIRMED" if slot.confirmed else "PENDING_VERIFY"
            print(
                f"[INFO]   app_{idx}: {state} | version='{slot.fw_version}' | "
                f"{slot.app_size:,} B | CRC32=0x{slot.app_crc32:08X} | SHA256={slot.app_sha256.hex()[:16]}..."
            )
        else:
            print(f"[INFO]   app_{idx}: EMPTY / INVALID")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="ESP32 v4.1 Custom A/B UART Bootloader — Python Packet-Based Firmware Flasher"
    )
    parser.add_argument("-p", "--port", required=True, help="Serial port (e.g., /dev/ttyUSB0 or COM3)")
    parser.add_argument("-b", "--baud", type=int, default=DEFAULT_BAUD, help=f"UART baud rate (default: {DEFAULT_BAUD})")
    parser.add_argument("-f", "--firmware", help="Path to compiled ESP32 application .bin file to flash")
    parser.add_argument("--version", dest="fw_version", help="Optional version label stored in boot_meta (max 31 chars)")
    parser.add_argument("--chunk-size", type=int, default=DEFAULT_CHUNK_SIZE, help="Data packet payload size (default: 1024)")
    parser.add_argument("--retries", type=int, default=5, help="Max retries per packet on timeout/NAK (default: 5)")
    parser.add_argument("--timeout", type=float, default=12.0, help="Seconds to wait for bootloader handshake (default: 12)")
    parser.add_argument("--info", action="store_true", help="Query bootloader memory map and both A/B slots")
    parser.add_argument("--boot", action="store_true", help="Validate and boot the active A/B slot")
    parser.add_argument("--rollback", action="store_true", help="Roll back to the other valid A/B backup slot and boot it")
    parser.add_argument("--no-boot", action="store_true", help="Flash & validate without immediately rebooting")
    parser.add_argument("--no-trigger", action="store_true", help="Do not send BOOTLOAD trigger to running app")
    parser.add_argument("--reset", action="store_true", help="Pulse ESP32 reset via RTS before connecting")
    parser.add_argument("--monitor", type=float, default=0.0, metavar="SEC", help="Tail UART output for SEC seconds after boot")
    parser.add_argument(
        "--inject-crc-fault",
        type=int,
        default=None,
        metavar="PKT",
        help="Test helper: intentionally corrupt CRC32 once on packet PKT to verify NAK + ARQ recovery",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    if not args.firmware and not args.info and not args.boot and not args.rollback:
        print("Error: specify --firmware <path.bin>, --info, --boot, or --rollback.", file=sys.stderr)
        return 2

    try:
        with UartBootloaderClient(args.port, args.baud) as client:
            print(f"[HOST] Connecting to ESP32 A/B UART bootloader on {args.port} @ {args.baud} baud...")
            pong = client.connect(
                timeout_s=args.timeout,
                trigger_app=not args.no_trigger,
                reset_board=args.reset,
            )
            print_pong(pong)

            if args.info:
                print_ab_info(client.get_info())

            if args.rollback:
                client.rollback()
                if args.monitor > 0:
                    client.monitor(args.monitor)
            elif args.firmware:
                _, _, _, _, _, elapsed, total_retries = client.flash_firmware(
                    firmware_path=args.firmware,
                    fw_version=args.fw_version,
                    chunk_size=args.chunk_size,
                    retries=args.retries,
                    pong=pong,
                    inject_crc_fault_seq=args.inject_crc_fault,
                )
                print(f"[HOST] Flash completed in {elapsed:.2f}s (total retries: {total_retries}).")
                if not args.no_boot:
                    client.boot_app()
                    if args.monitor > 0:
                        client.monitor(args.monitor)
            elif args.boot:
                client.boot_app()
                if args.monitor > 0:
                    client.monitor(args.monitor)

        return 0
    except (BootloaderError, serial.SerialException, OSError) as exc:
        print(f"[ERROR] {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
