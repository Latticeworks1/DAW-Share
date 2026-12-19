"""Code exchange for DAW Share: swaps one offer and one answer under a short room code.

Rooms live in memory for ten minutes, so run exactly one instance. Files never pass through here.
"""
import json
import os
import secrets
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ALPHABET = "ABCDEFGHJKMNPQRSTUVWXYZ23456789"  # no 0/O or 1/I/L
ROOM_LENGTH = 6
ROOM_SECONDS = 600
MAX_ROOMS = 200
MAX_BODY = 8192
POLL_SECONDS = 20
REQUESTS_PER_MINUTE = 30  # per client, excluding the host's wait for an answer

rooms = {}
recent = {}
changed = threading.Condition()


def prune(now):
    for code in [c for c, r in rooms.items() if r["expires"] < now]:
        del rooms[code]
    for client in [c for c, times in recent.items() if not times or times[-1] < now - 60]:
        del recent[client]


def allowed(client, now):
    times = [t for t in recent.get(client, []) if t > now - 60]
    times.append(now)
    recent[client] = times
    return len(times) <= REQUESTS_PER_MINUTE


class Handler(BaseHTTPRequestHandler):
    def reply(self, status, payload=None):
        body = b"" if payload is None else json.dumps(payload).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def client(self):
        # Cloud Run appends the caller's address as the last forwarded entry.
        forwarded = self.headers.get("X-Forwarded-For")
        return forwarded.split(",")[-1].strip() if forwarded else self.client_address[0]

    def code_field(self):
        length = int(self.headers.get("Content-Length") or 0)
        if not 0 < length <= MAX_BODY:
            return None
        value = self.rfile.read(length).decode("ascii", "replace").strip()
        return value if value.startswith("DS1.") else None

    def do_POST(self):
        parts = self.path.strip("/").split("/")
        now = time.time()
        value = self.code_field()
        with changed:
            prune(now)
            if not allowed(self.client(), now):
                return self.reply(429)
            if value is None:
                return self.reply(400)
            if parts == ["rooms"]:
                if len(rooms) >= MAX_ROOMS:
                    return self.reply(503)
                code = "".join(secrets.choice(ALPHABET) for _ in range(ROOM_LENGTH))
                rooms[code] = {"offer": value, "answer": None, "expires": now + ROOM_SECONDS}
                return self.reply(201, {"room": code})
            if len(parts) == 3 and parts[0] == "rooms" and parts[2] == "answer":
                room = rooms.get(parts[1])
                if room is None:
                    return self.reply(404)
                if room["answer"] is not None:
                    return self.reply(409)  # one guest per room
                room["answer"] = value
                changed.notify_all()
                return self.reply(204)
        self.reply(404)

    def do_GET(self):
        parts = self.path.strip("/").split("/")
        now = time.time()
        with changed:
            prune(now)
            if len(parts) == 3 and parts[0] == "rooms" and parts[2] == "answer":
                if parts[1] not in rooms:
                    if not allowed(self.client(), now):
                        return self.reply(429)
                    return self.reply(404)
                changed.wait_for(lambda: rooms.get(parts[1], {}).get("answer"), timeout=POLL_SECONDS)
                answer = rooms.get(parts[1], {}).get("answer")
                if answer is None:
                    return self.reply(204)
                del rooms[parts[1]]
                return self.reply(200, {"code": answer})
            if not allowed(self.client(), now):
                return self.reply(429)
            if len(parts) == 2 and parts[0] == "rooms":
                room = rooms.get(parts[1])
                if room is None:
                    return self.reply(404)
                if room["answer"] is not None:
                    return self.reply(409)
                return self.reply(200, {"code": room["offer"]})
        self.reply(404)

    def log_message(self, *args):
        pass  # codes and addresses stay out of the logs


if __name__ == "__main__":
    ThreadingHTTPServer(("", int(os.environ.get("PORT", 8080))), Handler).serve_forever()
