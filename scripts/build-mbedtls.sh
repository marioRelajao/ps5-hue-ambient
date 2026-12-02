#!/usr/bin/env bash
# Builds a static mbedTLS with the payload's minimal config.
#
#   scripts/build-mbedtls.sh ps5    -> deps/ps5/lib/libmbedtls_hue.a
#   scripts/build-mbedtls.sh host   -> deps/host/lib/libmbedtls_hue.a (+ server parts for tests)
#
# The sources are fetched once into deps/src/mbedtls (tag pinned below).
# Every library/*.c is compiled directly with MBEDTLS_CONFIG_FILE, so no
# CMake toolchain is involved; unused modules compile to nothing.
set -euo pipefail

TARGET="${1:-}"
MBEDTLS_TAG="mbedtls-3.6.7"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/deps/src/mbedtls"
OUT="$ROOT/deps/$TARGET"

case "$TARGET" in
  ps5)
    : "${PS5_PAYLOAD_SDK:?set PS5_PAYLOAD_SDK to the installed ps5-payload-sdk}"
    CC="$PS5_PAYLOAD_SDK/bin/prospero-clang"
    AR="$PS5_PAYLOAD_SDK/bin/prospero-ar"
    EXTRA="-DHA_PS5"
    ;;
  host)
    CC="${CC:-cc}"
    AR="${AR:-ar}"
    EXTRA="-DHUE_MBEDTLS_WITH_SERVER"
    ;;
  *)
    echo "usage: $0 ps5|host" >&2
    exit 2
    ;;
esac

if [ ! -d "$SRC/library" ]; then
  mkdir -p "$ROOT/deps/src"
  git clone --depth 1 --branch "$MBEDTLS_TAG" --recurse-submodules --shallow-submodules \
      https://github.com/Mbed-TLS/mbedtls.git "$SRC"
fi

OBJ="$OUT/obj/mbedtls"
rm -rf "$OBJ"
mkdir -p "$OBJ" "$OUT/lib" "$OUT/include"

CFLAGS="-O2 -fPIC -Wall -I$SRC/include -I$SRC/library -I$ROOT/src \
        -DMBEDTLS_CONFIG_FILE=\"mbedtls_config_hue.h\" $EXTRA"

pids=()
for f in "$SRC"/library/*.c; do
  o="$OBJ/$(basename "${f%.c}").o"
  # shellcheck disable=SC2086
  $CC $CFLAGS -c "$f" -o "$o" &
  pids+=($!)
  if [ "${#pids[@]}" -ge "$(nproc 2>/dev/null || echo 4)" ]; then
    wait "${pids[0]}"; pids=("${pids[@]:1}")
  fi
done
for p in "${pids[@]}"; do wait "$p"; done

rm -f "$OUT/lib/libmbedtls_hue.a"
"$AR" rcs "$OUT/lib/libmbedtls_hue.a" "$OBJ"/*.o
rm -rf "$OUT/include/mbedtls" "$OUT/include/psa"
cp -r "$SRC/include/mbedtls" "$SRC/include/psa" "$OUT/include/"
echo "mbedTLS ($MBEDTLS_TAG) -> $OUT/lib/libmbedtls_hue.a"
