#!/bin/sh
set -eu
PROJECT_ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
PORT_RP_BUILD_DIR=build-rp2350-ota PORT_RP_DIST_DIR=dist/rp2350-ota sh "$PROJECT_ROOT/tools/build_rp2350.sh" -DPORT_ENABLE_OTA=ON "$@"
if [ -n "${PICOTOOL_PATH:-}" ]; then
  RP_PICOTOOL="$PICOTOOL_PATH"
elif [ -x "$PROJECT_ROOT/../auto-kvm/.deps/picotool/install/picotool/picotool" ]; then
  RP_PICOTOOL="$PROJECT_ROOT/../auto-kvm/.deps/picotool/install/picotool/picotool"
else
  RP_PICOTOOL=picotool
fi
"$RP_PICOTOOL" partition create "$PROJECT_ROOT/firmware/rp2350/partitions.json" "$PROJECT_ROOT/dist/rp2350-ota/partition_installer.uf2"
python3 "$PROJECT_ROOT/tools/firmware_package.py" "$PROJECT_ROOT/dist/rp2350-ota/tesla_can_rp2350.uf2" --target rp2350 --output "$PROJECT_ROOT/dist/rp2350-ota/tesla_port_rp2350.tpfw"
