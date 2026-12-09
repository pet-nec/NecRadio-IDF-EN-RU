import argparse


parser = argparse.ArgumentParser(description="Extract a byte range from an esptool flash backup")
parser.add_argument("input")
parser.add_argument("output")
parser.add_argument("offset", type=lambda value: int(value, 0))
parser.add_argument("size", type=lambda value: int(value, 0))
args = parser.parse_args()

with open(args.input, "rb") as source:
    source.seek(args.offset)
    data = source.read(args.size)
if len(data) != args.size:
    raise SystemExit(f"short input: expected {args.size}, read {len(data)}")
with open(args.output, "wb") as destination:
    destination.write(data)
