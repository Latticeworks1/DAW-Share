"""Tests the friend routes against a server on this computer.

python3 test_friends.py [path to ProcessorTest]

Puter is the one part replaced here: the sessions that a Puter sign-in would produce are signed with a test secret.
With a ProcessorTest path, two plugin processors also sign in, call each other and connect through this server.
"""
import json
import os
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request

os.environ["DAW_SHARE_SECRET"] = "secret for this test run"
os.environ["DAW_SHARE_ORIGIN"] = "https://daw-share.test"

import friends
import main

server = main.ThreadingHTTPServer(("127.0.0.1", 0), main.Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
BASE = "http://127.0.0.1:%d" % server.server_address[1]


def request(path, session=None, body=None):
    call = urllib.request.Request(BASE + path, data=None if body is None else body.encode())
    if session:
        call.add_header("Authorization", "Bearer " + session)
    try:
        with urllib.request.urlopen(call, timeout=40) as response:
            data = response.read()
            return response.status, data.decode()
    except urllib.error.HTTPError as error:
        return error.code, ""


def check(label, got, expected):
    if got != expected:
        raise SystemExit("FAIL %s: got %r, expected %r" % (label, got, expected))


now = time.time()
ann = friends.make_session("uuid-ann", "ann", now)
bob = friends.make_session("uuid-bob", "Bob", now)
eve = friends.make_session("uuid-eve", "eve", now)

# Only a token Puter issued to this origin signs in.
def puter_says(user):
    return lambda path, token, body=None: user if path == "/whoami" else {"uid": "app-ours"}


record = {"uuid": "u", "username": "n"}
check("our app", friends.identify("t", puter_says(dict(record, app_name="app-ours"))), ("u", "n"))
check("another app", friends.identify("t", puter_says(dict(record, app_name="app-theirs"))), None)
check("account token", friends.identify("t", puter_says(record)), None)

check("session", friends.read_session("Bearer " + ann, now), ("uuid-ann", "ann"))
check("expired", friends.read_session("Bearer " + ann, now + friends.SESSION_SECONDS + 5), None)
forged = bob.split(".")[0] + "." + ann.split(".")[1]
check("forged", friends.read_session("Bearer " + forged, now), None)

check("no session", request("/inbox")[0], 401)
check("forged session", request("/inbox", forged)[0], 401)
check("call yourself", request("/call/ANN", ann, "DS1.offer")[0], 400)
check("call without a code", request("/call/bob", ann, "hello")[0], 400)

status, body = request("/call/bob", ann, "DS1.offer")
check("call", status, 201)
key = json.loads(body)["id"]
status, body = request("/inbox", bob)
check("inbox", json.loads(body)["calls"], [{"id": key, "from": "ann", "code": "DS1.offer"}])
check("someone else's inbox", json.loads(request("/inbox", eve)[1])["calls"], [])
check("someone else answers", request("/calls/%s/answer" % key, eve, "DS1.answer")[0], 404)
check("someone else listens", request("/calls/%s/answer" % key, eve)[0], 404)
check("answer", request("/calls/%s/answer" % key, bob, "DS1.answer")[0], 204)
status, body = request("/calls/%s/answer" % key, ann)
check("answer arrives", (status, json.loads(body)), (200, {"code": "DS1.answer"}))

key = json.loads(request("/call/bob", ann, "DS1.offer")[1])["id"]
check("decline", request("/calls/%s/answer" % key, bob, "NO")[0], 204)
check("declined", json.loads(request("/calls/%s/answer" % key, ann)[1]), {"code": "NO"})

key = json.loads(request("/call/bob", ann, "DS1.offer")[1])["id"]
check("an answer that is neither", request("/calls/%s/answer" % key, bob, "maybe")[0], 400)
check("no answer yet", json.loads(request("/calls/%s/answer" % key, ann)[1]), {"code": None})
check("someone else cancels", request("/calls/%s/cancel" % key, bob, "CANCEL")[0], 404)
check("cancel", request("/calls/%s/cancel" % key, ann, "CANCEL")[0], 204)
check("cancelled call is not listed", json.loads(request("/inbox", bob)[1])["calls"], [])

key = json.loads(request("/call/bob", ann, "DS1.offer")[1])["id"]
friends.calls[key]["waited"] -= friends.CALL_SILENCE_SECONDS + 1
check("abandoned call is not listed", json.loads(request("/inbox", bob)[1])["calls"], [])
friends.calls.clear()

check("sign-in page", request("/signin?port=5000&state=" + "a" * 32)[0], 200)
check("sign-in page needs a port", request("/signin?port=evil.example&state=" + "a" * 32)[0], 400)
check("sign-in page needs a state", request("/signin?port=5000&state=%3Cscript%3E")[0], 400)
check("short codes still work", request("/rooms", None, "DS1.offer")[0], 201)
box = "ab" * 32
check("boxes still work", request("/rings/" + box, None, "DS1.offer")[0], 201)

del os.environ["DAW_SHARE_SECRET"]
check("not configured", request("/inbox", ann)[0], 503)
os.environ["DAW_SHARE_SECRET"] = "secret for this test run"
print("server test passed")

if len(sys.argv) > 1:
    main.rooms.clear()
    main.rings.clear()
    main.recent.clear()
    friends.recent.clear()
    environment = dict(os.environ, DAW_SHARE_SERVER=BASE, DAW_SHARE_TEST_SESSIONS=ann + " " + bob)
    sys.exit(subprocess.run([sys.argv[1]], env=environment).returncode)
