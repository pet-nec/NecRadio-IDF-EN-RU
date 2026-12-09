"""NecRadio update server: serves one folder over HTTP so the radio can find
NecRadio-update.bin there and install it from its web page.

    python update_server.py [folder] [port]

folder defaults to the project's bin folder (flash.ps1 writes NecRadio-update.bin there),
port defaults to 8070. Only files directly in that folder are served, read-only.
"""
import http.server
import os
import socket
import socketserver
import sys
import time
import urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
FOLDER = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "..", "bin"))
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 8070
FILE = "NecRadio-update.bin"


def lan_ip():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))  # no packet is sent; picks the LAN interface
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


class Handler(http.server.BaseHTTPRequestHandler):
    server_version = "NecRadioUpdate/1.0"

    def _file(self):
        name = urllib.parse.unquote(urllib.parse.urlsplit(self.path).path).lstrip("/")
        if not name or "/" in name or "\\" in name or name.startswith("."):
            return None
        p = os.path.join(FOLDER, name)
        return p if os.path.isfile(p) else None

    def _send(self, head_only):
        p = self._file()
        if not p:
            self.send_error(404, "not found")
            return
        size = os.path.getsize(p)
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(size))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        if head_only:
            return
        with open(p, "rb") as f:
            while True:
                chunk = f.read(16384)
                if not chunk:
                    break
                try:
                    self.wfile.write(chunk)
                except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                    return  # the radio's version check reads only the first bytes

    def do_GET(self):
        self._send(False)

    def do_HEAD(self):
        self._send(True)

    def log_message(self, fmt, *args):
        sys.stdout.write("%s  %s  %s\n" % (time.strftime("%H:%M:%S"), self.client_address[0], fmt % args))


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def handle_error(self, request, client_address):
        pass  # dropped connections are normal here


def main():
    if not os.path.isdir(FOLDER):
        print("Folder not found:", FOLDER)
        sys.exit(1)
    srv = Server(("0.0.0.0", PORT), Handler)
    print("NecRadio update server")
    print("  folder :", FOLDER)
    print("  file   :", FILE, "(present)" if os.path.isfile(os.path.join(FOLDER, FILE)) else "(not there yet)")
    print("  address for the radio's web page:")
    print("    http://%s:%d/%s" % (lan_ip(), PORT, FILE))
    print("Keep this window open. Ctrl+C stops the server.")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
