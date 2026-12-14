#!/bin/sh
set -eu
PROJECT_ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
export PLATFORMIO_CORE_DIR="${PLATFORMIO_CORE_DIR:-$PROJECT_ROOT/.deps/platformio}"
python3 "$PROJECT_ROOT/tools/fetch_nimble.py"
if [ -x "$PROJECT_ROOT/.venv/bin/pio" ]; then
  PORT_PIO="$PROJECT_ROOT/.venv/bin/pio"
else
  PORT_PIO=pio
fi
"$PORT_PIO" run -d "$PROJECT_ROOT/firmware/esp32-c3" "$@"
mkdir -p "$PROJECT_ROOT/dist/esp32-c3"
for PORT_FILE in firmware.bin bootloader.bin partitions.bin; do
  cp "$PROJECT_ROOT/firmware/esp32-c3/.pio/build/esp32-c3-zero/$PORT_FILE" "$PROJECT_ROOT/dist/esp32-c3/"
done
cp "$PLATFORMIO_CORE_DIR/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin" "$PROJECT_ROOT/dist/esp32-c3/"
# esptool merge_bin pads each component to its flash offset. One image can be
# written at 0x0, without copying PIO's environment-specific upload settings.
cd "$PROJECT_ROOT/firmware/esp32-c3"
"$PORT_PIO" pkg exec -p tool-esptoolpy -- \
  esptool.py --chip esp32c3 merge_bin -o "$PROJECT_ROOT/dist/esp32-c3/tesla_port_c3_full.bin" \
  --flash_mode dio --flash_size 4MB 0x0 "$PROJECT_ROOT/dist/esp32-c3/bootloader.bin" \
  0x8000 "$PROJECT_ROOT/dist/esp32-c3/partitions.bin" \
  0xe000 "$PROJECT_ROOT/dist/esp32-c3/boot_app0.bin" \
  0x10000 "$PROJECT_ROOT/dist/esp32-c3/firmware.bin"

python3 "$PROJECT_ROOT/tools/firmware_package.py" "$PROJECT_ROOT/dist/esp32-c3/firmware.bin" --target c3 --output "$PROJECT_ROOT/dist/esp32-c3/tesla_port_c3.tpfw"
