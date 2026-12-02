#!/usr/bin/env python3
"""
Mock of the Hue bridge's HTTPS API, for host tests.

  mock_rest_bridge.py --port 18443 --cert c.pem --key k.pem \
      --app-key K --client-key C --area-id UUID --log rest.log

Implements just what tools/pair.mjs and the payload use:
  POST /api                                       pairing (first call: link button
                                                  not pressed, then success)
  GET  /api/0/config                              bridge id
  GET  /clip/v2/resource/entertainment_configuration
  PUT  /clip/v2/resource/entertainment_configuration/<id>   {"action": start|stop}
Every CLIP v2 call checks the hue-application-key header. Each request is
appended to the log as "METHOD PATH STATUS [action]".
"""
import argparse
import json
import ssl
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ap = argparse.ArgumentParser()
ap.add_argument("--port", type=int, required=True)
ap.add_argument("--host", default="127.0.0.1")
ap.add_argument("--bridge-id", default="001788FFFE0A1B2C")
ap.add_argument("--chunked", action="store_true", help="send bodies with Transfer-Encoding: chunked")
ap.add_argument("--not-bridge", action="store_true", help="act like a router's admin page: 404 everywhere")
ap.add_argument("--cert", required=True)
ap.add_argument("--key", required=True)
ap.add_argument("--app-key", required=True)
ap.add_argument("--client-key", required=True)
ap.add_argument("--area-id", required=True)
ap.add_argument("--log", required=True)
opts = ap.parse_args()

lock = threading.Lock()
pair_attempts = 0

AREA = {
    "id": opts.area_id,
    "type": "entertainment_configuration",
    "metadata": {"name": "TV area"},
    "name": "TV area",
    "configuration_type": "screen",
    "status": "inactive",
    "channels": [
        {"channel_id": 0, "position": {"x": -0.9, "y": 0.8, "z": 0.0}, "members": [{"index": 0}]},
        {"channel_id": 1, "position": {"x": 0.9, "y": 0.8, "z": 0.0}, "members": [{"index": 0}]},
        {"channel_id": 2, "position": {"x": 0.0, "y": 0.8, "z": 0.9}, "members": [{"index": 0}]},
    ],
}


def log(line):
    with lock, open(opts.log, "a") as f:
        f.write(line + "\n")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def reply(self, status, obj, note=""):
        body = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        if opts.chunked:
            self.send_header("Transfer-Encoding", "chunked")
        else:
            self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        if opts.chunked:
            # Uneven pieces, one with a chunk extension, as real servers may send.
            out, i, sizes = b"", 0, [7, 64, 1, 300]
            while i < len(body):
                n = sizes[(i // 7) % len(sizes)]
                piece = body[i:i + n]
                ext = b";x=1" if i == 0 else b""
                out += b"%x" % len(piece) + ext + b"\r\n" + piece + b"\r\n"
                i += n
            out += b"0\r\n\r\n"
            self.wfile.write(out)
        else:
            self.wfile.write(body)
        log(f"{self.command} {self.path} {status}{' ' + note if note else ''}")

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return json.loads(self.rfile.read(n) or b"{}") if n else {}

    def authorized(self):
        if self.headers.get("hue-application-key") == opts.app_key:
            return True
        self.reply(403, {"errors": [{"description": "unauthorized user"}]})
        return False

    def not_bridge(self):
        body = b"<html><body>Router login</body></html>"
        self.send_response(404)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)
        log(f"{self.command} {self.path} 404 not-a-bridge")

    def do_GET(self):
        if opts.not_bridge:
            return self.not_bridge()
        if self.path == "/api/0/config":
            return self.reply(200, {"bridgeid": opts.bridge_id, "name": "Mock", "apiversion": "1.70.0"})
        if self.path == "/clip/v2/resource/entertainment_configuration":
            if self.authorized():
                self.reply(200, {"errors": [], "data": [AREA]})
            return
        if self.path == "/clip/v2/resource/entertainment_configuration/" + opts.area_id:
            if self.authorized():
                self.reply(200, {"errors": [], "data": [AREA]}, AREA["status"])
            return
        self.reply(404, {"errors": [{"description": "not found"}]})

    def do_POST(self):
        global pair_attempts
        if opts.not_bridge:
            return self.not_bridge()
        if self.path == "/test/takeover":
            # Test hook: another app took the area over.
            AREA["status"] = "inactive"
            return self.reply(200, {"ok": True})
        if self.path == "/api":
            req = self.body()
            with lock:
                pair_attempts += 1
                first = pair_attempts == 1
            if first:
                return self.reply(200, [{"error": {"type": 101, "address": "",
                                                   "description": "link button not pressed"}}])
            if not req.get("generateclientkey"):
                return self.reply(200, [{"error": {"type": 7, "description": "missing generateclientkey"}}])
            return self.reply(200, [{"success": {"username": opts.app_key, "clientkey": opts.client_key}}])
        self.reply(404, {"errors": [{"description": "not found"}]})

    def do_PUT(self):
        prefix = "/clip/v2/resource/entertainment_configuration/"
        if not self.path.startswith(prefix):
            return self.reply(404, {"errors": [{"description": "not found"}]})
        if not self.authorized():
            return
        if self.path[len(prefix):] != opts.area_id:
            return self.reply(404, {"errors": [{"description": "unknown entertainment area"}]})
        action = self.body().get("action")
        if action not in ("start", "stop"):
            return self.reply(400, {"errors": [{"description": "bad action"}]})
        AREA["status"] = "active" if action == "start" else "inactive"
        self.reply(200, {"errors": [], "data": [{"rid": opts.area_id, "rtype": "entertainment_configuration"}]},
                   action)


ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(opts.cert, opts.key)
server = ThreadingHTTPServer((opts.host, opts.port), Handler)
server.socket = ctx.wrap_socket(server.socket, server_side=True)
print(f"mock REST bridge on https://{opts.host}:{opts.port}", flush=True)
server.serve_forever()
