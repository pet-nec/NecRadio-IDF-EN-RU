#!/usr/bin/env python3
"""Prepare the files of a GitHub release from dist/ (release step of firmware.yml).

components/web/usb_notice.json is written by release.bat. It is always published as
NecRadio-notice.json: radios from 2.8.14 on read it before they offer an update.

When its "version" is the version being released, that release needs a USB flash. Older
radios do not know the file, but 2.8.10 and newer refuse an image larger than their app
slot and show "reflash over USB". So the update files of such a release get padding past
the slot size. The flash page is built from dist/ and keeps the normal files.
"""
import argparse
import json
import shutil
from pathlib import Path

UPDATES = (
    "NecRadio-update.bin",
    "NecRadio-update-en.bin",
    "NecRadio-devkit-update.bin",
    "NecRadio-devkit-update-en.bin",
)
OTHERS = (
    "NecRadio-full.bin",
    "NecRadio-full-en.bin",
    "bootloader.bin",
    "partition-table.bin",
    "spiffs.bin",
    "storage.bin",
)
SLOT = 0x500000
PADDED = SLOT + 0x10000
PAGE = "https://pet-nec.github.io/NecRadio-IDF-EN-RU/"


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--dist", default="dist")
    p.add_argument("--out", default="release")
    p.add_argument("--notice", default="components/web/usb_notice.json")
    p.add_argument("--version", required=True)
    p.add_argument("--notes", required=True, help="the USB text is put before this file's text")
    a = p.parse_args()

    notice = json.loads(Path(a.notice).read_text(encoding="utf-8"))
    level = notice["level"]
    if type(level) is not int or level < 0:
        raise SystemExit(f"bad level in {a.notice}: {level!r}")
    usb = level > 0 and notice["version"] == a.version
    if usb and not (notice["ru"].strip() and notice["en"].strip()):
        raise SystemExit(f"{a.notice} has no message text")

    dist, out = Path(a.dist), Path(a.out)
    mark = f"NRUSBLVL={level};".encode()
    if mark not in (dist / "bootloader.bin").read_bytes():
        raise SystemExit(f"bootloader.bin has no mark {mark.decode()}: radios would keep asking for a USB flash")
    out.mkdir(parents=True, exist_ok=True)
    for name in OTHERS:
        shutil.copyfile(dist / name, out / name)
    for name in UPDATES:
        data = (dist / name).read_bytes()
        if usb:
            data = data.ljust(PADDED, b"\xff")
        (out / name).write_bytes(data)
    (out / "NecRadio-notice.json").write_text(
        json.dumps(notice, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    if usb:
        notes = Path(a.notes)
        head = (
            f"## ⚠️ Нужна перепрошивка по USB / USB flash required\n\n"
            f"{notice['ru']}\n\n{notice['en']}\n\n{PAGE}\n\n"
            f"Файлы *-update*.bin этого релиза намеренно не ставятся через веб-интерфейс радио. / "
            f"The *-update*.bin files of this release cannot be installed from the radio's web page on purpose.\n\n"
        )
        notes.write_text(head + notes.read_text(encoding="utf-8"), encoding="utf-8")
    print(f"release {a.version}: level {level}, " + ("USB flash required" if usb else "normal web update"))


if __name__ == "__main__":
    main()
