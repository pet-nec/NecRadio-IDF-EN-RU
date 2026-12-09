import argparse
import csv
import struct


parser = argparse.ArgumentParser(description="Recover Arduino Preferences WiFi strings from a flash image")
parser.add_argument("flash")
parser.add_argument("csv")
parser.add_argument("--offset", type=lambda value: int(value, 0), default=0x9000)
parser.add_argument("--size", type=lambda value: int(value, 0), default=0x6000)
args = parser.parse_args()

with open(args.flash, "rb") as source:
    source.seek(args.offset)
    partition = source.read(args.size)

entries = []
for page_offset in range(0, len(partition), 4096):
    page = partition[page_offset : page_offset + 4096]
    for slot in range(126):
        offset = 64 + slot * 32
        entry = page[offset : offset + 32]
        if len(entry) != 32 or entry == b"\xff" * 32:
            continue
        key = entry[8:24].split(b"\0", 1)[0].decode("utf-8", "ignore")
        entries.append((page_offset, slot, entry, key, page))

namespace = None
for _, _, entry, key, _ in entries:
    if entry[1] == 0x01 and key == "wifi":
        namespace = entry[24]
if namespace is None:
    raise SystemExit("wifi namespace not found")

values = {}
for _, slot, entry, key, page in entries:
    if entry[0] != namespace or entry[1] != 0x21 or key not in {"ssid", "pass"}:
        continue
    span = entry[2]
    length = struct.unpack_from("<H", entry, 24)[0]
    payload = b"".join(page[64 + (slot + index) * 32 : 64 + (slot + index + 1) * 32]
                       for index in range(1, span))
    values[key] = payload[:length].split(b"\0", 1)[0].decode("utf-8")

if not values.get("ssid"):
    raise SystemExit("SSID not found")
with open(args.csv, "w", newline="", encoding="utf-8") as output:
    writer = csv.writer(output)
    writer.writerow(["key", "type", "encoding", "value"])
    writer.writerow(["wifi", "namespace", "", ""])
    writer.writerow(["ssid", "data", "string", values["ssid"]])
    writer.writerow(["pass", "data", "string", values.get("pass", "")])
print(f"Recovered WiFi namespace (SSID length {len(values['ssid'])}, password length {len(values.get('pass', ''))})")
