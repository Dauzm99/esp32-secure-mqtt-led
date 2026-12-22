#!/usr/bin/env bash
set -euo pipefail

# Build helper and one-time USB-UART bootloader installer for ESP32 v4 (no JTAG required).
#
# Usage:
#   ./tools/build_and_install.sh build-all
#   ./tools/build_and_install.sh build-bootloader
#   ./tools/build_and_install.sh build-app
#   ./tools/build_and_install.sh build-test-app
#   ./tools/build_and_install.sh install-bootloader /dev/ttyUSB0

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$ROOT_DIR/build"
FQBN="esp32:esp32:esp32"

sync_partitions() {
  cp "$ROOT_DIR/partitions.csv" "$ROOT_DIR/bootloader/partitions.csv"
  cp "$ROOT_DIR/partitions.csv" "$ROOT_DIR/MQTT/partitions.csv"
  cp "$ROOT_DIR/partitions.csv" "$ROOT_DIR/test_app/partitions.csv"
}

build_sketch() {
  local name="$1"
  local sketch_dir="$2"
  local out_dir="$BUILD_DIR/$name"
  mkdir -p "$out_dir"
  echo "==> Building $name ($sketch_dir)..."
  arduino-cli compile \
    --fqbn "$FQBN" \
    --output-dir "$out_dir" \
    "$sketch_dir"
  echo "    Output: $out_dir/${name}.ino.bin"
}

install_bootloader() {
  local port="${1:-/dev/ttyUSB0}"
  local bl_dir="$BUILD_DIR/bootloader"

  if [[ ! -f "$bl_dir/bootloader.ino.bootloader.bin" || ! -f "$bl_dir/bootloader.ino.partitions.bin" || ! -f "$bl_dir/bootloader.ino.bin" ]]; then
    echo "Bootloader build artifacts missing; building bootloader first..."
    sync_partitions
    build_sketch "bootloader" "$ROOT_DIR/bootloader"
  fi

  # Create an erased 8 KB otadata image (all 0xFF) so ESP32 stage-2 boots 'factory' (0x10000)
  local blank_otadata="$bl_dir/otadata_factory.bin"
  python3 -c "open('$blank_otadata', 'wb').write(b'\xff' * 0x2000)"

  echo "==> One-time USB-UART install of v4 minimal bootloader on $port (no JTAG)..."
  echo "    0x001000 -> ESP32 stage-2 bootstrap (bootloader.ino.bootloader.bin)"
  echo "    0x008000 -> Custom partition table  (bootloader.ino.partitions.bin)"
  echo "    0x00E000 -> Blank otadata (0xFF)    (selects factory @ 0x10000)"
  echo "    0x010000 -> Custom UART bootloader  (bootloader.ino.bin)"
  esptool --chip esp32 --port "$port" --baud 460800 \
    --before default-reset --after hard-reset write-flash -z \
    0x1000  "$bl_dir/bootloader.ino.bootloader.bin" \
    0x8000  "$bl_dir/bootloader.ino.partitions.bin" \
    0xE000  "$blank_otadata" \
    0x10000 "$bl_dir/bootloader.ino.bin"

  echo "==> Bootloader installed! Flash applications over UART with:"
  echo "    python3 tools/uart_flasher.py --port $port --firmware build/test_app/test_app.ino.bin --monitor 6"
  echo "    python3 tools/uart_flasher.py --port $port --firmware build/MQTT/MQTT.ino.bin --monitor 6"
}

cmd="${1:-help}"
case "$cmd" in
  build-bootloader)
    sync_partitions
    build_sketch "bootloader" "$ROOT_DIR/bootloader"
    ;;
  build-app)
    sync_partitions
    build_sketch "MQTT" "$ROOT_DIR/MQTT"
    ;;
  build-test-app)
    sync_partitions
    build_sketch "test_app" "$ROOT_DIR/test_app"
    ;;
  build-all)
    sync_partitions
    build_sketch "bootloader" "$ROOT_DIR/bootloader"
    build_sketch "test_app" "$ROOT_DIR/test_app"
    build_sketch "MQTT" "$ROOT_DIR/MQTT"
    ;;
  install-bootloader)
    install_bootloader "${2:-/dev/ttyUSB0}"
    ;;
  *)
    echo "Usage: $0 {build-all|build-bootloader|build-app|build-test-app|install-bootloader [PORT]}"
    exit 1
    ;;
esac
