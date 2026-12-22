#!/usr/bin/env bash
set -euo pipefail

# Native ESP-IDF build helper & one-time USB-UART bootloader installer (no JTAG required).
#
# Usage:
#   ./tools/idf_build_and_install.sh build-all
#   ./tools/idf_build_and_install.sh build-bootloader
#   ./tools/idf_build_and_install.sh build-app
#   ./tools/idf_build_and_install.sh build-test-app
#   ./tools/idf_build_and_install.sh install-bootloader /dev/ttyUSB0

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

# Activate ESP-IDF automatically if idf.py is not already on PATH
if ! command -v idf.py >/dev/null 2>&1; then
  set +u
  if [[ -f "$HOME/.espressif/tools/activate_idf_v6.1.1.sh" ]]; then
    # shellcheck disable=SC1091
    source "$HOME/.espressif/tools/activate_idf_v6.1.1.sh" >/dev/null
  elif [[ -n "${IDF_PATH:-}" && -f "$IDF_PATH/export.sh" ]]; then
    # shellcheck disable=SC1091
    source "$IDF_PATH/export.sh" >/dev/null
  else
    echo "Error: idf.py not found and ESP-IDF activation script missing." >&2
    exit 1
  fi
  set -u
fi

build_project() {
  local label="$1"
  local proj_dir="$2"
  echo "==> Building ESP-IDF project: $label ($proj_dir)..."
  (
    cd "$proj_dir"
    idf.py set-target esp32 >/dev/null 2>&1 || true
    idf.py build
  )
}

install_bootloader() {
  local port="${1:-/dev/ttyUSB0}"
  local bl_build="$ROOT_DIR/firmware/bootloader/build"

  if [[ ! -f "$bl_build/bootloader/bootloader.bin" || ! -f "$bl_build/partition_table/partition-table.bin" || ! -f "$bl_build/esp32_uart_bootloader.bin" ]]; then
    echo "Bootloader build artifacts missing; building firmware/bootloader first..."
    build_project "uart_bootloader" "$ROOT_DIR/firmware/bootloader"
  fi

  local blank_otadata="$bl_build/otadata_factory.bin"
  python3 -c "open('$blank_otadata', 'wb').write(b'\xff' * 0x2000)"

  echo "==> One-time USB-UART install of Native ESP-IDF v4 bootloader on $port (no JTAG)..."
  echo "    0x001000 -> ESP-IDF stage-2 bootstrap  (bootloader/bootloader.bin)"
  echo "    0x008000 -> Custom partition table     (partition_table/partition-table.bin)"
  echo "    0x00E000 -> Blank otadata (0xFF)       (selects uart_boot @ 0x10000)"
  echo "    0x010000 -> Custom UART bootloader     (esp32_uart_bootloader.bin)"

  python3 -m esptool --chip esp32 --port "$port" --baud 460800 \
    --before default-reset --after hard-reset write-flash -z \
    0x1000  "$bl_build/bootloader/bootloader.bin" \
    0x8000  "$bl_build/partition_table/partition-table.bin" \
    0xE000  "$blank_otadata" \
    0x10000 "$bl_build/esp32_uart_bootloader.bin"

  echo "==> Native ESP-IDF UART Bootloader installed! Flash applications over UART with:"
  echo "    python3 tools/uart_flasher.py --port $port --firmware firmware/test_app/build/esp32_test_app.bin --version test-app-idf --monitor 6"
  echo "    python3 tools/uart_flasher.py --port $port --firmware build/esp32_secure_mqtt_led.bin --version mqtt-v4-idf --monitor 10"
}

cmd="${1:-help}"
case "$cmd" in
  build-bootloader)
    build_project "uart_bootloader" "$ROOT_DIR/firmware/bootloader"
    ;;
  build-app)
    build_project "main_app" "$ROOT_DIR"
    ;;
  build-test-app)
    build_project "test_app" "$ROOT_DIR/firmware/test_app"
    ;;
  build-all)
    build_project "uart_bootloader" "$ROOT_DIR/firmware/bootloader"
    build_project "test_app" "$ROOT_DIR/firmware/test_app"
    build_project "main_app" "$ROOT_DIR"
    ;;
  install-bootloader)
    install_bootloader "${2:-/dev/ttyUSB0}"
    ;;
  *)
    echo "Usage: $0 {build-all|build-bootloader|build-app|build-test-app|install-bootloader [PORT]}"
    exit 1
    ;;
esac
