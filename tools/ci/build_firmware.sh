#!/usr/bin/env bash
# Build firmware the way flash.ps1 does for a release:
#   dist/NecRadio-full.bin            JC3248 merged image, Russian by default, flash at 0x0
#   dist/NecRadio-full-en.bin         same, English by default (NR_LANG_EN 1 baked in)
#   dist/NecRadio-update.bin          JC3248 universal app, both voices (OTA name)
#   dist/NecRadio-devkit-update.bin   DevKit universal app, both voices
#   dist/NecRadio-update-en.bin, dist/NecRadio-devkit-update-en.bin
#     byte copies of the two above for radios on 2.8.7 and older, which request -en
#   dist/bootloader.bin, partition-table.bin, spiffs.bin, firmware.json
#     pieces the browser flasher writes around an NVS partition it builds itself
#
# Every image holds both voice sets (5 MB app slots, 16 MB flash). The radio picks
# voice, screen text and web page by g_kit.lang_en from NVS.
#
# Kit options of the JC3248 images come from tools/ci/write_jc_headers.py, not from
# the committed headers (flash.ps1 leaves the last flashed kit there, a DevKit broke
# v2.8): Russian, FM, BT, USB host, IR on GPIO44, DAC, encoder, no console. KIT_UNIVERSAL reads
# pins, panel, options and language from NVS, so one NecRadio-update.bin stays the
# file radios download from .../releases/latest/download/NecRadio-update.bin.
#
# NECRADIO_VERSION=1.2.3 (or v1.2.3) writes that version into esp_app_desc and FW_VERSION.
# Unset, the images keep the source version (set(PROJECT_VER "x.y") in CMakeLists.txt,
# written by release.bat), same as a build from Прошить.bat / build.ps1.
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$root"

export IDF_TARGET="${IDF_TARGET:-esp32s3}"
export IDF_CCACHE_ENABLE="${IDF_CCACHE_ENABLE:-1}"

# $1 is 0 or 1: the default language baked into a full (non-universal) image.
set_nr_lang() {
    local n="$1"
    sed -i -E "s/^(#define[[:space:]]+NR_LANG_EN[[:space:]]+)[0-9]+/\\1${n}/" "$kit"
    if ! grep -Eq "^#define[[:space:]]+NR_LANG_EN[[:space:]]+${n}[[:space:]]*\r?$" "$kit"; then
        echo "NR_LANG_EN is not ${n} in ${kit}" >&2
        grep -n "NR_LANG_EN" "$kit" >&2 || true
        exit 1
    fi
}

check_app_bin() {
    python3 - "$1" "$expect" << 'PY'
import pathlib, sys
expect = sys.argv[2]
upd = pathlib.Path(sys.argv[1]).read_bytes()
if not upd or upd[0] != 0xE9:
    raise SystemExit(f"{sys.argv[1]} is not an app image")
off = 24 + 8
magic = int.from_bytes(upd[off:off + 4], "little")
if magic != 0xABCD5432:
    raise SystemExit(f"{sys.argv[1]} esp_app_desc magic is 0x{magic:08X}")
version = upd[off + 16:off + 48].split(b"\x00", 1)[0].decode()
project = upd[off + 48:off + 80].split(b"\x00", 1)[0].decode()
if project != "NecRadio":
    raise SystemExit(f"{sys.argv[1]} project name is {project!r}")
if version != expect:
    raise SystemExit(f"{sys.argv[1]} version is {version!r}, expected {expect!r}")
print(f"{sys.argv[1]} {len(upd)} bytes, version {version}")
PY
}

# Both voice sets must be in the elf: a 48-byte slice from the middle of every
# Russian and English clip is looked up in it.
check_voice() {
    python3 - "$1" << 'PY'
import pathlib, sys
elf = pathlib.Path(sys.argv[1]).read_bytes()
def mark(path):
    data = pathlib.Path(path).read_bytes()
    mid = len(data) // 2
    return data[mid:mid + 48]
clips = ["hello.wav", "hello.mp3", "net_lost.wav", "net_ok.wav"]
pairs = [(f"data/{c}", f"data/en/{c}") for c in clips]
pairs.append(("components/player/clips/doorbell.wav", "components/player/clips/en/doorbell.wav"))
missing = []
for ru, en in pairs:
    if mark(ru) == mark(en):
        raise SystemExit(f"{ru} and {en} share a 48-byte slice")
    for path in (ru, en):
        if mark(path) not in elf:
            missing.append(path)
if missing:
    raise SystemExit(f"{sys.argv[1]} is missing voice clips: {', '.join(missing)}")
print(f"{sys.argv[1]} voice ru+en")
PY
}

# The -en asset is a byte copy of the universal image (radios on 2.8.7 ask for it).
copy_en_alias() {
    cp -f "$1" "$2"
    cmp "$1" "$2"
}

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
    echo "Firmware version: source default (CMakeLists.txt / FW_VERSION, no release tag)"
fi

kit="components/board/include/kit_config.h"
board="components/board/include/board_select.h"
sdk_defaults="sdkconfig.defaults"
kit_backup="$(mktemp)"
board_backup="$(mktemp)"
sdk_backup="$(mktemp)"
cp "$kit" "$kit_backup"
cp "$board" "$board_backup"
cp "$sdk_defaults" "$sdk_backup"
cleanup() {
    cp "$kit_backup" "$kit"
    cp "$board_backup" "$board"
    cp "$sdk_backup" "$sdk_defaults"
    rm -f "$kit_backup" "$board_backup" "$sdk_backup" "$fw_header"
}
trap cleanup EXIT

# The committed headers are whatever kit flash.ps1 wrote last (a DevKit in v2.8).
# Release images are always the JC3248 kit: write it here instead of trusting them.
python3 tools/ci/write_jc_headers.py
if ! grep -Eq '#define KIT_UNIVERSAL 0\r?$' "$kit"; then
    echo "kit_config.h must contain '#define KIT_UNIVERSAL 0' for the full image." >&2
    exit 1
fi
if ! grep -Eq '^#define NEC_BOARD_JC3248\r?$' "$board"; then
    echo "board_select.h was not switched to the JC3248" >&2
    exit 1
fi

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

# No tag: expect the version written in the sources. A fixed "2.1" here failed
# every main build after release.bat bumped the sources to 2.2.
src_ver="$(sed -n -E 's/^[[:space:]]*set\(PROJECT_VER "([0-9]+\.[0-9]+(\.[0-9]+)?)"\).*/\1/p' CMakeLists.txt | head -n 1)"
if [[ -z "$ver" && -z "$src_ver" ]]; then
    echo "No release tag and no set(PROJECT_VER \"x.y\") in CMakeLists.txt" >&2
    exit 1
fi
expect="${ver:-$src_ver}"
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
check_voice build/full/NecRadio.elf
check_voice build/update/NecRadio.elf
if ! strings build/update/NecRadio.elf | grep -F "JC3248W535EN" >/dev/null; then
    echo "JC3248 update image is missing its board name" >&2
    exit 1
fi

copy_en_alias dist/NecRadio-update.bin dist/NecRadio-update-en.bin

echo "=== JC3248 English full image (NR_LANG_EN 1 as the baked default) ==="
set_nr_lang 1
sed -i 's/#define KIT_UNIVERSAL 1/#define KIT_UNIVERSAL 0/' "$kit"
if ! grep -Eq '#define KIT_UNIVERSAL 0\r?$' "$kit"; then
    echo "failed to switch KIT_UNIVERSAL back to 0 for the English full image" >&2
    exit 1
fi
idf.py -B build/full build
idf.py -B build/full merge-bin -f raw -o NecRadio-full-en.bin
if [[ ! -f build/full/NecRadio-full-en.bin ]]; then
    echo "merge-bin did not write build/full/NecRadio-full-en.bin" >&2
    exit 1
fi
cp -f build/full/NecRadio-full-en.bin dist/NecRadio-full-en.bin
check_voice build/full/NecRadio.elf
if [[ $(stat -c%s dist/NecRadio-full-en.bin) -le $(stat -c%s dist/NecRadio-update.bin) ]]; then
    echo "NecRadio-full-en.bin is not larger than the app image" >&2
    exit 1
fi

echo "=== DevKit universal image, both voices ==="
python3 tools/ci/write_devkit_headers.py
if ! grep -Eq '#define KIT_UNIVERSAL 1\r?$' "$kit"; then
    echo "DevKit kit_config.h is not KIT_UNIVERSAL 1" >&2
    exit 1
fi
if ! grep -q '#define NEC_BOARD_S3DEVKIT' "$board"; then
    echo "DevKit board_select.h was not written" >&2
    exit 1
fi
idf.py -B build/devkit build
cp -f build/devkit/NecRadio.bin dist/NecRadio-devkit-update.bin
check_app_bin dist/NecRadio-devkit-update.bin
check_voice build/devkit/NecRadio.elf
if ! strings build/devkit/NecRadio.elf | grep -F "ESP32-S3-DevKit" >/dev/null; then
    echo "DevKit image is missing its board name" >&2
    exit 1
fi
if strings build/devkit/NecRadio.elf | grep -F "JC3248W535EN" >/dev/null; then
    echo "DevKit image contains the JC3248 board name" >&2
    exit 1
fi

copy_en_alias dist/NecRadio-devkit-update.bin dist/NecRadio-devkit-update-en.bin

python3 tools/ci/firmware_manifest.py \
    --build-dir build/full \
    --flasher-args build/full/flasher_args.json \
    --dist dist \
    --version "$expect" \
    --sha "${GITHUB_SHA:-}" \
    --bt bt-companion/NecRadioBT.merged.bin

chmod -R a+rX dist
echo "Done: RU+EN universal images for JC3248 and DevKit (-en are copies), plus both full images"
