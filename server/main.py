"""Code exchange for DAW Share: swaps one offer and one answer under a short room code.

Two people who have connected before can also leave a request for each other, in a box named by a hash of a secret that
only they know. Two who have not can reach each other by username (friends.py), which needs DAW_SHARE_SECRET (signs the
sessions) and DAW_SHARE_ORIGIN (the URL the sign-in page is served from). Everything lives in memory for minutes, so run exactly one instance. Files never pass through here.
"""
import json
import os
import re
import secrets
import threading
import time
import urllib.error
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

import friends

ALPHABET = "ABCDEFGHJKMNPQRSTUVWXYZ23456789"  # no 0/O or 1/I/L
ROOM_LENGTH = 6
ROOM_SECONDS = 600
MAX_ROOMS = 200
MAX_BODY = 8192
POLL_SECONDS = 20
REQUESTS_PER_MINUTE = 30  # per client, excluding the host's wait for an answer

RING_SECONDS = 180
RING_POLL_SECONDS = 5
RING_SILENCE_SECONDS = 8  # a request is withdrawn when the one asking has not waited for this long
HERE_SECONDS = 12  # plugins with an open window check every four seconds
MAX_BOXES = 50
CHECKS_PER_MINUTE = 90  # per client; people behind one address share it
BOX = re.compile(r"[0-9a-f]{64}")

rooms = {}
rings = {}
here = {}
recent = {}
changed = threading.Condition()


def prune(now):
    for code in [c for c, r in rooms.items() if r["expires"] < now]:
        del rooms[code]
    for box in [b for b, r in rings.items() if r["expires"] < now or r["waited"] < now - RING_SILENCE_SECONDS]:
        del rings[box]
    for box in [b for b, t in here.items() if t < now - HERE_SECONDS]:
        del here[box]
    for client in [c for c, times in recent.items() if not times or times[-1] < now - 60]:
        del recent[client]


def allowed(client, now, limit=REQUESTS_PER_MINUTE):
    times = [t for t in recent.get(client, []) if t > now - 60]
    times.append(now)
    recent[client] = times
    return len(times) <= limit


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

    def body(self):
        length = int(self.headers.get("Content-Length") or 0)
        if not 0 < length <= MAX_BODY:
            return ""
        return self.rfile.read(length).decode("ascii", "replace").strip()

    def signed_in(self, handle, *args):
        if not friends.configured():
            return self.reply(503)
        user = friends.read_session(self.headers.get("Authorization"), time.time())
        if user is None:
            return self.reply(401)
        self.reply(*handle(*args, user))

    def sign_in(self, token):
        if not friends.configured():
            return self.reply(503)
        with changed:
            now = time.time()
            prune(now)
            if not allowed(self.client(), now):
                return self.reply(429)
        if not token:
            return self.reply(400)
        try:
            user = friends.identify(token)
        except urllib.error.HTTPError as error:
            return self.reply(401 if error.code in (401, 403) else 502)
        except urllib.error.URLError:
            return self.reply(502)
        if user is None:
            return self.reply(403)
        self.reply(200, {"session": friends.make_session(*user, time.time()), "username": user[1]})

    def sign_in_page(self, query):
        if not friends.configured():
            return self.reply(503)
        page = friends.signin_page(query)
        if page is None:
            return self.reply(400)
        body = page.encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def check(self, body, now):
        """Which of my boxes hold a request, and which of the people I know have their window open."""
        try:
            asked = json.loads(body)
            mine, theirs = ([b for b in asked[k][:MAX_BOXES] if BOX.fullmatch(b)] for k in ("mine", "theirs"))
        except (ValueError, KeyError, TypeError):
            return self.reply(400)
        for box in mine:
            here[box] = now
        waiting = [{"box": b, "code": rings[b]["offer"]} for b in mine if b in rings and rings[b]["answer"] is None]
        return self.reply(200, {"rings": waiting, "here": [b for b in theirs if b in here]})

    def ring(self, box, action, body, now):
        if action is None and body.startswith("DS1."):
            if len(rings) >= MAX_ROOMS:
                return self.reply(503)
            rings[box] = {"offer": body, "answer": None, "expires": now + RING_SECONDS, "waited": now}
            return self.reply(201, {"here": box in here})
        if box not in rings:
            return self.reply(404)
        if action == "answer" and (body == "NO" or body.startswith("DS1.")):
            if rings[box]["answer"] is not None:
                return self.reply(409)
            rings[box]["answer"] = body
            changed.notify_all()
            return self.reply(204)
        if action == "cancel":
            del rings[box]
            return self.reply(204)
        return self.reply(400)

    def do_POST(self):
        parts = self.path.strip("/").split("/")
        now = time.time()
        body = self.body()
        value = body if body.startswith("DS1.") else None
        if parts == ["session"]:
            return self.sign_in(body)
        if parts[0] in ("call", "calls"):
            return self.signed_in(friends.post, parts, body)
        with changed:
            prune(now)
            if parts == ["rings", "check"]:
                return self.check(body, now) if allowed((self.client(), "check"), now, CHECKS_PER_MINUTE) else self.reply(429)
            if not allowed(self.client(), now):
                return self.reply(429)
            if parts[0] == "rings" and len(parts) in (2, 3) and BOX.fullmatch(parts[1]):
                return self.ring(parts[1], parts[2] if len(parts) == 3 else None, body, now)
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
        url = urlsplit(self.path)
        parts = url.path.strip("/").split("/")
        now = time.time()
        if parts[0] in ("inbox", "calls"):
            return self.signed_in(friends.get, parts)
        if parts == ["signin"]:
            return self.sign_in_page(parse_qs(url.query))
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
            if len(parts) == 3 and parts[0] == "rings" and parts[2] == "answer" and parts[1] in rings:
                box, ring = parts[1], rings[parts[1]]
                ring["waited"] = now + RING_POLL_SECONDS
                changed.wait_for(lambda: ring["answer"] or rings.get(box) is not ring, timeout=RING_POLL_SECONDS)
                if rings.get(box) is not ring:
                    return self.reply(404)
                ring["waited"] = time.time()
                if ring["answer"]:
                    del rings[box]
                return self.reply(200, {"code": ring["answer"], "here": here.get(box, 0) > time.time() - HERE_SECONDS})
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
