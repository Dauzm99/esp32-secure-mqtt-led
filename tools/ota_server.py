#!/usr/bin/env python3
"""ESP32 v5 Mutual TLS (mTLS) HTTPS OTA Firmware Server & MQTT Trigger CLI.

Reuses the existing Mosquitto PKI (mosquitto/certs/ca.crt, server.crt, server.key,
mqttx.crt, mqttx.key) to:
  1. Serve compiled ESP32 .bin firmware over Mutual TLS HTTPS (TLS 1.2+, client cert required).
  2. Optionally trigger the ESP32 over mTLS MQTT (`led/ota/command`) and stream live
     OTA progress, confirmation, and rollback events (`led/ota/status`).
  3. Query remote A/B slot status (`--info`) or trigger instant remote rollback (`--rollback`).

Examples:
  # Serve firmware over mTLS HTTPS and print the MQTTX JSON payload:
  python3 tools/ota_server.py --host 192.168.1.103 --firmware build/esp32_secure_mqtt_led.bin --version v5.0.1

  # End-to-end: start mTLS HTTPS server, trigger OTA via mTLS MQTT, and monitor status:
  python3 tools/ota_server.py --host 192.168.1.103 --firmware build/esp32_secure_mqtt_led.bin --version v5.0.1 --trigger

  # Negative security test (intentionally send wrong SHA-256 to verify ESP32 rejects it):
  python3 tools/ota_server.py --host 192.168.1.103 --firmware build/esp32_secure_mqtt_led.bin --trigger --corrupt-sha256

  # Query A/B slot status or trigger remote rollback over mTLS MQTT:
  python3 tools/ota_server.py --broker 192.168.1.103 --info
  python3 tools/ota_server.py --broker 192.168.1.103 --rollback
"""

from __future__ import annotations

import argparse
import hashlib
import http.server
import json
import os
import shutil
import socket
import ssl
import subprocess
import sys
import threading
import time
import zlib
from pathlib import Path
from typing import Optional

MAX_SLOT_SIZE = 0x1B0000  # 1728 KiB (app_0 / app_1 in partitions.csv)
ROOT_DIR = Path(__file__).resolve().parent.parent
DEFAULT_CERTS_DIR = ROOT_DIR / "mosquitto" / "certs"


def detect_lan_ip() -> str:
    """Best-effort detection of the host's primary LAN IPv4 address."""
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("192.0.2.1", 80))
            return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"


def inspect_firmware(fw_path: Path) -> dict:
    if not fw_path.is_file():
        raise FileNotFoundError(f"Firmware binary not found: {fw_path}")

    data = fw_path.read_bytes()
    size = len(data)
    if size <= 24:
        raise ValueError(f"Firmware file too small ({size} bytes): {fw_path}")
    if size > MAX_SLOT_SIZE:
        raise ValueError(
            f"Firmware ({size} bytes) exceeds A/B slot capacity ({MAX_SLOT_SIZE} bytes / 1728 KiB)"
        )
    if data[0] != 0xE9 or not (1 <= data[1] <= 16):
        raise ValueError(
            f"Invalid ESP32 image header (magic=0x{data[0]:02X}, segments={data[1]}): {fw_path}"
        )

    crc32_val = zlib.crc32(data) & 0xFFFFFFFF
    sha256_hex = hashlib.sha256(data).hexdigest()

    return {
        "path": fw_path,
        "name": fw_path.name,
        "data": data,
        "size": size,
        "crc32": crc32_val,
        "sha256": sha256_hex,
    }


def extract_cert_cn(peercert: Optional[dict]) -> str:
    if not peercert:
        return ""
    for rdn in peercert.get("subject", ()):
        for key, value in rdn:
            if key == "commonName":
                return str(value)
    return ""


def make_handler_class(
    fw_info: dict,
    url_base: str,
    fw_version: str,
    allowed_cns: set[str],
    download_done: threading.Event,
):
    route_path = f"/firmware/{fw_info['name']}"

    class MtlsOtaHandler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt: str, *args) -> None:
            ts = time.strftime("%H:%M:%S")
            print(f"[{ts}] [HTTPS] {self.address_string()} - {fmt % args}", flush=True)

        def handle(self) -> None:
            try:
                if isinstance(self.connection, ssl.SSLSocket):
                    self.connection.do_handshake()
                super().handle()
            except ssl.SSLEOFError:
                pass
            except ssl.SSLError as exc:
                if getattr(exc, "reason", "") == "UNEXPECTED_EOF_WHILE_READING":
                    return
                self.log_message("TLS error: %s", exc)
            except (ConnectionResetError, BrokenPipeError):
                pass

        def _authorize_client(self) -> Optional[str]:
            peercert = self.connection.getpeercert()
            cn = extract_cert_cn(peercert)
            if allowed_cns and cn not in allowed_cns:
                self.log_message("REJECTED client certificate CN=%r (allowed=%s)", cn, sorted(allowed_cns))
                body = b"Forbidden: client certificate CN not authorized\n"
                self.close_connection = True
                self.send_response(403)
                self.send_header("Content-Type", "text/plain")
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(body)
                return None
            return cn

        def _send_manifest(self) -> None:
            manifest = {
                "url": f"{url_base}{route_path}",
                "version": fw_version,
                "size": fw_info["size"],
                "crc32": f"0x{fw_info['crc32']:08X}",
                "sha256": fw_info["sha256"],
            }
            body = (json.dumps(manifest, indent=2) + "\n").encode("utf-8")
            self.close_connection = True
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(body)

        def do_HEAD(self) -> None:
            self.close_connection = True
            cn = self._authorize_client()
            if cn is None:
                return
            if self.path == route_path or self.path == "/firmware.bin":
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(fw_info["size"]))
                self.send_header("Connection", "close")
                self.send_header("X-Firmware-SHA256", fw_info["sha256"])
                self.send_header("X-Firmware-CRC32", f"0x{fw_info['crc32']:08X}")
                self.send_header("X-Firmware-Version", fw_version)
                self.end_headers()
                self.log_message("HEAD %s (CN=%s)", self.path, cn)
            else:
                self.send_error(404, "Not Found")

        def do_GET(self) -> None:
            self.close_connection = True
            cn = self._authorize_client()
            if cn is None:
                return

            if self.path == "/manifest.json":
                self._send_manifest()
                return

            if self.path not in (route_path, "/firmware.bin"):
                self.send_error(404, "Not Found")
                return

            data: bytes = fw_info["data"]
            self.log_message(
                "mTLS authenticated CN=%s -> streaming %s (%d bytes, SHA256=%s...)",
                cn,
                fw_info["name"],
                fw_info["size"],
                fw_info["sha256"][:16],
            )
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Connection", "close")
            self.send_header("X-Firmware-SHA256", fw_info["sha256"])
            self.send_header("X-Firmware-CRC32", f"0x{fw_info['crc32']:08X}")
            self.send_header("X-Firmware-Version", fw_version)
            self.end_headers()

            chunk_size = 4096
            sent = 0
            try:
                for offset in range(0, len(data), chunk_size):
                    chunk = data[offset : offset + chunk_size]
                    self.wfile.write(chunk)
                    self.wfile.flush()
                    sent += len(chunk)
            except (BrokenPipeError, ConnectionResetError, ssl.SSLError) as exc:
                self.log_message("Transfer interrupted after %d/%d bytes: %s", sent, len(data), exc)
                return

            self.log_message("Completed streaming %d bytes to CN=%s", sent, cn)
            download_done.set()

    return MtlsOtaHandler


def check_mosquitto_cli(tool: str) -> str:
    path = shutil.which(tool)
    if not path:
        raise RuntimeError(
            f"'{tool}' not found on PATH. Install it with: sudo apt install mosquitto-clients"
        )
    return path


def mqtt_publish(
    broker: str,
    mqtt_port: int,
    certs_dir: Path,
    topic: str,
    payload: str,
) -> None:
    pub_bin = check_mosquitto_cli("mosquitto_pub")
    cmd = [
        pub_bin,
        "-h",
        broker,
        "-p",
        str(mqtt_port),
        "--cafile",
        str(certs_dir / "ca.crt"),
        "--cert",
        str(certs_dir / "mqttx.crt"),
        "--key",
        str(certs_dir / "mqttx.key"),
        "-q",
        "1",
        "-t",
        topic,
        "-m",
        payload,
    ]
    subprocess.run(cmd, check=True)


def start_mqtt_monitor(
    broker: str,
    mqtt_port: int,
    certs_dir: Path,
    status_topic: str,
    stop_on_events: Optional[set[str]] = None,
    timeout_sec: Optional[float] = None,
) -> tuple[subprocess.Popen, threading.Thread, threading.Event]:
    sub_bin = check_mosquitto_cli("mosquitto_sub")
    cmd = [
        sub_bin,
        "-h",
        broker,
        "-p",
        str(mqtt_port),
        "--cafile",
        str(certs_dir / "ca.crt"),
        "--cert",
        str(certs_dir / "mqttx.crt"),
        "--key",
        str(certs_dir / "mqttx.key"),
        "-q",
        "1",
        "-t",
        status_topic,
    ]
    if timeout_sec is not None:
        cmd.extend(["-W", str(int(timeout_sec))])

    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    done_evt = threading.Event()

    def _reader() -> None:
        assert proc.stdout is not None
        for line in proc.stdout:
            line = line.strip()
            if not line:
                continue
            ts = time.strftime("%H:%M:%S")
            try:
                obj = json.loads(line)
                print(f"[{ts}] [MQTT {status_topic}] {json.dumps(obj)}", flush=True)
                ev = obj.get("event")
                if stop_on_events and ev in stop_on_events:
                    done_evt.set()
                    proc.terminate()
                    break
            except json.JSONDecodeError:
                print(f"[{ts}] [MQTT {status_topic}] {line}", flush=True)
        done_evt.set()

    thread = threading.Thread(target=_reader, daemon=True)
    thread.start()
    return proc, thread, done_evt


def build_ssl_context(certs_dir: Path, require_client_cert: bool) -> ssl.SSLContext:
    ca_crt = certs_dir / "ca.crt"
    srv_crt = certs_dir / "server.crt"
    srv_key = certs_dir / "server.key"
    for p in (ca_crt, srv_crt, srv_key):
        if not p.is_file():
            raise FileNotFoundError(
                f"Required TLS file missing: {p}\n"
                f"Generate certificates first: cd mosquitto && ./generate_certs.sh <BROKER_LAN_IP>"
            )

    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.load_cert_chain(certfile=str(srv_crt), keyfile=str(srv_key))
    ctx.load_verify_locations(cafile=str(ca_crt))
    ctx.verify_mode = ssl.CERT_REQUIRED if require_client_cert else ssl.CERT_NONE
    return ctx


def run_mqtt_only_command(args: argparse.Namespace, certs_dir: Path, cmd_name: str) -> int:
    broker = args.broker or args.host or detect_lan_ip()
    if cmd_name == "info":
        payload = json.dumps({"cmd": "info"})
        stop_events = {"info"}
        wait_sec = 10.0
    else:
        payload = json.dumps({"cmd": "rollback"})
        stop_events = {"rollback_rebooting", "rollback_error", "ota_error"}
        wait_sec = 15.0

    print(f"==> Listening on {args.status_topic} via mTLS MQTT ({broker}:{args.mqtt_port})...")
    proc, thread, done_evt = start_mqtt_monitor(
        broker=broker,
        mqtt_port=args.mqtt_port,
        certs_dir=certs_dir,
        status_topic=args.status_topic,
        stop_on_events=stop_events,
        timeout_sec=wait_sec,
    )
    time.sleep(0.4)
    print(f"==> Publishing to {args.cmd_topic}: {payload}")
    try:
        mqtt_publish(broker, args.mqtt_port, certs_dir, args.cmd_topic, payload)
        done_evt.wait(timeout=wait_sec + 1.0)
    finally:
        if proc.poll() is None:
            proc.terminate()
        thread.join(timeout=2.0)
    return 0


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(
        description="ESP32 v5 Mutual TLS HTTPS OTA Server & MQTT Trigger CLI",
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    p.add_argument(
        "-f",
        "--firmware",
        type=Path,
        default=ROOT_DIR / "build" / "esp32_secure_mqtt_led.bin",
        help="Path to compiled ESP32 .bin firmware (default: build/esp32_secure_mqtt_led.bin)",
    )
    p.add_argument(
        "--version",
        default="v5.0.0",
        help="Version label stored in boot_meta (max 31 chars, default: v5.0.0)",
    )
    p.add_argument(
        "--host",
        default=None,
        help="Host LAN IP embedded in the HTTPS URL (must match server.crt SAN; auto-detected if omitted)",
    )
    p.add_argument(
        "--bind",
        default="0.0.0.0",
        help="Local interface to bind HTTPS server on (default: 0.0.0.0)",
    )
    p.add_argument(
        "--port",
        type=int,
        default=8443,
        help="HTTPS OTA server port (default: 8443)",
    )
    p.add_argument(
        "--certs-dir",
        type=Path,
        default=DEFAULT_CERTS_DIR,
        help="Directory containing ca.crt, server.crt, server.key, mqttx.crt, mqttx.key",
    )
    p.add_argument(
        "--allow-cn",
        action="append",
        default=None,
        help="Authorized client certificate CN(s) for mTLS HTTPS (default: esp32-led-subscriber)",
    )
    p.add_argument(
        "--broker",
        default=None,
        help="Mosquitto broker IP/hostname for --trigger/--info/--rollback (defaults to --host)",
    )
    p.add_argument("--mqtt-port", type=int, default=8883, help="Mosquitto MQTTS port (default: 8883)")
    p.add_argument("--cmd-topic", default="led/ota/command", help="MQTT OTA command topic")
    p.add_argument("--status-topic", default="led/ota/status", help="MQTT OTA status topic")
    p.add_argument(
        "--trigger",
        action="store_true",
        help="Publish the OTA update JSON to MQTT automatically and monitor led/ota/status",
    )
    p.add_argument(
        "--corrupt-sha256",
        action="store_true",
        help="Negative test: send an intentionally corrupted SHA-256 in the MQTT trigger",
    )
    p.add_argument(
        "--info",
        action="store_true",
        help="Query remote A/B slot status over mTLS MQTT and exit",
    )
    p.add_argument(
        "--rollback",
        action="store_true",
        help="Trigger remote manual A/B rollback over mTLS MQTT and exit",
    )
    return p.parse_args()


def main() -> int:
    args = parse_args()
    certs_dir = args.certs_dir.resolve()

    if args.info:
        return run_mqtt_only_command(args, certs_dir, "info")
    if args.rollback:
        return run_mqtt_only_command(args, certs_dir, "rollback")

    fw_info = inspect_firmware(args.firmware.resolve())
    host_ip = args.host or detect_lan_ip()
    broker_ip = args.broker or host_ip
    url_base = f"https://{host_ip}:{args.port}"
    fw_url = f"{url_base}/firmware/{fw_info['name']}"

    allowed_cns = set(args.allow_cn) if args.allow_cn else {"esp32-led-subscriber"}
    ssl_ctx = build_ssl_context(certs_dir, require_client_cert=True)

    sha_to_send = fw_info["sha256"]
    if args.corrupt_sha256:
        first_nibble = "0" if sha_to_send[0] != "0" else "f"
        sha_to_send = first_nibble + sha_to_send[1:]

    mqtt_payload = json.dumps(
        {
            "cmd": "update",
            "url": fw_url,
            "sha256": sha_to_send,
            "version": args.version[:31],
        }
    )

    download_done = threading.Event()
    handler_cls = make_handler_class(
        fw_info=fw_info,
        url_base=url_base,
        fw_version=args.version[:31],
        allowed_cns=allowed_cns,
        download_done=download_done,
    )

    httpd = http.server.ThreadingHTTPServer((args.bind, args.port), handler_cls)
    httpd.socket = ssl_ctx.wrap_socket(
        httpd.socket,
        server_side=True,
        do_handshake_on_connect=False,
    )

    print("=" * 72)
    print("ESP32 v5 Mutual TLS (mTLS) HTTPS OTA Server")
    print("=" * 72)
    print(f"  Firmware : {fw_info['path']}")
    print(f"  Size     : {fw_info['size']:,} bytes ({fw_info['size'] / 1024:.1f} KiB / 1728 KiB slot)")
    print(f"  CRC-32   : 0x{fw_info['crc32']:08X}")
    print(f"  SHA-256  : {fw_info['sha256']}")
    if args.corrupt_sha256:
        print(f"  [TEST]   : Sending CORRUPTED SHA-256: {sha_to_send}")
    print(f"  Version  : {args.version[:31]}")
    print(f"  URL      : {fw_url}")
    print(f"  mTLS CN  : {', '.join(sorted(allowed_cns))}")
    print("-" * 72)
    print(f"  MQTT Topic ({args.cmd_topic}):")
    print(f"  {mqtt_payload}")
    print("=" * 72)
    print("Serving over mTLS HTTPS... Press Ctrl+C to stop.\n", flush=True)

    server_thread = threading.Thread(target=httpd.serve_forever, daemon=True)
    server_thread.start()

    sub_proc = None
    try:
        if args.trigger:
            print(f"==> Subscribing to {args.status_topic} on {broker_ip}:{args.mqtt_port}...")
            sub_proc, _, _ = start_mqtt_monitor(
                broker=broker_ip,
                mqtt_port=args.mqtt_port,
                certs_dir=certs_dir,
                status_topic=args.status_topic,
            )
            time.sleep(0.5)
            print(f"==> Publishing OTA trigger to {args.cmd_topic} on {broker_ip}:{args.mqtt_port}...\n")
            mqtt_publish(broker_ip, args.mqtt_port, certs_dir, args.cmd_topic, mqtt_payload)

        while server_thread.is_alive():
            time.sleep(0.5)
    except KeyboardInterrupt:
        print("\nShutting down mTLS HTTPS OTA server...")
    finally:
        httpd.shutdown()
        httpd.server_close()
        if sub_proc is not None and sub_proc.poll() is None:
            sub_proc.terminate()

    return 0


if __name__ == "__main__":
    sys.exit(main())
