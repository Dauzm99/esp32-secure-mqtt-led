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
    if [[ -f sdkconfig && sdkconfig.defaults -nt sdkconfig ]]; then
      echo "    sdkconfig.defaults updated -> refreshing sdkconfig..."
      rm -f sdkconfig
    fi
    idf.py set-target esp32 >/dev/null 2>&1 || true
    idf.py build
  )
}

build_crash_test() {
  local proj_dir="$ROOT_DIR/firmware/test_app"
  local out_dir="$proj_dir/build_crash_test"
  local crash_defaults="$out_dir/sdkconfig.crash"
  echo "==> Building deliberately-crashing test_app (for live A/B auto-rollback demo)..."
  mkdir -p "$out_dir"
  printf 'CONFIG_TEST_APP_SIMULATE_CRASH=y\n' > "$crash_defaults"
  rm -f "$out_dir/sdkconfig"
  (
    cd "$proj_dir"
    idf.py -B "$out_dir" \
      -D SDKCONFIG="$out_dir/sdkconfig" \
      -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;$crash_defaults" \
      build
  )
  echo "    Output: $out_dir/esp32_test_app.bin"
}

install_bootloader() {
  local port="${1:-/dev/ttyUSB0}"
  local bl_build="$ROOT_DIR/firmware/bootloader/build"

  if [[ ! -f "$bl_build/bootloader/bootloader.bin" || ! -f "$bl_build/partition_table/partition-table.bin" || ! -f "$bl_build/esp32_uart_bootloader.bin" ]]; then
    echo "Bootloader build artifacts missing; building firmware/bootloader first..."
    build_project "uart_bootloader" "$ROOT_DIR/firmware/bootloader"
  fi

  local blank_otadata="$bl_build/otadata_factory.bin"
  local blank_meta="$bl_build/boot_meta_blank.bin"
  python3 -c "open('$blank_otadata', 'wb').write(b'\xff' * 0x2000); open('$blank_meta', 'wb').write(b'\xff' * 0x1000)"

  echo "==> One-time USB-UART install of Native ESP-IDF v4.1 A/B bootloader on $port (no JTAG)..."
  echo "    0x001000 -> ESP-IDF stage-2 bootstrap  (bootloader/bootloader.bin, rollback enabled)"
  echo "    0x008000 -> Custom A/B partition table (app_0 @ 0x70000, app_1 @ 0x220000)"
  echo "    0x00E000 -> Blank otadata (0xFF)       (selects uart_boot @ 0x10000)"
  echo "    0x010000 -> Custom UART A/B bootloader (esp32_uart_bootloader.bin)"
  echo "    0x3D0000 -> Blank boot_meta (0xFF)     (resets A/B slot metadata)"

  python3 -m esptool --chip esp32 --port "$port" --baud 460800 \
    --before default-reset --after hard-reset write-flash -z \
    0x1000   "$bl_build/bootloader/bootloader.bin" \
    0x8000   "$bl_build/partition_table/partition-table.bin" \
    0xE000   "$blank_otadata" \
    0x10000  "$bl_build/esp32_uart_bootloader.bin" \
    0x3D0000 "$blank_meta"

  echo "==> Native ESP-IDF A/B UART Bootloader installed! Flash initial app over UART with:"
  echo "    python3 tools/uart_flasher.py --port $port --firmware build/esp32_secure_mqtt_led.bin --version mqtt-v5.0 --monitor 10"
  echo "    python3 tools/uart_flasher.py --port $port --firmware firmware/test_app/build/esp32_test_app.bin --version test-app-v4.1 --monitor 6"
  echo "    python3 tools/uart_flasher.py --port $port --rollback --monitor 10"
  echo ""
  echo "==> Once v5 is running, push subsequent firmware updates over MQTT + mTLS HTTPS OTA:"
  echo "    python3 tools/ota_server.py --host <BROKER_LAN_IP> --firmware build/esp32_secure_mqtt_led.bin --version v5.0.1 --trigger"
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
  build-crash-test)
    build_crash_test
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
    echo "Usage: $0 {build-all|build-bootloader|build-app|build-test-app|build-crash-test|install-bootloader [PORT]}"
    exit 1
    ;;
esac
