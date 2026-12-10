#!/usr/bin/env python3
"""End-to-end signalling test of the WebTorrent path against a host sim.

Starts scripts/wt_test_tracker.py (wss on loopback), a fake STUN server and
a timps sim built with USE_WEBRTC + USE_WEBTORRENT, then plays the viewer
page (share.js) by hand: signed offer over the tracker, answer check (HMAC,
srflx candidate, no talk-back), the camera's hole-punch checks, one ICE
check of our own, replay/auth/cap refusals, share and rotate through
/control, the TLS verify switch and that the key never reaches the log or a
GET. No DTLS/media (that needs a browser). Loopback only.

usage: scripts/test_wt_e2e.py <timpsd-sim built with WebRTC + WebTorrent> [--audio=MODE]
  MODE g711 (default): audio.codec = aac + audio.codec2 = pcmu; the relayed
       offer lists Opus only (as share.js strips it), the answer must carry
       PCMU with the static PT 0; an offer listing PCMU under PT 96 gets 96.
  MODE none: no G.711 source, no Opus build: audio answered with port 0.
  MODE pcma: audio.codec = pcma, no codec2: the viewer's offer has no PCMA,
       so port 0; an offer listing PCMA (PT 8) gets PCMA.
  MODE opus: sim built with USE_STREAM_OPUS, audio.codec = opus, no codec2:
       the answer carries Opus.
  The sim only labels its audio sources, so this checks the negotiation, not
  audio packets.
  e.g. make test-wt-e2e MBEDTLS_INC=<mbedTLS 3.x include> MBEDTLS_LIB=<its lib dir>
Needs openssl and ffmpeg (libx264) on the host."""
import hashlib, hmac, json, os, re, shutil, signal, socket, ssl, struct, subprocess
import sys, tempfile, threading, time, urllib.request, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from wt_test_tracker import Tracker, ws_frame, ws_read, GUID  # noqa: E402

SIM = os.path.abspath(sys.argv[1])
AUDIO = ([a.split("=", 1)[1] for a in sys.argv[2:] if a.startswith("--audio=")] or ["g711"])[0]
HTTP = 18890
MAGIC = 0x2112A442
FAIL = []


def check(name, ok, detail=""):
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  -- " + str(detail)[:300]))
    if not ok:
        FAIL.append(name)


def wait(fn, timeout=8.0, step=0.1):
    end = time.time() + timeout
    while time.time() < end:
        v = fn()
        if v:
            return v
        time.sleep(step)
    return fn()


def eff_key(k):
    fold = [0x5a, 0xa5, 0x3c, 0xc3]
    for i, c in enumerate(k.encode()):
        fold[i & 3] ^= c
    cs = "abcdefghijklmnopqrstuvwxyz0123456789"
    return "".join(cs[f % 36] for f in fold) + "_" + k


def info_hash(key):
    return hashlib.sha256(("raptor:" + key).encode()).digest()[:20].decode("latin-1")


def tag(key, d, oid, sdp):
    return hmac.new(key.encode(), (d + "\n" + oid.encode("latin-1").hex() + "\n" + sdp).encode(),
                    hashlib.sha256).hexdigest()


def control(body=None):
    req = urllib.request.Request("http://127.0.0.1:%d/control" % HTTP,
                                 data=json.dumps(body).encode() if body is not None else None)
    try:
        with urllib.request.urlopen(req, timeout=10) as r:
            return json.loads(r.read())
    except urllib.error.HTTPError as e:
        return json.loads(e.read() or b"{}")


# ---------------- STUN ----------------
def attrs(msg):
    off, out = 20, {}
    while off + 4 <= len(msg):
        t, l = struct.unpack(">HH", msg[off:off + 4])
        out.setdefault(t, (off, msg[off + 4:off + 4 + l]))
        off = (off + 4 + l + 3) & ~3
    return out


def mi_ok(msg, off, pwd):
    m = msg[:2] + struct.pack(">H", off - 20 + 24) + msg[4:off]
    return hmac.new(pwd.encode(), m, hashlib.sha1).digest() == msg[off + 4:off + 24]


def stun_req(user, pwd, use_cand=True):
    txid = os.urandom(12)
    a = lambda t, v: struct.pack(">HH", t, len(v)) + v + b"\0" * ((4 - len(v) % 4) % 4)
    body = a(0x0006, user.encode()) + a(0x0024, struct.pack(">I", 0x6E7F1EFF)) + \
        a(0x802A, os.urandom(8)) + (a(0x0025, b"") if use_cand else b"")
    hdr = struct.pack(">HHI", 1, len(body) + 24, MAGIC) + txid
    body += struct.pack(">HH", 8, 20) + hmac.new(pwd.encode(), hdr + body, hashlib.sha1).digest()
    hdr = struct.pack(">HHI", 1, len(body) + 8, MAGIC) + txid
    fp = (zlib.crc32(hdr + body) & 0xFFFFFFFF) ^ 0x5354554E
    body += struct.pack(">HHI", 0x8028, 4, fp)
    return struct.pack(">HHI", 1, len(body), MAGIC) + txid + body, txid


class FakeStun:
    """Answers every Binding Request with a fixed 'public' address."""
    def __init__(self):
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.bind(("127.0.0.1", 0))
        self.port = self.s.getsockname()[1]
        self.n = 0
        self.on = True
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            try:
                d, a = self.s.recvfrom(2048)
            except OSError:
                return
            if len(d) < 20 or struct.unpack(">H", d[:2])[0] != 1 or not self.on:
                continue
            self.n += 1
            xa = struct.unpack(">I", socket.inet_aton("203.0.113.5"))[0] ^ MAGIC
            xp = (30000 + a[1] % 20000) ^ (MAGIC >> 16)
            body = struct.pack(">HHBBHI", 0x0020, 8, 0, 1, xp, xa)
            self.s.sendto(struct.pack(">HHI", 0x0101, len(body), MAGIC) + d[8:20] + body, a)


# ---------------- viewer ----------------
class Viewer:
    """The browser side of share.js: tracker connection plus the SDP."""
    def __init__(self, port):
        ctx = ssl.create_default_context()
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
        self.c = ctx.wrap_socket(socket.create_connection(("127.0.0.1", port)), server_hostname="localhost")
        self.c.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\n"
                       b"Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                       b"Sec-WebSocket-Version: 13\r\n\r\n")
        r = b""
        while b"\r\n\r\n" not in r:
            r += self.c.recv(1024)
        self.c.settimeout(0.2)
        self.peer_id = "-RV0001-" + os.urandom(6).hex()
        self.msgs = []

    def announce(self, ih, sdp, oid):
        self.c.sendall(ws_frame(1, json.dumps({
            "action": "announce", "info_hash": ih, "peer_id": self.peer_id, "numwant": 1,
            "uploaded": 0, "downloaded": 0, "left": 1,
            "offers": [{"offer_id": oid, "offer": {"type": "offer", "sdp": sdp}}]}).encode(), mask=True))

    def answer(self, oid, timeout):
        end = time.time() + timeout
        while time.time() < end:
            try:
                op, p = ws_read(self.c)
            except (socket.timeout, ssl.SSLError):
                continue
            if op == 1:
                m = json.loads(p)
                if "answer" in m and m.get("offer_id") == oid:
                    return m
        return None


def lan_ip():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("192.0.2.1", 9))
        ip = s.getsockname()[0]
        return None if ip.startswith("127.") else ip
    except OSError:
        return None
    finally:
        s.close()


FP = "sha-256 " + ":".join("%02X" % b for b in os.urandom(32))


def offer_sdp(ufrag, pwd, cands):
    c = "".join("a=candidate:%d 1 udp 2122260223 %s %d typ host generation 0\r\n" % (i + 1, a, p)
                for i, (a, p) in enumerate(cands))
    common = "a=ice-ufrag:%s\r\na=ice-pwd:%s\r\na=fingerprint:%s\r\na=setup:actpass\r\n" % (ufrag, pwd, FP)
    return ("v=0\r\no=- 4611731400430051336 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n"
            "a=group:BUNDLE 0 1\r\na=msid-semantic: WMS\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 102\r\nc=IN IP4 0.0.0.0\r\n" + c + common +
            "a=mid:0\r\na=recvonly\r\na=rtcp-mux\r\na=rtcp-rsize\r\na=rtpmap:102 H264/90000\r\n"
            "a=rtcp-fb:102 nack pli\r\n"
            "a=fmtp:102 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\r\n"
            "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\nc=IN IP4 0.0.0.0\r\n" + common +
            "a=mid:1\r\na=sendrecv\r\na=rtcp-mux\r\na=rtpmap:111 opus/48000/2\r\n"
            "a=fmtp:111 minptime=10;useinbandfec=1\r\n")


def signed(key, oid, sdp, stream=None, auth="good"):
    if stream is not None:
        sdp += "a=x-raptor-stream:%d\r\n" % stream
    if auth == "good":
        sdp += "a=x-raptor-auth:%s\r\n" % tag(key, "offer", oid, sdp)
    elif auth == "wrong":
        sdp += "a=x-raptor-auth:%s\r\n" % tag("not-the-key", "offer", oid, sdp)
    return sdp


def new_oid():
    return os.urandom(20).decode("latin-1")


def answer_ok(key, oid, sdp):
    m = re.search(r"a=x-raptor-auth:([0-9a-f]{64})\r\n", sdp)
    if not m:
        return None
    rest = sdp[:m.start()] + sdp[m.end():]
    return rest if hmac.compare_digest(m.group(1), tag(key, "answer", oid, rest)) else None


def main():
    d = tempfile.mkdtemp(prefix="wt-e2e-")
    cert, keyf, vid = d + "/c.pem", d + "/k.pem", d + "/v.h264"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                    "-nodes", "-days", "2", "-subj", "/CN=localhost", "-keyout", keyf, "-out", cert],
                   check=True, capture_output=True)
    subprocess.run(["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc=size=640x360:rate=15",
                    "-t", "4", "-pix_fmt", "yuv420p", "-c:v", "libx264", "-profile:v", "baseline",
                    "-g", "15", "-bsf:v", "h264_mp4toannexb", "-f", "h264", vid], check=True)
    subprocess.run(["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=16000",
                    "-t", "4", "-ac", "1", "-c:a", "aac", "-f", "adts", d + "/a.aac"], check=True)
    tr = Tracker(0, cert, keyf, interval=60)
    stun = FakeStun()
    cfg_key = "viewerkey-123"
    conf = d + "/timps.conf"
    with open(conf, "w") as f:
        f.write("rtsp.enabled = 0\nhttp.enabled = 1\nhttp.port = %d\nhttp.https = 0\n"
                "http.tls_cert = %s\nhttp.tls_key = %s\nwebrtc.enabled = 2\n"
                "video0.enabled = 1\nvideo0.codec = h264\nvideo0.width = 640\nvideo0.height = 360\n"
                "video0.fps = 15\nvideo1.enabled = 1\nvideo1.codec = h264\nvideo1.width = 640\n"
                "video1.height = 360\nvideo1.fps = 15\njpeg.enabled = 0\n"
                "sim.video0 = %s\nsim.video1 = %s\n"
                "webtorrent.enabled = 1\nwebtorrent.tracker = wss://localhost:%d\n"
                "webtorrent.tls_verify = 0\nwebtorrent.stun_server = 127.0.0.1\n"
                "webtorrent.stun_port = %d\nwebtorrent.share_key = %s\nwebtorrent.max_sessions = 1\n"
                % (HTTP, cert, keyf, vid, vid, tr.port, stun.port, cfg_key))
        f.write("audio.enabled = 1\naudio.samplerate = 16000\nsim.audio = %s/a.aac\n"
                "audio.codec = %s\naudio.codec2 = %s\n"
                % (d, {"opus": "opus", "pcma": "pcma"}.get(AUDIO, "aac"), "pcmu" if AUDIO == "g711" else "none"))
    logf = open(d + "/sim.log", "w")
    sim = subprocess.Popen([SIM, "-c", conf], stdout=logf, stderr=subprocess.STDOUT, cwd=d)
    print("sim pid %d, dir %s" % (sim.pid, d))
    hole = socket.socket()                     # a tracker that never answers TLS
    hole.bind(("127.0.0.1", 0))
    hole.listen(4)
    t_down = None
    try:
        run(tr, stun, conf, cfg_key)
        control({"webtorrent": {"enabled": 1, "tracker": "wss://localhost:%d,wss://localhost:%d"
                                % (tr.port, hole.getsockname()[1])}})
        wait(lambda: len([t for t in control().get("webtorrent", {}).get("trackers", [])
                          if t.get("state") == "announced"]) == 1, 10)
        time.sleep(0.5)
    finally:
        t_down = time.time()
        sim.send_signal(signal.SIGTERM)
        try:
            sim.wait(10)
        except subprocess.TimeoutExpired:
            sim.kill()
        t_down = time.time() - t_down
        logf.close()
        tr.close()
        hole.close()
    log = open(d + "/sim.log").read()
    check("shutdown with a tracker hanging in the TLS handshake: %.2f s, no thread left" % t_down,
          t_down < 1.5 and "still running at stop" not in log, t_down)
    keys = [eff_key(cfg_key), cfg_key] + run.extra_keys
    check("no share key and no link in the log", not any(k in log for k in keys) and "#key=" not in log,
          [k for k in keys if k in log])
    check("daemon exited cleanly", sim.returncode == 0, sim.returncode)
    if FAIL:
        print("log kept in", d)
    else:
        shutil.rmtree(d, ignore_errors=True)
    print("FAILED: %s" % ", ".join(FAIL) if FAIL else "ALL OK")
    sys.exit(1 if FAIL else 0)


def cam_msgs(tr, since=0):
    with tr.lock:
        return [m for t, p, m in tr.events if t >= since and str(p).startswith("-TP0001-")]


def run(tr, stun, conf, cfg_key):
    run.extra_keys = []
    key = eff_key(cfg_key)
    ih = info_hash(key)
    ann = wait(lambda: [m for m in cam_msgs(tr) if m.get("event") == "started"], 15)
    check("camera announced on the tracker", bool(ann))
    if not ann:
        return
    a = ann[0]
    check("announce: info_hash = SHA-256(raptor:key)[:20]", a.get("info_hash") == ih)
    check("announce: peer_id -TP0001- + 12", a["peer_id"].startswith("-TP0001-") and len(a["peer_id"]) == 20)
    check("announce: raptor's fields", {k: a.get(k) for k in ("numwant", "uploaded", "downloaded", "left")}
          == {"numwant": 0, "uploaded": 0, "downloaded": 0, "left": 0} and "offers" not in a)
    check("ids are 20-byte binary strings", not tr.bad_ids, tr.bad_ids)

    v = Viewer(tr.port)
    vu = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    vu.bind(("0.0.0.0", 0))
    vport = vu.getsockname()[1]
    lo = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    lo.bind(("127.0.0.1", 0))
    lo.settimeout(0.1)
    lip = lan_ip()
    cands = [("viewer-1234.local", 50000), ("127.0.0.1", lo.getsockname()[1]), ("224.0.0.1", 50002),
             ("169.254.1.1", 50003), ("0.1.2.3", 50004)] + ([(lip, vport)] if lip else [])
    sdp = offer_sdp("VWuf", "viewerpasswordviewerpass", cands)

    oid = new_oid()
    v.announce(ih, signed(key, oid, sdp, 1, auth="none"), oid)
    check("unsigned offer: no answer", v.answer(oid, 2) is None)
    oid = new_oid()
    v.announce(ih, signed(key, oid, sdp, 1, auth="wrong"), oid)
    check("offer signed with another key: no answer", v.answer(oid, 2) is None)

    oid = new_oid()
    good = signed(key, oid, sdp, 1)
    t0 = time.time()
    v.announce(ih, good, oid)
    m = v.answer(oid, 8)
    check("signed offer answered", m is not None)
    if not m:
        return
    print("     answer after %.2f s" % (time.time() - t0))
    asdp = m["answer"]["sdp"]
    check("answer: from the camera's peer_id", m.get("peer_id") == a["peer_id"])
    rest = answer_ok(key, oid, asdp)
    check("answer: signed with the share key (share.js verifiedAnswer)", rest is not None)
    rest = rest or ""
    check("answer: a=x-raptor-auth is the last line", asdp.endswith(re.findall(r"a=x-raptor-auth:[0-9a-f]{64}\r\n", asdp)[-1]))
    check("answer: ice-lite, passive, video sendonly", "a=ice-lite" in rest and "a=setup:passive" in rest
          and re.search(r"m=video [1-9]\d* UDP/TLS/RTP/SAVPF 102", rest) is not None)
    check("answer: host + srflx candidate (fresh STUN query)",
          re.search(r"a=candidate:1 1 udp 2130706431 127\.0\.0\.1 \d+ typ host", rest) is not None and
          re.search(r"a=candidate:2 1 udp 1694498815 203\.0\.113\.5 \d+ typ srflx raddr 127\.0\.0\.1 rport \d+", rest) is not None,
          rest)
    amsec = rest[rest.find("m=audio"):]
    if AUDIO == "g711":
        check("answer: Opus-only relayed offer -> PCMU, static PT 0, from codec2, sendonly, bundled",
              re.search(r"m=audio [1-9]\d* UDP/TLS/RTP/SAVPF 0\r\n", amsec) is not None and
              "a=rtpmap:0 PCMU/8000" in amsec and "a=mid:1" in amsec and "a=sendonly" in amsec and
              "a=group:BUNDLE 0 1" in rest and "opus" not in amsec, amsec)
    elif AUDIO == "opus":
        check("answer: Opus audio, sendonly, bundled",
              re.search(r"m=audio [1-9]\d* UDP/TLS/RTP/SAVPF 111", rest) is not None and
              "a=rtpmap:111 opus/48000/2" in rest and "a=group:BUNDLE 0 1" in rest, rest)
    else:
        check("answer: no PCMU source, no Opus -> audio port 0 (%s)" % AUDIO, re.search(r"m=audio 0 ", rest) is not None)
    check("answer: no talk button (share.js /a=(sendrecv|recvonly)/)", not re.search(r"a=(sendrecv|recvonly)", asdp))
    check("answer: under 2 KB (%d bytes)" % len(asdp), len(asdp) < 2048)
    camport = int(re.search(r"m=video (\d+)", rest).group(1))
    camufrag = re.search(r"a=ice-ufrag:(\S+)", rest).group(1)
    campwd = re.search(r"a=ice-pwd:(\S+)", rest).group(1)

    if lip:
        vu.settimeout(0.3)
        got, bad, src = [], [], set()
        end = time.time() + 1.5
        while time.time() < end:
            try:
                pk, addr = vu.recvfrom(2048)
            except socket.timeout:
                continue
            at = attrs(pk)
            src.add(addr[1])
            ok = (struct.unpack(">H", pk[:2])[0] == 1 and at.get(6, (0, b""))[1] == ("VWuf:" + camufrag).encode()
                  and 0x8029 in at and 0x0024 in at and 8 in at and mi_ok(pk, at[8][0], "viewerpasswordviewerpass"))
            (got if ok else bad).append(time.time())
        check("hole punch: signed ICE checks to the LAN candidate, ~5/s (%d in 1.5 s)" % len(got),
              len(got) >= 5 and not bad and src == {camport}, (len(got), len(bad), src))
        req, txid = stun_req(camufrag + ":VWuf", campwd)
        vu.sendto(req, ("127.0.0.1", camport))
        rsp = None
        end = time.time() + 2
        while time.time() < end and rsp is None:
            try:
                pk, addr = vu.recvfrom(2048)
            except socket.timeout:
                continue
            if struct.unpack(">H", pk[:2])[0] == 0x0101 and pk[8:20] == txid:
                rsp = pk
        check("our ICE check answered by the camera", rsp is not None and mi_ok(rsp, attrs(rsp)[8][0], campwd))
        time.sleep(0.4)
        vu.settimeout(0.2)
        late = 0
        end = time.time() + 1.2
        while time.time() < end:
            try:
                pk, addr = vu.recvfrom(2048)
                late += struct.unpack(">H", pk[:2])[0] == 1
            except socket.timeout:
                pass
        check("hole punch stops once a peer is latched", late == 0, late)
    else:
        print("skip hole punch: no non-loopback IPv4 address")
    n_lo = 0
    while True:
        try:
            lo.recvfrom(2048)
            n_lo += 1
        except socket.timeout:
            break
    check("loopback candidate not punched", n_lo == 0, n_lo)

    v.announce(ih, good, oid)
    check("replayed offer: no second answer", v.answer(oid, 2) is None)
    oid2 = new_oid()
    v.announce(ih, signed(key, oid2, sdp, 0), oid2)
    check("max_sessions = 1: second viewer not answered", v.answer(oid2, 3) is None)

    st = control()
    w = st.get("webtorrent", {})
    body = json.dumps(st)
    check("GET: caps.webtorrent", st.get("caps", {}).get("webtorrent") == {"available": 1, "enabled": 1},
          st.get("caps", {}).get("webtorrent"))
    check("GET: state on, tracker announced", w.get("state") == "on" and
          [t.get("state") for t in w.get("trackers", [])] == ["announced"], w)
    c = w.get("counters", {})
    check("GET: counters", c.get("bad_auth") == 2 and c.get("replay") == 1 and c.get("full") == 1 and
          c.get("answered") == 1 and c.get("stun_fail") == 0, c)
    check("GET: srflx_last, sessions, audio", w.get("srflx_last", "").startswith("203.0.113.5:") and
          w.get("sessions") == 1 and w.get("audio") == {"g711": "pcmu", "pcma": "none"}.get(AUDIO, AUDIO), w)
    check("GET: no share key", key not in body and cfg_key not in body and "share_key" not in body)

    r = control({"webtorrent": {"action": "share"}})
    check("share action: key + link", r.get("webtorrent") == {
        "key": key, "url": "https://viewer.thingino.com/share.html#key=" + key}, r)

    t_rot = time.time()
    r = control({"webtorrent": {"action": "rotate", "max_sessions": 2}})
    nkey = r.get("webtorrent", {}).get("key", "")
    run.extra_keys += [nkey, nkey[5:]]
    nih = info_hash(nkey) if nkey else ""
    check("rotate: new key returned", r.get("ok") is True and nkey and nkey != key, r)
    evs = wait(lambda: [(m.get("event"), m.get("info_hash")) for m in cam_msgs(tr, t_rot)
                        if m.get("event") in ("stopped", "started")][:2], 4)
    check("rotate: left the old room, joined the new one at once",
          evs == [("stopped", ih), ("started", nih)], evs)
    conf_txt = open(conf).read()
    check("rotate: new key persisted", ("webtorrent.share_key = " + nkey[5:]) in conf_txt)
    gone = wait(lambda: control().get("webtorrent", {}).get("sessions") == 0, 3)
    vu.settimeout(0.3)
    req, txid = stun_req(camufrag + ":VWuf", campwd)
    vu.sendto(req, ("127.0.0.1", camport))
    late = None
    end = time.time() + 1
    while time.time() < end and late is None:
        try:
            pk, addr = vu.recvfrom(2048)
            if pk[8:20] == txid:
                late = pk
        except socket.timeout:
            pass
    check("rotate: the old link's session is closed", gone and late is None)
    oid3 = new_oid()
    v.announce(nih, signed(key, oid3, sdp, 0), oid3)
    check("rotate: offer with the old key refused", v.answer(oid3, 2) is None)
    oid4 = new_oid()
    xpt, xname = ("8", "PCMA") if AUDIO == "pcma" else ("96", "PCMU")
    sdp96 = sdp.replace("m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n", "m=audio 9 UDP/TLS/RTP/SAVPF 111 %s\r\n" % xpt) \
               .replace("a=rtpmap:111 opus/48000/2\r\n", "a=rtpmap:111 opus/48000/2\r\na=rtpmap:%s %s/8000\r\n" % (xpt, xname))
    v.announce(nih, signed(nkey, oid4, sdp96, 0), oid4)
    m4 = v.answer(oid4, 8)
    a4 = (answer_ok(nkey, oid4, m4["answer"]["sdp"]) or "") if m4 else ""
    check("rotate: offer with the new key answered", bool(a4))
    if AUDIO in ("g711", "pcma"):
        check("answer: %s offered under PT %s -> PT %s" % (xname, xpt, xpt),
              re.search(r"m=audio [1-9]\d* UDP/TLS/RTP/SAVPF %s\r\n" % xpt, a4) is not None and
              ("a=rtpmap:%s %s/8000" % (xpt, xname)) in a4, a4[a4.find("m=audio"):])

    r = control({"webtorrent": {"tls_verify": 1}})
    w = wait(lambda: (lambda w: w if w.get("trackers") and w["trackers"][0].get("last_error") in (603, 604)
                      else None)(control().get("webtorrent", {})), 10)
    check("tls_verify = 1 against a self-signed tracker: 603 (or 604 without a CA bundle)", bool(w), control().get("webtorrent"))
    t_back = time.time()
    control({"webtorrent": {"tls_verify": 0}})
    back = wait(lambda: [m for m in cam_msgs(tr, t_back) if m.get("event") == "started"], 10)
    check("tls_verify = 0: announced again", bool(back))

    t_off = time.time()
    r = control({"webtorrent": {"enabled": 0}})
    stopped = wait(lambda: [m for m in cam_msgs(tr, t_off) if m.get("event") == "stopped"], 5)
    w = control().get("webtorrent", {})
    check("disable: leaves the room, state off", bool(stopped) and w.get("state") == "off" and w.get("trackers") == [], w)
    check("disable: remote sessions closed",
          bool(wait(lambda: control().get("webtorrent", {}).get("sessions") == 0, 3)), control().get("webtorrent"))
    r = control({"webtorrent": {"action": "nonsense"}})
    check("unknown action refused (409, 101)", r.get("errors", {}).get("webtorrent.action") == 101, r)


if __name__ == "__main__":
    main()
