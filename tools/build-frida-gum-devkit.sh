#!/usr/bin/env bash
# build-frida-gum-devkit.sh -- build the frida-gum gumjs devkit and install it
# into out/frida-gum-built{,-armv7}/ (the layout build.ps1 consumes):
#
#   android-arm64 (default): out/frida-gum-built/
#     out/frida-gum-built/frida-gumjs.h
#     out/frida-gum-built/libfrida-gumjs.a
#     out/frida-gum-built/gum/gumenumtypes.h
#     out/frida-gum-built/stub-include/glib-object.h
#   android-arm:            out/frida-gum-built-armv7/ (same file layout)
#
# The frida configure script has no --build-dir option, so switching hosts
# wipes build/ (tracked via build/.fkiab-host stamp).
#
# Tested on: Ubuntu (WSL2). Requirements on PATH/env:
#   - ANDROID_NDK_ROOT  -> Android NDK (r29/r30 both tested)
#   - node >= 20        -> on PATH
#   - python3, git, ninja, pkg-config, cmake (releng/meson fetches what it needs)
#
# Usage:
#   export ANDROID_NDK_ROOT=/path/to/android-ndk-r30
#   ./tools/build-frida-gum-devkit.sh /path/to/frida-gum-checkout [android-arm64|android-arm]
set -euo pipefail

FRIDA_GUM_DIR="${1:-}"
if [ -z "$FRIDA_GUM_DIR" ]; then
  echo "usage: $0 /path/to/frida-gum-checkout [android-arm64|android-arm]" >&2
  exit 1
fi
HOST="${2:-android-arm64}"
# ANDROID_NDK_ROOT is optional: when unset, frida's releng downloads and uses
# its own Android SDK/NDK toolchain. If set, it must be NDK r30+ (r29 is
# rejected by current frida releng).

FRIDA_GUM_DIR="$(cd "$FRIDA_GUM_DIR" && pwd)"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
GUM_ROOT="$(dirname "$SCRIPT_DIR")"
case "$HOST" in
  android-arm64) OUT_DIR="$GUM_ROOT/out/frida-gum-built" ;;
  android-arm)   OUT_DIR="$GUM_ROOT/out/frida-gum-built-armv7" ;;
  *) echo "unsupported host: $HOST (use android-arm64 or android-arm)" >&2; exit 1 ;;
esac

cd "$FRIDA_GUM_DIR"

if [ ! -f releng/meson/meson.py ]; then
  git submodule update --init --recursive --depth 1
fi

# frida's configure always uses build/ -- wipe it when the host changed.
if [ -f build/build.ninja ] && [ "$(cat build/.fkiab-host 2>/dev/null)" != "$HOST" ]; then
  echo "host changed to $HOST -- wiping build/"
  rm -rf build
fi

if [ ! -f build/build.ninja ]; then
  # flags as used by frida-gum CI (.cirrus.yml), plus the android cross target
  # --disable-v8: QuickJS-only devkit (V8 would 3.5x the static lib for no gain)
  ./configure --host="$HOST" --enable-gumjs --disable-v8 \
    --with-devkits=gumjs --disable-tests
  echo "$HOST" > build/.fkiab-host
else
  echo "already configured for $HOST (wipe build/ to reconfigure)"
fi

ninja -C build -j"$(nproc)" \
  bindings/gumjs/devkit/libfrida-gumjs.a \
  bindings/gumjs/devkit/frida-gumjs.h \
  bindings/gumjs/libfrida-gumjs-1.0.a \
  gum/libfrida-gum-1.0.a

mkdir -p "$OUT_DIR/gum" "$OUT_DIR/stub-include"
cp build/bindings/gumjs/devkit/frida-gumjs.h    "$OUT_DIR/"
cp build/bindings/gumjs/devkit/libfrida-gumjs.a "$OUT_DIR/"
cp build/gum/gumenumtypes.h "$OUT_DIR/gum/"
echo '/* stub: real glib-object content is inlined in frida-gumjs.h before gumenumtypes.h */' \
  > "$OUT_DIR/stub-include/glib-object.h"

echo "frida-gum devkit ($HOST) installed to $OUT_DIR"
ls -la "$OUT_DIR" "$OUT_DIR/gum" "$OUT_DIR/stub-include"
