#!/usr/bin/env bash
# Build the JC3248 firmware the way flash.ps1 does for a release:
#   dist/NecRadio-full.bin    merged image (bootloader, partitions, app, SPIFFS), flash at 0x0
#   dist/NecRadio-update.bin  app image for the web/OTA update (KIT_UNIVERSAL 1)
#
# Kit options are the committed headers (board_select.h, kit_config.h), which match
# flash_settings.json for this board: Russian, FM, BT, USB host, IR on GPIO44.
# DAC and encoder are not in the json; they stay as kit_config.h left them.
# Language of an already flashed radio is not in the update bin: KIT_UNIVERSAL
# reads pins, panel, options and language from NVS. One NecRadio-update.bin is the
# file the radio downloads from .../releases/latest/download/NecRadio-update.bin.
#
# NECRADIO_VERSION=1.2.3 (or v1.2.3) writes that version into esp_app_desc and FW_VERSION.
# Unset, both stay 2.1, same as a build from Прошить.bat / build.ps1.
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$root"

export IDF_TARGET="${IDF_TARGET:-esp32s3}"
export IDF_CCACHE_ENABLE="${IDF_CCACHE_ENABLE:-1}"

ver="${NECRADIO_VERSION:-}"
ver="${ver#v}"
fw_header="components/app/include/fw_version.h"
if [[ -n "$ver" ]]; then
    if [[ ! "$ver" =~ ^[0-9A-Za-z._+-]+$ ]]; then
        echo "NECRADIO_VERSION must look like 1.2.3, got: ${ver}" >&2
        exit 1
    fi
    # 31 characters: esp_app_desc.version is 32 bytes including the NUL.
    if [[ "${#ver}" -gt 31 ]]; then
        echo "NECRADIO_VERSION is longer than 31 characters: ${ver}" >&2
        exit 1
    fi
    export NECRADIO_VERSION="$ver"
    printf '%s\n' '#pragma once' "/* Written by tools/ci/build_firmware.sh from the Git tag. */" "#define FW_VERSION \"${ver}\"" > "$fw_header"
    echo "Firmware version ${ver}"
else
    rm -f "$fw_header"
    echo "Firmware version 2.1 (source default)"
fi

kit="components/board/include/kit_config.h"
if ! grep -Eq '#define KIT_UNIVERSAL 0\r?$' "$kit"; then
    echo "kit_config.h must contain '#define KIT_UNIVERSAL 0' before this script runs." >&2
    exit 1
fi
kit_backup="$(mktemp)"
cp "$kit" "$kit_backup"
cleanup() {
    cp "$kit_backup" "$kit"
    rm -f "$kit_backup" "$fw_header"
}
trap cleanup EXIT

mkdir -p dist

echo "=== full image (KIT_UNIVERSAL 0, settings baked in) ==="
idf.py -B build/full build
idf.py -B build/full merge-bin -f raw -o NecRadio-full.bin
if [[ ! -f build/full/NecRadio-full.bin ]]; then
    echo "merge-bin did not write build/full/NecRadio-full.bin" >&2
    find build/full -name '*.bin' -printf '%p %s\n' >&2 || true
    exit 1
fi
cp -f build/full/NecRadio-full.bin dist/NecRadio-full.bin

echo "=== update image (KIT_UNIVERSAL 1, same kit as a fallback) ==="
sed -i 's/#define KIT_UNIVERSAL 0/#define KIT_UNIVERSAL 1/' "$kit"
if ! grep -Eq '#define KIT_UNIVERSAL 1\r?$' "$kit"; then
    echo "failed to switch KIT_UNIVERSAL to 1" >&2
    exit 1
fi
idf.py -B build/update build
cp -f build/update/NecRadio.bin dist/NecRadio-update.bin

expect="${ver:-2.1}"
python3 - "$expect" << 'PY'
import pathlib, sys
expect = sys.argv[1]
upd = pathlib.Path("dist/NecRadio-update.bin").read_bytes()
full = pathlib.Path("dist/NecRadio-full.bin").read_bytes()
if not upd or upd[0] != 0xE9:
    raise SystemExit("NecRadio-update.bin is not an app image (expected magic 0xE9)")
if len(full) <= len(upd):
    raise SystemExit("NecRadio-full.bin is not larger than the app image")
# Same bytes netupd.c reads: image header + first segment header + esp_app_desc_t.
# esp_image_header_t is 24 bytes, esp_image_segment_header_t is 8, then the
# description (magic, secure_version, reserv1[2], version[32], project_name[32]).
off = 24 + 8
if off + 80 > len(upd):
    raise SystemExit("NecRadio-update.bin is too small for an app description")
magic = int.from_bytes(upd[off:off + 4], "little")
if magic != 0xABCD5432:
    raise SystemExit(f"esp_app_desc magic is 0x{magic:08X}, the radio would reject this file")
version = upd[off + 16:off + 48].split(b"\x00", 1)[0].decode()
project = upd[off + 48:off + 80].split(b"\x00", 1)[0].decode()
if project != "NecRadio":
    raise SystemExit(f"project name is {project!r}, expected NecRadio")
if version != expect:
    raise SystemExit(f"image version is {version!r}, expected {expect!r}")
print(f"NecRadio-update.bin {len(upd)} bytes, version {version}")
print(f"NecRadio-full.bin   {len(full)} bytes")
PY

# grep -q closes the pipe early; with pipefail that looks like a failure (SIGPIPE).
# Read the whole stream. -F so the dot in 2.1 is literal.
if ! strings build/update/NecRadio.elf | grep -F "NecRadio/${expect}" >/dev/null; then
    echo "FW_VERSION ${expect} was not linked into the update image" >&2
    exit 1
fi
if ! strings build/full/NecRadio.elf | grep -F "NecRadio/${expect}" >/dev/null; then
    echo "FW_VERSION ${expect} was not linked into the full image" >&2
    exit 1
fi

chmod -R a+rX dist
echo "Done: dist/NecRadio-update.bin dist/NecRadio-full.bin"
