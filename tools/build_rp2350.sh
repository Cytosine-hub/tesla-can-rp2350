#!/bin/sh
set -eu
PROJECT_ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if [ -z "${PICO_SDK_PATH:-}" ]; then
  if [ -d "$PROJECT_ROOT/.deps/pico-sdk" ]; then
    PICO_SDK_PATH="$PROJECT_ROOT/.deps/pico-sdk"
  elif [ -d "$PROJECT_ROOT/../auto-kvm/.deps/pico-sdk" ]; then
    PICO_SDK_PATH="$PROJECT_ROOT/../auto-kvm/.deps/pico-sdk"
  else
    echo 'Set PICO_SDK_PATH to a Pico SDK >= 2.0 checkout (with TinyUSB submodule).' >&2
    exit 1
  fi
fi
set -- -DPICO_SDK_PATH="$PICO_SDK_PATH" -DCMAKE_BUILD_TYPE=Release "$@"
LOCAL_ARM="$PROJECT_ROOT/../auto-kvm/.deps/arm-gnu-toolchain-14.2.rel1-darwin-arm64-arm-none-eabi"
if [ -n "${PICO_TOOLCHAIN_PATH:-}" ]; then
  set -- "$@" -DPICO_TOOLCHAIN_PATH="$PICO_TOOLCHAIN_PATH"
elif [ -d "$LOCAL_ARM" ]; then
  set -- "$@" -DPICO_TOOLCHAIN_PATH="$LOCAL_ARM"
fi
cmake -S "$PROJECT_ROOT/firmware/rp2350" -B "$PROJECT_ROOT/build-rp2350" "$@"
cmake --build "$PROJECT_ROOT/build-rp2350" --parallel 4
mkdir -p "$PROJECT_ROOT/dist/rp2350"
cp "$PROJECT_ROOT/build-rp2350/tesla_can_rp2350.uf2" "$PROJECT_ROOT/dist/rp2350/"
cp "$PROJECT_ROOT/build-rp2350/tesla_can_rp2350.elf" "$PROJECT_ROOT/dist/rp2350/"
