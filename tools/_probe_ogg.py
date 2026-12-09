import urllib.request, time

url = "http://harddanceradio.ddns.is74.ru:9000/russian.ogg"
req = urllib.request.Request(url, headers={"User-Agent": "VLC/3.0"})
t0 = time.time()
n = 0
buf = bytearray()
with urllib.request.urlopen(req, timeout=15) as r:
    print("ctype", r.headers.get("Content-Type"))
    print("icy-br", r.headers.get("icy-br"))
    print("info", r.headers.get("ice-audio-info"))
    print("name", r.headers.get("icy-name"))
    while time.time() - t0 < 4.0:
        chunk = r.read(16384)
        if not chunk:
            break
        buf.extend(chunk)
        n += len(chunk)
dt = time.time() - t0
print("bytes", n, "sec", round(dt, 2), "kbps", round(n * 8 / dt / 1000, 1))
i = 0
psz = []
payloads = bytearray()
while i + 27 <= len(buf):
    if buf[i : i + 4] != b"OggS":
        i += 1
        continue
    nseg = buf[i + 26]
    if i + 27 + nseg > len(buf):
        break
    plen = sum(buf[i + 27 : i + 27 + nseg])
    if i + 27 + nseg + plen > len(buf):
        break
    psz.append(27 + nseg + plen)
    payloads.extend(buf[i + 27 + nseg : i + 27 + nseg + plen])
    i += 27 + nseg + plen
print(
    "pages",
    len(psz),
    "page_bytes min/avg/max",
    min(psz) if psz else 0,
    int(sum(psz) / len(psz)) if psz else 0,
    max(psz) if psz else 0,
)
k = payloads.find(b"fLaC")
print("fLaC at", k, "7fFLAC", payloads.find(b"\x7fFLAC"))
if k >= 0 and k + 42 <= len(payloads):
    body = payloads[k + 8 : k + 42]
    minb = (body[0] << 8) | body[1]
    maxb = (body[2] << 8) | body[3]
    sr = (body[10] << 12) | (body[11] << 4) | (body[12] >> 4)
    ch = ((body[12] >> 1) & 7) + 1
    bps = (((body[12] & 1) << 4) | (body[13] >> 4)) + 1
    print("blocksize", minb, maxb, "rate", sr, "ch", ch, "bps", bps)
sync = 0
j = 0
while j + 2 < len(payloads):
    if payloads[j] == 0xFF and (payloads[j + 1] & 0xFC) == 0xF8:
        sync += 1
        j += 4
    else:
        j += 1
print("frame_syncs", sync, "payload", len(payloads))
