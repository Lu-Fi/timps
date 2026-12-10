#!/usr/bin/env python3
"""Independent (Python) check of src/webtorrent/wt_proto.c and wt_ws.c:
room hash, share-key prefix (raptor's fold), HMAC tags both ways (including
the vector from the viewer's test/auth.js), binary-string JSON in both
directions, SDP attribute take-out, the replay ring and the WebSocket client
against a stdlib server."""
import base64, hashlib, hmac, json, os, random, socket, struct, subprocess, sys, threading

BIN = sys.argv[1]
FAIL = []


def run(*a):
    return subprocess.run([BIN] + [str(x) for x in a], capture_output=True,
                          text=True).stdout.strip()


def check(name, ok, detail=""):
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + detail))
    if not ok:
        FAIL.append(name)


H = lambda b: b.hex()

# --- SHA-256 of the test harness itself (the daemon uses mbedTLS) ---
for n in (0, 1, 55, 56, 63, 64, 65, 1000):
    d = os.urandom(n)
    check("harness sha256 len %d" % n, run("sha256", H(d)) == hashlib.sha256(d).hexdigest())

# --- room hash ---
for key in ("test-share-key", "abcd_viewerkey-123", "x" * 31):
    want = hashlib.sha256(("raptor:" + key).encode()).digest()[:20].hex()
    check("info_hash(%s)" % key, run("infohash", key) == want)


# --- share-key prefix: raptor rwd_webtorrent_start() ---
def raptor_eff(k):
    if len(k) < 8 or len(k) > 26:
        return "-"
    fold = [0x5a, 0xa5, 0x3c, 0xc3]
    for i, c in enumerate(k.encode()):
        fold[i & 3] ^= c
    cs = "abcdefghijklmnopqrstuvwxyz0123456789"
    return "".join(cs[f % 36] for f in fold) + "_" + k


for k in ("viewerkey-123", "test-share-key", "12345678", "a" * 26, "Zz9-_.~!" * 3):
    check("effective key %r" % k, run("effkey", k) == raptor_eff(k), run("effkey", k))
for k in ("abc1234", "a" * 27, "has space1", "tab\tinside"):
    check("refused key %r" % k, run("effkey", k) == "-")

s = run("alnum", 20)
check("generated key: 20 x [a-zA-Z0-9]", len(s) == 20 and s.isalnum() and s.isascii(), s)
check("generated key usable", run("effkey", s) == raptor_eff(s))


# --- HMAC tags ---
def tag(key, d, oid, sdp):
    return hmac.new(key.encode(), (d + "\n" + oid.hex() + "\n" + sdp).encode(),
                    hashlib.sha256).hexdigest()


oid = bytes([0x00, 0x7f, 0x80, 0xff] + list(range(16)))
vec = "c567d745afd69d23e0d997ba97d4af319f7733e286e6a93553035450de6ef964"
check("viewer test/auth.js offer vector",
      run("tag", "test-share-key", "offer", H(oid), H(b"v=0\r\na=x-raptor-stream:1\r\n")) == vec)
for i in range(20):
    key = "".join(random.choice("abcdefghijklmnopqrstuvwxyz_0123456789") for _ in range(25))
    o = os.urandom(20)
    sdp = "v=0\r\n" + "".join("a=x%d:%s\r\n" % (j, os.urandom(8).hex()) for j in range(i))
    d = "offer" if i & 1 else "answer"
    got = run("tag", key, d, H(o), H(sdp.encode()))
    if got != tag(key, d, o, sdp):
        check("hmac %s #%d" % (d, i), False, got)
        break
else:
    check("hmac offer/answer, 20 random cases", True)
lk = "k" * 100
check("hmac with a key longer than a block", run("tag", lk, "offer", H(oid), H(b"v=0\r\n"))
      == tag(lk, "offer", oid, "v=0\r\n"))
sdp = "v=0\r\na=x-raptor-stream:1\r\n"
check("auth ok", run("ok", "test-share-key", "-", H(oid), H(sdp.encode()), vec) == "1")
check("auth ok, upper-case hex", run("ok", "test-share-key", "-", H(oid), H(sdp.encode()), vec.upper()) == "1")
check("auth wrong key", run("ok", "test-share-kez", "-", H(oid), H(sdp.encode()), vec) == "0")
check("auth other offer_id", run("ok", "test-share-key", "-", H(b"\x01" + oid[1:]), H(sdp.encode()), vec) == "0")
check("auth altered sdp", run("ok", "test-share-key", "-", H(oid), H(b"v=0\r\na=x-raptor-stream:0\r\n"), vec) == "0")
check("auth short tag", run("ok", "test-share-key", "-", H(oid), H(sdp.encode()), vec[:63]) == "0")


# --- SDP attribute take-out ---
def take(sdp, name):
    r = run("take", H(sdp.encode()), name)
    if r == "-":
        return None
    v, rest = r.split(" ", 1)
    return v, bytes.fromhex(rest).decode()


check("take CRLF line", take("v=0\r\na=x-raptor-auth:abc\r\na=end\r\n", "x-raptor-auth")
      == ("abc", "v=0\r\na=end\r\n"))
check("take LF line", take("v=0\na=x-raptor-stream:1\n", "x-raptor-stream") == ("1", "v=0\n"))
check("take last line without EOL", take("v=0\r\na=x-raptor-stream:1", "x-raptor-stream") == ("1", "v=0\r\n"))
check("take first of two", take("a=x-raptor-auth:1\r\na=x-raptor-auth:2\r\n", "x-raptor-auth")
      == ("1", "a=x-raptor-auth:2\r\n"))
check("take missing", take("v=0\r\na=x-raptor-authx:1\r\n", "x-raptor-auth") is None)
check("take too long", take("a=x-raptor-auth:" + "a" * 100 + "\r\n", "x-raptor-auth") is None)

# the viewer's offer, as share.js builds it, verifies after the take-out
key = raptor_eff("viewerkey-123")
o = os.urandom(20)
body = "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\nm=video 9 UDP/TLS/RTP/SAVPF 96\r\n"
unsigned = body + "a=x-raptor-stream:1\r\n"
signed = unsigned + "a=x-raptor-auth:" + tag(key, "offer", o, unsigned) + "\r\n"
v, rest = take(signed, "x-raptor-auth")
check("viewer offer verifies after take-out",
      rest == unsigned and run("ok", key, "-", H(o), H(rest.encode()), v) == "1")

# --- binary strings and JSON ---
allb = bytes(range(256))
for chunk in (allb[:20], allb[100:120], allb[236:256], bytes(20), os.urandom(20)):
    out = bytes.fromhex(run("jbin", H(chunk)))
    check("writer: binary string %s.. is ASCII JSON and decodes to the bytes" % chunk[:3].hex(),
          out.isascii() and json.loads(out) == chunk.decode("latin-1"), out[:60])
sdp = 'v=0\r\na="q"\\b\x01\t\x7f end\r\n' + "\u00e4\u20ac\U0001F600"
out = bytes.fromhex(run("jstr", H(sdp.encode())))
check("writer: string round trip through json.loads", json.loads(out.decode()) == sdp, out)

ids = {"offer_id": bytes([0, 0x7f, 0x80, 0xff] + list(range(16))),
       "peer_id": b"-RV0001-abcdefghijkl", "info_hash": os.urandom(20)}
msg = {"action": "announce", "info_hash": ids["info_hash"].decode("latin-1"),
       "offer": {"type": "offer", "sdp": "v=0\r\na=x:\"}{\r\n\u00e9"},
       "nested": {"offer_id": "decoy", "x": [1, {"y": "}"}]},
       "offer_id": ids["offer_id"].decode("latin-1"),
       "peer_id": ids["peer_id"].decode("latin-1")}
for ascii_only in (True, False):
    js = json.dumps(msg, ensure_ascii=ascii_only, separators=(",", ":") if ascii_only else (", ", ": "))
    jh = H(js.encode())
    form = "\\u escapes" if ascii_only else "raw UTF-8"
    for f, b in ids.items():
        check("reader (%s): %s" % (form, f), run("jget", jh, f, "bin") == b.hex())
    check("reader (%s): offer.sdp" % form,
          bytes.fromhex(run("jget", jh, "offer.sdp")) == msg["offer"]["sdp"].encode())
check("reader: missing member", run("jget", H(b'{"a":"b"}'), "offer_id") == "-")
check("reader: id with a code point above U+00FF",
      run("jget", H(json.dumps({"i": "\u0100" * 20}).encode()), "i", "bin") == "-")
check("reader: id of 19 bytes", run("jget", H(json.dumps({"i": "a" * 19}).encode()), "i", "bin") == "-")
check("reader: surrogate pair",
      bytes.fromhex(run("jget", H(b'{"s":"\\ud83d\\ude00"}'), "s")) == "\U0001F600".encode())
check("reader: lone surrogate refused", run("jget", H(b'{"s":"\\ud83d"}'), "s") == "-")
check("reader: raw control char refused", run("jget", H(b'{"s":"a\nb"}'), "s") == "-")
check("reader: not an object", run("jget", H(b'["offer_id"]'), "offer_id") == "-")
check("reader: truncated", run("jget", H(b'{"a":"b","offer_id":"x'), "offer_id") == "-")

check("replay ring keeps the last WT_REPLAY_N", run("replay") == "ok")


# --- WebSocket client against an independent server ---
GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def frame(op, payload, fin=True):
    n = len(payload)
    h = bytes([(0x80 if fin else 0) | op])
    if n < 126:
        h += bytes([n])
    elif n < 65536:
        h += bytes([126]) + struct.pack(">H", n)
    else:
        h += bytes([127]) + struct.pack(">Q", n)
    return h + payload


def read_frame(c):
    def ex(n):
        d = b""
        while len(d) < n:
            x = c.recv(n - len(d))
            if not x:
                raise OSError("eof")
            d += x
        return d
    h = ex(2)
    n = h[1] & 0x7F
    if n == 126:
        n = struct.unpack(">H", ex(2))[0]
    masked = bool(h[1] & 0x80)
    m = ex(4) if masked else b"\0\0\0\0"
    d = bytes(b ^ m[i % 4] for i, b in enumerate(ex(n)))
    return h[0] & 0x0F, bool(h[0] & 0x80), masked, d


def serve(mode, result):
    ls = socket.socket()
    ls.bind(("127.0.0.1", 0))
    ls.listen(1)
    result["port"] = ls.getsockname()[1]
    result["ready"].set()
    c, _ = ls.accept()
    c.settimeout(5)
    req = b""
    while b"\r\n\r\n" not in req:
        req += c.recv(1024)
    hdr = dict(l.split(": ", 1) for l in req.decode().split("\r\n")[1:] if ": " in l)
    key = hdr.get("Sec-WebSocket-Key", "")
    result["req_ok"] = (req.startswith(b"GET /announce HTTP/1.1\r\n") and
                        hdr.get("Upgrade", "").lower() == "websocket" and
                        hdr.get("Sec-WebSocket-Version") == "13" and
                        len(base64.b64decode(key)) == 16)
    acc = base64.b64encode(hashlib.sha1(key.encode() + GUID).digest()).decode()
    if mode == "bad_accept":
        acc = base64.b64encode(os.urandom(20)).decode()
    if mode == "forbidden":
        c.sendall(b"HTTP/1.1 403 Forbidden\r\n\r\n")
        c.close()
        return
    c.sendall(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
               "Connection: Upgrade\r\nsec-websocket-accept: %s\r\n\r\n" % acc).encode())
    if mode != "good":
        c.close()
        return
    op, fin, masked, d = read_frame(c)
    result["hello"] = (op, fin, masked, d) == (1, True, True, b"hello")
    c.sendall(frame(1, b"frag", fin=False) + frame(9, b"pingdata") +
              frame(0, b"ment", fin=True))
    op, fin, masked, d = read_frame(c)
    result["pong"] = (op, masked, d) == (10, True, b"pingdata")
    op, fin, masked, d = read_frame(c)
    result["echo1"] = (op, masked, d) == (1, True, b"fragment")
    c.sendall(frame(1, b"x" * 20000) + frame(1, b"y" * 17000, fin=False) +
              frame(0, b"z" * 10, fin=True))
    big = json.dumps({"sdp": "a" * 15000}).encode()
    c.sendall(frame(1, big[:7000], fin=False) + frame(0, big[7000:], fin=True))
    op, fin, masked, d = read_frame(c)
    result["echo2"] = d == big
    c.sendall(frame(8, b"\x03\xe8"))
    c.close()


def ws_case(mode):
    res = {"ready": threading.Event()}
    t = threading.Thread(target=serve, args=(mode, res), daemon=True)
    t.start()
    res["ready"].wait(5)
    out = run("ws", res["port"], "/announce")
    t.join(10)
    return out, res


out, res = ws_case("good")
lines = out.splitlines()
check("ws: upgrade request well formed", res.get("req_ok") is True)
check("ws: handshake accepted", lines[:1] == ["handshake 0"], out)
check("ws: client frame masked", res.get("hello") is True)
check("ws: ping inside a fragmented message answered", res.get("pong") is True)
check("ws: fragments reassembled", "msg " + b"fragment".hex() in lines and res.get("echo1") is True)
check("ws: 15 KB message in two fragments", res.get("echo2") is True)
check("ws: oversized messages skipped and counted, close ends", lines[-1:] == ["closed oversize=2"], out)
out, res = ws_case("bad_accept")
check("ws: wrong Sec-WebSocket-Accept refused", out.splitlines()[:1] == ["handshake -3"], out)
out, res = ws_case("forbidden")
check("ws: non-101 refused", out.splitlines()[:1] == ["handshake -2"], out)

print("FAILED: %s" % ", ".join(FAIL) if FAIL else "ALL OK")
sys.exit(1 if FAIL else 0)
