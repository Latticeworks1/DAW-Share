"""Usernames for DAW Share: a Puter sign-in, then one offer and one answer exchanged between two usernames.

This is for two people who have not connected before. Once they have, their computers know each other and use a box
(main.py), which needs no account.

The browser page signs in with Puter.js, which gives this origin an app token that is limited to this app's sandbox.
The token is checked with Puter once, discarded, and replaced by a session signed here. Calls live in memory.
"""
import base64
import hashlib
import hmac
import json
import os
import re
import secrets
import threading
import time
import urllib.request

PUTER_API = "https://api.puter.com"
SESSION_SECONDS = 90 * 24 * 3600
CALL_SECONDS = 180
CALL_POLL_SECONDS = 5
CALL_SILENCE_SECONDS = 8  # a call is withdrawn when the one calling has not waited for this long
MAX_CALLS = 200
REQUESTS_PER_MINUTE = 60  # per signed-in user, excluding the caller's wait for an answer

calls = {}
recent = {}
changed = threading.Condition()


def configured():
    return bool(os.environ.get("DAW_SHARE_SECRET")) and bool(os.environ.get("DAW_SHARE_ORIGIN"))


def signature(payload):
    key = os.environ["DAW_SHARE_SECRET"].encode()
    return base64.urlsafe_b64encode(hmac.new(key, payload, hashlib.sha256).digest()).rstrip(b"=")


def make_session(uuid, username, now):
    payload = base64.urlsafe_b64encode(json.dumps([uuid, username, int(now) + SESSION_SECONDS]).encode()).rstrip(b"=")
    return (payload + b"." + signature(payload)).decode()


def read_session(header, now):
    """Returns (uuid, username), or None if the Authorization header does not carry a live session."""
    if not header or not header.startswith("Bearer "):
        return None
    payload, dot, given = header[7:].encode("ascii", "replace").partition(b".")
    if not dot or not hmac.compare_digest(given, signature(payload)):
        return None
    uuid, username, expires = json.loads(base64.urlsafe_b64decode(payload + b"=" * (-len(payload) % 4)))
    return (uuid, username) if expires > now else None


def puter(path, token, body=None):
    request = urllib.request.Request(PUTER_API + path, data=None if body is None else json.dumps(body).encode())
    request.add_header("Authorization", "Bearer " + token)
    request.add_header("Origin", os.environ["DAW_SHARE_ORIGIN"])
    request.add_header("User-Agent", "daw-share")
    if body is not None:
        request.add_header("Content-Type", "application/json")
    with urllib.request.urlopen(request, timeout=10) as response:
        return json.loads(response.read())


def identify(token, ask=puter):
    """Returns (uuid, username) for a token Puter issued to this origin, and None for any other token.

    Without the origin check, any website its visitor signed in to with Puter could sign in here as that visitor.
    """
    user = ask("/whoami", token)
    ours = ask("/auth/app-uid-from-origin", token, {"origin": os.environ["DAW_SHARE_ORIGIN"]})["uid"]
    if not ours or user.get("app_name") != ours:
        return None
    return (user["uuid"], user["username"])


def allowed(uuid, now):
    times = [t for t in recent.get(uuid, []) if t > now - 60]
    times.append(now)
    recent[uuid] = times
    return len(times) <= REQUESTS_PER_MINUTE


def prune(now):
    for key in [k for k, c in calls.items() if c["expires"] < now or c["waited"] < now - CALL_SILENCE_SECONDS]:
        del calls[key]
    for uuid in [u for u, times in recent.items() if not times or times[-1] < now - 60]:
        del recent[uuid]


def post(parts, body, user):
    """A signed-in POST. Returns (status, payload)."""
    uuid, username = user
    now = time.time()
    with changed:
        prune(now)
        if not allowed(uuid, now):
            return 429, None
        if len(parts) == 2 and parts[0] == "call":
            target = parts[1].lower()
            if not body.startswith("DS1.") or target == username.lower():
                return 400, None
            for key in [k for k, c in calls.items() if c["uuid"] == uuid and c["to"] == target]:
                del calls[key]
            if len(calls) >= MAX_CALLS:
                return 503, None
            key = secrets.token_hex(16)
            calls[key] = {"to": target, "from": username, "uuid": uuid, "offer": body, "answer": None,
                          "expires": now + CALL_SECONDS, "waited": now}
            return 201, {"id": key}
        if len(parts) == 3 and parts[0] == "calls":
            call = calls.get(parts[1])
            if call is not None and parts[2] == "cancel" and call["uuid"] == uuid:
                del calls[parts[1]]
                changed.notify_all()
                return 204, None
            if call is None or parts[2] != "answer" or call["to"] != username.lower():
                return 404, None
            if body != "NO" and not body.startswith("DS1."):
                return 400, None
            if call["answer"] is not None:
                return 409, None
            call["answer"] = body
            changed.notify_all()
            return 204, None
    return 404, None


def get(parts, user):
    """A signed-in GET. Returns (status, payload). The caller's wait is answered like the wait at a box in main.py,
    except that it does not say whether the other person's window is open: anyone could ask that about a username."""
    uuid, username = user
    now = time.time()
    with changed:
        prune(now)
        if len(parts) == 3 and parts[0] == "calls" and parts[2] == "answer":
            key, call = parts[1], calls.get(parts[1])
            if call is None or call["uuid"] != uuid:
                return 404, None
            call["waited"] = now + CALL_POLL_SECONDS
            changed.wait_for(lambda: call["answer"] or calls.get(key) is not call, timeout=CALL_POLL_SECONDS)
            if calls.get(key) is not call:
                return 404, None
            call["waited"] = time.time()
            if call["answer"]:
                del calls[key]
            return 200, {"code": call["answer"]}
        if not allowed(uuid, now):
            return 429, None
        if parts == ["inbox"]:
            waiting = [{"id": k, "from": c["from"], "code": c["offer"]}
                       for k, c in calls.items() if c["to"] == username.lower() and c["answer"] is None]
            return 200, {"calls": waiting}
    return 404, None


def signin_page(query):
    """The sign-in page for one waiting plugin. The session is only ever sent to that port on this computer."""
    port, state = query.get("port", [""])[0], query.get("state", [""])[0]
    if not re.fullmatch(r"[0-9]{1,5}", port) or not re.fullmatch(r"[0-9a-f]{32}", state):
        return None
    return PAGE.replace("__PORT__", port).replace("__STATE__", state)


PAGE = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>DAW Share sign in</title>
<style>
body { background: #0e0f12; color: #f7f7fa; font: 16px system-ui, sans-serif; text-align: center; padding: 15vh 24px; }
button { background: #ffffff3d; color: #f7f7fa; border: 0; border-radius: 99px; padding: 12px 24px; font: inherit; }
</style>
</head>
<body>
<h1>DAW Share</h1>
<p>Sign in so that friends can find you by your Puter username. DAW Share receives your username and nothing
from your Puter files.</p>
<p><button id="go">Sign in with Puter</button></p>
<p id="note"></p>
<script src="https://js.puter.com/v2/"></script>
<script>
const note = document.getElementById("note");
document.getElementById("go").onclick = async () => {
  try {
    await puter.auth.signIn();
    note.textContent = "Signing in";
    const reply = await fetch("/session", { method: "POST", body: puter.authToken });
    if (!reply.ok) throw new Error("the server answered " + reply.status);
    const back = new URL("http://127.0.0.1:__PORT__/");
    back.search = new URLSearchParams({ state: "__STATE__", ...await reply.json() });
    location.replace(back);
  } catch (error) {
    note.textContent = "Sign in failed: " + (error.message || error.msg || error.error || error);
  }
};
</script>
</body>
</html>
"""
