#!/usr/bin/env python3
"""ESP32 v4 Custom UART Bootloader — Python Packet-Based Firmware Flasher.

Transmits compiled ESP32 application binaries (.bin) to the minimal custom
bootloader over UART using CRC32-protected framed packets with stop-and-wait
ARQ retries, full flash read-back CRC32/SHA-256 validation, and automatic
application boot — no JTAG or esptool required after the one-time bootloader
installation.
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
from typing import Optional, Tuple

import serial

# Protocol constants (must match bootloader/protocol.h)
SYNC0 = 0xAA
SYNC1 = 0x55
PROTO_VERSION = 1
DEFAULT_BAUD = 115200
DEFAULT_CHUNK_SIZE = 1024

CMD_PING = 0x01
CMD_BEGIN = 0x02
CMD_DATA = 0x03
CMD_END = 0x04
CMD_BOOT = 0x05
CMD_ABORT = 0x06
CMD_GET_INFO = 0x07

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
SEQ_INFO = 0xFFFC
SEQ_BOOT = 0xFFFD
SEQ_BEGIN = 0xFFFE
SEQ_END = 0xFFFF

HDR_FMT = "<BHH"
PONG_FMT = "<BBHIIIII16s"
BEGIN_FMT = "<II32s32s"
VERIFY_FMT = "<III"
NAK_FMT = "<BBH"
INFO_FMT = "<B3sII32s32s"


@dataclass
class PongInfo:
    proto_version: int
    app_valid: bool
    max_chunk_size: int
    boot_addr: int
    boot_size: int
    app_addr: int
    app_size: int
    uart_baud: int
    boot_version: str


@dataclass
class AppInfo:
    app_valid: bool
    app_size: int
    app_crc32: int
    app_sha256: bytes
    fw_version: str


class BootloaderError(RuntimeError):
    """Raised when the UART bootloader returns an error or times out."""


def crc32_ieee(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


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
        # Keep DTR/RTS de-asserted so opening the port does not glitch ESP32 IO0/EN
        self.ser.dtr = False
        self.ser.rts = False

    def __enter__(self) -> "UartBootloaderClient":
        self.ser.open()
        time.sleep(0.1)
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        if self.ser.is_open:
            self.ser.close()

    def pulse_reset(self) -> None:
        """Pulses EN low via RTS without asserting GPIO0 (normal boot into bootloader/app)."""
        self.ser.dtr = False
        self.ser.rts = True
        time.sleep(0.1)
        self.ser.rts = False
        time.sleep(0.35)

    def send_bootload_trigger(self) -> None:
        """Asks a running v4 application to switch boot target to factory and reboot."""
        self.ser.reset_input_buffer()
        self.ser.write(b"\r\nBOOTLOAD\r\n")
        self.ser.flush()

    def read_frame(self, timeout_s: float) -> Optional[Tuple[int, int, bytes]]:
        deadline = time.monotonic() + timeout_s
        buf = bytearray()

        while time.monotonic() < deadline:
            chunk = self.ser.read(self.ser.in_waiting or 1)
            if not chunk:
                continue
            buf.extend(chunk)

            while True:
                idx = buf.find(bytes([SYNC0, SYNC1]))
                if idx < 0:
                    if len(buf) > 1:
                        del buf[:-1]
                    break
                if idx > 0:
                    del buf[:idx]

                if len(buf) < 2 + struct.calcsize(HDR_FMT):
                    break

                pkt_type, seq, payload_len = struct.unpack_from(HDR_FMT, buf, 2)
                if payload_len > DEFAULT_CHUNK_SIZE:
                    # False sync inside ASCII text; discard sync byte and continue scanning
                    del buf[:1]
                    continue

                total_len = 2 + struct.calcsize(HDR_FMT) + payload_len + 4
                if len(buf) < total_len:
                    break

                frame_body = bytes(buf[2 : 2 + struct.calcsize(HDR_FMT) + payload_len])
                (rx_crc,) = struct.unpack_from("<I", buf, 2 + struct.calcsize(HDR_FMT) + payload_len)
                del buf[:total_len]

                if crc32_ieee(frame_body) != rx_crc:
                    continue

                payload = frame_body[struct.calcsize(HDR_FMT) :]
                return pkt_type, seq, payload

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
        """Sends a frame and waits for a matching response with automatic ARQ retries.

        Returns (resp_type, resp_seq, resp_payload, retries_used).
        """
        last_reason = "timeout"
        for attempt in range(retries + 1):
            corrupt = corrupt_first_attempt and (attempt == 0)
            frame = pack_frame(pkt_type, seq, payload, corrupt_crc=corrupt)
            self.ser.write(frame)
            self.ser.flush()

            resp = self.read_frame(timeout_s)
            if resp is None:
                last_reason = f"timeout waiting for reply to seq={seq}"
                continue

            r_type, r_seq, r_payload = resp
            if r_type == RESP_NAK:
                err_code = r_payload[0] if len(r_payload) >= 1 else 0xFF
                exp_seq = struct.unpack_from("<H", r_payload, 2)[0] if len(r_payload) >= 4 else 0
                err_name = decode_error(err_code)
                if err_code == 0x01:  # ERR_BAD_CRC -> retryable
                    last_reason = f"NAK {err_name} on seq={seq} (retrying)"
                    continue
                raise BootloaderError(
                    f"Bootloader rejected cmd=0x{pkt_type:02X} seq={seq}: {err_name} (expected_seq={exp_seq})"
                )

            if r_seq != (seq & 0xFFFF):
                last_reason = f"seq mismatch (got {r_seq}, expected {seq & 0xFFFF})"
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
                    (
                        proto_ver,
                        app_valid,
                        max_chunk,
                        boot_addr,
                        boot_size,
                        app_addr,
                        app_size,
                        uart_baud,
                        boot_ver_raw,
                    ) = struct.unpack(PONG_FMT, r_payload)
                    return PongInfo(
                        proto_version=proto_ver,
                        app_valid=bool(app_valid),
                        max_chunk_size=max_chunk,
                        boot_addr=boot_addr,
                        boot_size=boot_size,
                        app_addr=app_addr,
                        app_size=app_size,
                        uart_baud=uart_baud,
                        boot_version=boot_ver_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace"),
                    )
            ping_seq = (ping_seq + 1) & 0xFFFF

        raise BootloaderError(
            "Timed out waiting for ESP32 UART bootloader. "
            "Ensure bootloader is installed (or hold BOOT button and press RESET)."
        )

    def get_info(self) -> AppInfo:
        self.ser.reset_input_buffer()
        r_type, _, r_payload, _ = self.transact(CMD_GET_INFO, SEQ_INFO, timeout_s=10.0, retries=2)
        if r_type != RESP_INFO or len(r_payload) != struct.calcsize(INFO_FMT):
            raise BootloaderError(f"Unexpected RESP_INFO response: type=0x{r_type:02X}, len={len(r_payload)}")
        app_valid, _, app_size, app_crc32, app_sha256, fw_ver_raw = struct.unpack(INFO_FMT, r_payload)
        return AppInfo(
            app_valid=bool(app_valid),
            app_size=app_size,
            app_crc32=app_crc32,
            app_sha256=app_sha256,
            fw_version=fw_ver_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace"),
        )

    def flash_firmware(
        self,
        firmware_path: str,
        fw_version: Optional[str],
        chunk_size: int,
        retries: int,
        pong: PongInfo,
        inject_crc_fault_seq: Optional[int] = None,
    ) -> Tuple[int, int, int, float, int]:
        with open(firmware_path, "rb") as f:
            fw_data = f.read()

        if len(fw_data) <= 24:
            raise BootloaderError(f"Firmware file too small ({len(fw_data)} bytes).")
        if fw_data[0] != 0xE9:
            raise BootloaderError(
                f"Invalid ESP32 firmware image: first byte is 0x{fw_data[0]:02X} (expected 0xE9). "
                "Make sure you pass the compiled .ino.bin application binary."
            )
        if len(fw_data) > pong.app_size:
            raise BootloaderError(
                f"Firmware ({len(fw_data)} bytes) exceeds app partition capacity ({pong.app_size} bytes)."
            )

        eff_chunk = min(chunk_size, pong.max_chunk_size)
        img_size = len(fw_data)
        img_crc32 = crc32_ieee(fw_data)
        img_sha256 = hashlib.sha256(fw_data).digest()
        ver_label = (fw_version or os.path.basename(firmware_path))[:31]
        ver_bytes = ver_label.encode("ascii", errors="replace").ljust(32, b"\x00")

        total_packets = (img_size + eff_chunk - 1) // eff_chunk

        print(f"[HOST] Firmware file     : {firmware_path}")
        print(f"[HOST] Version label     : {ver_label}")
        print(f"[HOST] Image size        : {img_size:,} bytes ({total_packets} packets x {eff_chunk} B)")
        print(f"[HOST] Image CRC32       : 0x{img_crc32:08X}")
        print(f"[HOST] Image SHA-256     : {img_sha256.hex()}")
        print("[HOST] Preparing target application partition (CMD_BEGIN)...")

        self.ser.reset_input_buffer()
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

        bytes_verified, computed_crc32, flags = struct.unpack(VERIFY_FMT, r_payload)
        if bytes_verified != img_size or computed_crc32 != img_crc32:
            raise BootloaderError(
                f"Host/device verification mismatch: verified={bytes_verified}, crc=0x{computed_crc32:08X}"
            )

        print(
            f"[HOST] Validation PASSED : {bytes_verified:,} bytes | CRC32=0x{computed_crc32:08X} | "
            f"checks=[{decode_validation_flags(flags)}]"
        )
        return bytes_verified, computed_crc32, flags, elapsed_total, total_retries

    def boot_app(self) -> None:
        print("[HOST] Commanding bootloader to execute validated application (CMD_BOOT)...")
        self.ser.reset_input_buffer()
        r_type, _, _, _ = self.transact(CMD_BOOT, SEQ_BOOT, timeout_s=10.0, retries=2)
        if r_type != RESP_ACK:
            raise BootloaderError(f"Unexpected reply to CMD_BOOT: 0x{r_type:02X}")
        print("[HOST] Boot command acknowledged — ESP32 is rebooting into application partition!")

    def monitor(self, duration_s: float) -> None:
        print(f"\n--- UART Monitor ({self.port} @ {self.baud} baud, {duration_s:.1f}s) ---")
        deadline = time.monotonic() + duration_s
        while time.monotonic() < deadline:
            data = self.ser.read(self.ser.in_waiting or 1)
            if data:
                sys.stdout.write(data.decode("utf-8", errors="replace"))
                sys.stdout.flush()
        print("\n--- End UART Monitor ---")


def print_pong(pong: PongInfo) -> None:
    print(f"[BOOT] Connected         : {pong.boot_version} (protocol v{pong.proto_version}, max_chunk={pong.max_chunk_size} B)")
    print(f"[BOOT] Bootloader region : 0x{pong.boot_addr:06X} - 0x{pong.boot_addr + pong.boot_size - 1:06X} ({pong.boot_size // 1024} KB)")
    print(f"[BOOT] Application region: 0x{pong.app_addr:06X} - 0x{pong.app_addr + pong.app_size - 1:06X} ({pong.app_size // 1024} KB)")
    print(f"[BOOT] Valid app present : {'YES' if pong.app_valid else 'NO'}")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="ESP32 v4 Custom UART Bootloader — Python Packet-Based Firmware Flasher"
    )
    parser.add_argument("-p", "--port", required=True, help="Serial port (e.g., /dev/ttyUSB0 or COM3)")
    parser.add_argument("-b", "--baud", type=int, default=DEFAULT_BAUD, help=f"UART baud rate (default: {DEFAULT_BAUD})")
    parser.add_argument("-f", "--firmware", help="Path to compiled ESP32 application .bin file to flash")
    parser.add_argument("--version", dest="fw_version", help="Optional version label stored in boot_meta (max 31 chars)")
    parser.add_argument("--chunk-size", type=int, default=DEFAULT_CHUNK_SIZE, help="Data packet payload size (default: 1024)")
    parser.add_argument("--retries", type=int, default=5, help="Max retries per packet on timeout/NAK (default: 5)")
    parser.add_argument("--timeout", type=float, default=12.0, help="Seconds to wait for bootloader handshake (default: 12)")
    parser.add_argument("--info", action="store_true", help="Query bootloader memory regions and stored app metadata")
    parser.add_argument("--boot", action="store_true", help="Validate and boot the currently stored application")
    parser.add_argument("--no-boot", action="store_true", help="Flash & validate without immediately rebooting into the app")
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
    if not args.firmware and not args.info and not args.boot:
        print("Error: specify --firmware <path.bin>, --info, or --boot.", file=sys.stderr)
        return 2

    try:
        with UartBootloaderClient(args.port, args.baud) as client:
            print(f"[HOST] Connecting to ESP32 UART bootloader on {args.port} @ {args.baud} baud...")
            pong = client.connect(
                timeout_s=args.timeout,
                trigger_app=not args.no_trigger,
                reset_board=args.reset,
            )
            print_pong(pong)

            if args.info:
                info = client.get_info()
                print(f"[INFO] Stored app valid  : {'YES' if info.app_valid else 'NO'}")
                if info.app_valid:
                    print(f"[INFO] Stored version    : {info.fw_version}")
                    print(f"[INFO] Stored size       : {info.app_size:,} bytes")
                    print(f"[INFO] Stored CRC32      : 0x{info.app_crc32:08X}")
                    print(f"[INFO] Stored SHA-256    : {info.app_sha256.hex()}")

            if args.firmware:
                _, _, _, elapsed, total_retries = client.flash_firmware(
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
