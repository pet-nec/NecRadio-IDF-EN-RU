import argparse
import time

import serial


parser = argparse.ArgumentParser()
parser.add_argument("--port", default="COM16")
parser.add_argument("--seconds", type=float, default=30)
parser.add_argument("--reset", action="store_true")
args = parser.parse_args()

with serial.Serial(args.port, 115200, timeout=0.2) as port:
    if args.reset:
        port.dtr = False
        port.rts = True
        time.sleep(0.08)
        port.rts = False
    deadline = time.time() + args.seconds
    while time.time() < deadline:
        line = port.readline()
        if line:
            print(line.decode("utf-8", "replace").rstrip(), flush=True)
