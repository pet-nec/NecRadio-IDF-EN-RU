#!/usr/bin/env python3
"""Flash map for the browser flasher, taken from partitions.csv and flasher_args.json.

The site flashes separate images so the NVS partition can be written or left
alone. A merged bin would erase every sector from 0x0 through the end of SPIFFS,
including NVS, and its app is the non-universal build (it overwrites the kit
record on boot). The universal app is NecRadio-update.bin / NecRadio-devkit-update.bin;
it holds both voice sets, so the page has one app per board. The -en files are
byte copies kept for radios on 2.8.7 and older.
"""
import argparse
import hashlib
import json
import sys
from pathlib import Path


REQUIRED = ("nvs", "otadata", "app0", "spiffs")


def parse_partitions(text):
    rows = []
    for raw in text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        parts = [p.strip() for p in line.split(",")]
        if len(parts) < 5 or not parts[0]:
            continue
        name, kind, subtype, offset, size = parts[:5]
        rows.append({
            "name": name,
            "type": kind,
            "subtype": subtype,
            "offset": int(offset, 0),
            "size": int(size, 0),
        })
    return rows


def by_name(rows):
    found = {row["name"]: row for row in rows}
    missing = [name for name in REQUIRED if name not in found]
    if missing:
        raise SystemExit(f"partitions.csv is missing: {', '.join(missing)}")
    for row in found.values():
        if row["offset"] % 4096 or row["size"] % 4096:
            raise SystemExit(f"{row['name']} offset/size is not a multiple of 4096")
    return found


def check_partitions(path):
    found = by_name(parse_partitions(Path(path).read_text(encoding="utf-8")))
    # The browser generator is compared with nvs_partition_gen at this size.
    # A different nvs size still works (buildNvsPartition pads with 0xFF) but
    # the published map must keep matching this table, so a silent edit fails CI.
    expect = {
        "nvs": (0x9000, 0x5000),
        "otadata": (0xE000, 0x2000),
        "app0": (0x10000, 0x500000),
        "spiffs": (0x510000, 0xE0000),
    }
    for name, (offset, size) in expect.items():
        row = found[name]
        if row["offset"] != offset or row["size"] != size:
            raise SystemExit(
                f"{name} is 0x{row['offset']:x}/0x{row['size']:x}, "
                f"the web flasher expects 0x{offset:x}/0x{size:x}"
            )
    print(json.dumps({name: {"offset": found[name]["offset"], "size": found[name]["size"]} for name in REQUIRED}))


def sha256(path):
    h = hashlib.sha256()
    h.update(path.read_bytes())
    return h.hexdigest()


def load_flasher_args(path):
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    files = {}
    for off, rel in data["flash_files"].items():
        files[int(off, 0)] = rel
    settings = data.get("flash_settings") or {}
    return files, settings


def copy_piece(build_dir, files, offset, dest):
    rel = files.get(offset)
    if not rel:
        raise SystemExit(f"flasher_args.json has no file at 0x{offset:x}")
    src = Path(rel)
    if not src.is_absolute():
        src = Path(build_dir) / rel
    if not src.is_file():
        raise SystemExit(f"missing {src}")
    data = src.read_bytes()
    Path(dest).write_bytes(data)
    return data


def build_manifest(args):
    rows = by_name(parse_partitions(Path(args.partitions).read_text(encoding="utf-8")))
    files, settings = load_flasher_args(args.flasher_args)
    dist = Path(args.dist)
    dist.mkdir(parents=True, exist_ok=True)
    boot = copy_piece(args.build_dir, files, 0x0, dist / "bootloader.bin")
    part = copy_piece(args.build_dir, files, 0x8000, dist / "partition-table.bin")
    spiffs_off = rows["spiffs"]["offset"]
    app_off = rows["app0"]["offset"]
    if files.get(app_off) is None:
        raise SystemExit(f"flasher_args.json has no app at 0x{app_off:x}")
    if files.get(spiffs_off) is None:
        raise SystemExit(f"flasher_args.json has no spiffs at 0x{spiffs_off:x}")
    spiffs = copy_piece(args.build_dir, files, spiffs_off, dist / "spiffs.bin")
    if boot[:1] != b"\xe9":
        raise SystemExit("bootloader.bin does not start with the ESP image magic 0xE9")
    if part[:2] != b"\xaa\x50":
        raise SystemExit("partition-table.bin does not start with 0xAA 0x50")
    if len(spiffs) > rows["spiffs"]["size"]:
        raise SystemExit("spiffs.bin is larger than the spiffs partition")
    # Built-in hourly chimes (read-only FAT from chime/), optional: no chime/ folder, no image.
    storage = rows.get("storage")
    storage_bin = None
    if storage and files.get(storage["offset"]) is not None:
        storage_bin = copy_piece(args.build_dir, files, storage["offset"], dist / "storage.bin")
        if len(storage_bin) > storage["size"]:
            raise SystemExit("storage.bin is larger than the storage partition")
    for name in (
        "NecRadio-update.bin",
        "NecRadio-update-en.bin",
        "NecRadio-devkit-update.bin",
        "NecRadio-devkit-update-en.bin",
    ):
        app = (dist / name).read_bytes()
        if not app or app[0] != 0xE9:
            raise SystemExit(f"{name} is not an app image")
        if len(app) > rows["app0"]["size"]:
            raise SystemExit(f"{name} is larger than the ota_0 partition")
    for name in ("NecRadio-update", "NecRadio-devkit-update"):
        if (dist / f"{name}.bin").read_bytes() != (dist / f"{name}-en.bin").read_bytes():
            raise SystemExit(f"{name}-en.bin is not a copy of {name}.bin")
    named = {
        "bootloader": dist / "bootloader.bin",
        "partition": dist / "partition-table.bin",
        "spiffs": dist / "spiffs.bin",
        "jc3248": dist / "NecRadio-update.bin",
        "devkit": dist / "NecRadio-devkit-update.bin",
    }
    if storage_bin is not None:
        named["storage"] = dist / "storage.bin"
    if args.bt:
        # BT companion: plain ESP32, merged Arduino image written whole from 0x0.
        bt = Path(args.bt).read_bytes()
        if len(bt) > 4 * 1024 * 1024:
            raise SystemExit(f"{args.bt} is larger than 4 MB")
        if len(bt) <= 0x100C or bt[0x1000] != 0xE9:
            raise SystemExit(f"{args.bt} has no ESP32 bootloader at 0x1000")
        if bt[0x100C] != 0:
            raise SystemExit(f"{args.bt} bootloader is for chip id {bt[0x100C]}, not ESP32 (0)")
        (dist / "NecRadioBT.bin").write_bytes(bt)
        named["bt"] = dist / "NecRadioBT.bin"
    manifest = {
        "ready": True,
        "version": args.version,
        "sha": args.sha or "",
        "flashMode": settings.get("flash_mode", "qio"),
        "flashFreq": settings.get("flash_freq", "80m"),
        "flashSize": settings.get("flash_size", "16MB"),
        "offsets": {
            "bootloader": 0,
            "partition": 0x8000,
            "nvs": rows["nvs"]["offset"],
            "nvsSize": rows["nvs"]["size"],
            "otadata": rows["otadata"]["offset"],
            "otadataSize": rows["otadata"]["size"],
            "app": rows["app0"]["offset"],
            "appSize": rows["app0"]["size"],
            "spiffs": rows["spiffs"]["offset"],
            "spiffsSize": rows["spiffs"]["size"],
            **({"storage": storage["offset"], "storageSize": storage["size"]} if storage_bin is not None else {}),
        },
        "files": {key: f"firmware/{path.name}" for key, path in named.items()},
        "sha256": {key: sha256(path) for key, path in named.items()},
    }
    out = dist / "firmware.json"
    out.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"wrote {out}")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--check-partitions")
    p.add_argument("--partitions", default="partitions.csv")
    p.add_argument("--flasher-args")
    p.add_argument("--build-dir")
    p.add_argument("--dist")
    p.add_argument("--version", default="2.1")
    p.add_argument("--sha", default="")
    p.add_argument("--bt", help="BT companion merged image (bt-companion/NecRadioBT.merged.bin)")
    args = p.parse_args()
    if args.check_partitions:
        check_partitions(args.check_partitions)
        return
    if not args.flasher_args or not args.build_dir or not args.dist:
        p.error("need --flasher-args, --build-dir and --dist")
    build_manifest(args)


if __name__ == "__main__":
    try:
        main()
    except BrokenPipeError:
        sys.exit(0)
