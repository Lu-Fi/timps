#!/usr/bin/env python3
"""Talk-back over the WebTorrent share session, end to end on loopback.

Like test_wt_e2e.py (local tracker, fake STUN, signed offer), but with media:
openssl s_client does the DTLS-SRTP handshake through a small UDP relay (so
the camera sees one address for ICE and DTLS), this script SRTP-protects
PCMU packets with the exported keys and sends them as the viewer's
microphone. The sim (USE_BACKCHANNEL) writes what reaches the speaker to
$TIMPS_SIM_AO, which is compared with the decoded mu-law. No sound anywhere.

usage: scripts/test_wt_talk.py <timpsd-sim built with WebRTC + WebTorrent + backchannel>
Needs openssl (s_client with -use_srtp/-keymatexport), ffmpeg and python3-cryptography."""
import hashlib, hmac, os, re, select, shutil, signal, socket, struct, subprocess, sys, tempfile
import threading, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_wt_e2e as e2e  # noqa: E402
from test_wt_e2e import (check, wait, eff_key, info_hash, control, stun_req, FakeStun,  # noqa: E402
                         Viewer, signed, new_oid, answer_ok, Tracker, HTTP, FAIL)
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes  # noqa: E402

SIM = os.path.abspath(sys.argv[1])


# ---------------- SRTP (RFC 3711, AES-CM + HMAC-SHA1-80) ----------------
def aes_ctr(key, iv, data):
    e = Cipher(algorithms.AES(key), modes.CTR(iv)).encryptor()
    return e.update(data) + e.finalize()


def kdf(mk, ms, label, n):
    x = bytearray(ms + b"\0\0")
    x[7] ^= label
    return aes_ctr(mk, bytes(x), b"\0" * n)


def protect(mk, ms, pkt, roc=0):
    key, auth, salt = kdf(mk, ms, 0, 16), kdf(mk, ms, 1, 20), kdf(mk, ms, 2, 14)
    seq = struct.unpack(">H", pkt[2:4])[0]
    ssrc = struct.unpack(">I", pkt[8:12])[0]
    v = int.from_bytes(salt + b"\0\0", "big") ^ (ssrc << 64) ^ (((roc << 16) | seq) << 16)
    out = pkt[:12] + aes_ctr(key, v.to_bytes(16, "big"), pkt[12:])
    return out + hmac.new(auth, out + struct.pack(">I", roc), hashlib.sha1).digest()[:10]


RESENT = [None]                           # resends the budget test saw

def protect_rtcp(mk, ms, pkt, index):
    key, auth, salt = kdf(mk, ms, 3, 16), kdf(mk, ms, 4, 20), kdf(mk, ms, 5, 14)
    ssrc = struct.unpack(">I", pkt[4:8])[0]
    v = int.from_bytes(salt + b"\0\0", "big") ^ (ssrc << 64) ^ (index << 16)
    out = pkt[:8] + aes_ctr(key, v.to_bytes(16, "big"), pkt[8:]) + struct.pack(">I", 0x80000000 | index)
    return out + hmac.new(auth, out, hashlib.sha1).digest()[:10]


# ---------------- G.711 mu-law ----------------
def ulaw_dec(b):
    b = ~b & 0xFF
    t = ((b & 0x0F) << 3) + 0x84
    t <<= (b & 0x70) >> 4
    return (0x84 - t) if b & 0x80 else (t - 0x84)


def ulaw_tone(n, f=440):
    import math
    out = bytearray()
    for i in range(n):
        x = int(8000 * math.sin(2 * math.pi * f * i / 8000))
        s = 0x80 if x < 0 else 0
        x = min(abs(x), 32635) + 0x84
        e = 7
        while e and not (x & (0x4000 >> (7 - e))):
            e -= 1
        out.append(~(s | (e << 4) | ((x >> (e + 3)) & 0x0F)) & 0xFF)
    return bytes(out)


class Relay:
    """viewer socket <-> s_client: ICE goes out from `sock`, DTLS is relayed."""
    def __init__(self, sock, cam):
        self.sock, self.cam = sock, cam
        self.inner = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.inner.bind(("127.0.0.1", 0))
        self.inner.settimeout(0.05)
        self.sock.settimeout(0.05)
        self.client = None
        self.stun = []
        self.media = []                   # arrival times of the camera's RTP
        self.raw = []                     # (time, packet) of the camera's RTP
        self.on = True
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while self.on:
            try:
                r, _, _ = select.select([self.inner, self.sock], [], [], 0.05)
                if self.inner in r:
                    d, a = self.inner.recvfrom(4096)
                    self.client = a
                    self.sock.sendto(d, self.cam)
                if self.sock in r:
                    d, a = self.sock.recvfrom(4096)
                    if 20 <= d[0] <= 63 and self.client:
                        self.inner.sendto(d, self.client)
                    elif d[0] <= 3:
                        self.stun.append(d)
                    elif 128 <= d[0] <= 191 and not 192 <= d[1] <= 223:
                        self.media.append(time.time())
                        self.raw.append((time.time(), d))
            except (socket.timeout, OSError, ValueError):
                pass


def main():
    d = tempfile.mkdtemp(prefix="wt-talk-")
    cert, keyf, vid = d + "/c.pem", d + "/k.pem", d + "/v.h264"
    vcert, vkey = d + "/vc.pem", d + "/vk.pem"
    for c, k in ((cert, keyf), (vcert, vkey)):
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                        "-nodes", "-days", "2", "-subj", "/CN=localhost", "-keyout", k, "-out", c],
                       check=True, capture_output=True)
    der = subprocess.run(["openssl", "x509", "-in", vcert, "-outform", "DER"], check=True,
                         capture_output=True).stdout
    e2e.FP = "sha-256 " + ":".join("%02X" % b for b in hashlib.sha256(der).digest())
    subprocess.run(["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc=size=640x360:rate=15",
                    "-t", "4", "-pix_fmt", "yuv420p", "-c:v", "libx264", "-profile:v", "baseline",
                    "-g", "15", "-bsf:v", "h264_mp4toannexb", "-f", "h264", vid], check=True)
    subprocess.run(["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=16000",
                    "-t", "4", "-ac", "1", "-c:a", "aac", "-f", "adts", d + "/a.aac"], check=True)
    tr = Tracker(0, cert, keyf, interval=60)
    stun = FakeStun()
    cfg_key = "viewerkey-123"
    conf, ao = d + "/timps.conf", d + "/ao.raw"
    with open(conf, "w") as f:
        f.write("rtsp.enabled = 0\nhttp.enabled = 1\nhttp.port = %d\nhttp.https = 0\n"
                "http.tls_cert = %s\nhttp.tls_key = %s\nwebrtc.enabled = 2\n"
                "video0.enabled = 1\nvideo0.codec = h264\nvideo0.width = 640\nvideo0.height = 360\n"
                "video0.fps = 15\nvideo0.bitrate = 100\nvideo1.enabled = 0\njpeg.enabled = 0\nsim.video0 = %s\n"
                "webtorrent.enabled = 1\nwebtorrent.tracker = wss://localhost:%d\n"
                "webtorrent.tls_verify = 0\nwebtorrent.stun_server = 127.0.0.1\n"
                "webtorrent.stun_port = %d\nwebtorrent.share_key = %s\nwebtorrent.max_sessions = 3\n"
                "webtorrent.talk = 1\n"
                "audio.enabled = 1\naudio.samplerate = 16000\nsim.audio = %s/a.aac\n"
                "audio.codec = aac\naudio.codec2 = pcmu\n"
                "audio.backchannel = 1\naudio.backchannel_rate = 8000\n"
                % (HTTP, cert, keyf, vid, tr.port, stun.port, cfg_key, d))
    logf = open(d + "/sim.log", "w")
    sim = subprocess.Popen([SIM, "-c", conf], stdout=logf, stderr=subprocess.STDOUT, cwd=d,
                           env=dict(os.environ, TIMPS_SIM_AO=ao, TIMPS_SIM_AO_DELAY=d + "/ao_delay"))
    print("sim pid %d, dir %s" % (sim.pid, d))
    try:
        run(tr, cfg_key, d, vcert, vkey, ao)
    finally:
        sim.send_signal(signal.SIGTERM)
        try:
            sim.wait(10)
        except subprocess.TimeoutExpired:
            sim.kill()
        logf.close()
        tr.close()
    log = open(d + "/sim.log").read()
    check("log: talking and the speaker-write time", "remote viewer talking" in log and
          "longest speaker write" in log)
    m = re.search(r"resent (\d+) packets on NACK \((\d+) no longer held, (\d+) over budget, ring 256 KB\); "
                  r"longest video send \d+ ms", log)
    check("log: NACK summary", m is not None and RESENT[0] is not None and
          (int(m.group(1)), int(m.group(2)), int(m.group(3))) == (6 + RESENT[0], 1, 85 - RESENT[0]),
          m.group(0) if m else None)
    check("daemon exited cleanly", sim.returncode == 0, sim.returncode)
    if FAIL:
        print("log kept in", d)
    else:
        shutil.rmtree(d, ignore_errors=True)
    print("FAILED: %s" % ", ".join(FAIL) if FAIL else "ALL OK")
    sys.exit(1 if FAIL else 0)


def offer(v, key, ih, cands, nack=True):
    sdp = e2e.offer_sdp("VWuf", "viewerpasswordviewerpass", cands)
    if nack:
        sdp = sdp.replace("a=rtcp-fb:102 nack pli\r\n", "a=rtcp-fb:102 nack pli\r\na=rtcp-fb:102 nack\r\n")
    oid = new_oid()
    v.announce(ih, signed(key, oid, sdp, 0), oid)
    m = v.answer(oid, 8)
    return answer_ok(key, oid, m["answer"]["sdp"]) if m else None


def run(tr, cfg_key, d, vcert, vkey, ao):
    key = eff_key(cfg_key)
    ih = info_hash(key)
    check("camera announced", bool(wait(lambda: [m for m in e2e.cam_msgs(tr) if m.get("event") == "started"], 15)))
    st = control().get("webtorrent", {})
    check("status: talk = 1 (webtorrent.talk, backchannel up, PCMU)", st.get("talk") == 1, st)

    v = Viewer(tr.port)
    vu = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    vu.bind(("127.0.0.1", 0))
    rest = offer(v, key, ih, [("127.0.0.1", vu.getsockname()[1])])
    check("signed offer answered", rest is not None)
    if not rest:
        return
    amsec = rest[rest.find("m=audio"):]
    check("answer: audio PCMU PT 0 sendrecv, video stays sendonly",
          re.search(r"m=audio [1-9]\d* UDP/TLS/RTP/SAVPF 0\r\n", amsec) is not None and
          "a=sendrecv" in amsec and "a=sendonly" in rest[:rest.find("m=audio")], rest)
    check("answer: generic NACK answered because it was offered",
          re.search(r"a=rtcp-fb:\d+ nack\r\n", rest) is not None, rest)
    vssrc = int(re.search(r"a=ssrc:(\d+) cname", rest).group(1))
    camport = int(re.search(r"m=video (\d+)", rest).group(1))
    cufrag = re.search(r"a=ice-ufrag:(\S+)", rest).group(1)
    cpwd = re.search(r"a=ice-pwd:(\S+)", rest).group(1)
    cam = ("127.0.0.1", camport)

    relay = Relay(vu, cam)
    req, _ = stun_req(cufrag + ":VWuf", cpwd)
    vu.sendto(req, cam)
    check("ICE check answered", bool(wait(lambda: relay.stun, 2)))
    sc = subprocess.Popen(["openssl", "s_client", "-dtls1_2", "-connect", "127.0.0.1:%d" % relay.inner.getsockname()[1],
                           "-cert", vcert, "-key", vkey, "-use_srtp", "SRTP_AES128_CM_SHA1_80",
                           "-keymatexport", "EXTRACTOR-dtls_srtp", "-keymatexportlen", "60"],
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = b""
    km = None
    end = time.time() + 8
    os.set_blocking(sc.stdout.fileno(), False)
    while time.time() < end and km is None:
        try:
            out += sc.stdout.read() or b""
        except (BlockingIOError, TypeError):
            pass
        m = re.search(rb"Keying material: ?\s*([0-9A-Fa-f]{120})", out)
        if m:
            km = bytes.fromhex(m.group(1).decode())
        time.sleep(0.05)
    check("DTLS-SRTP handshake through the relay, 60 bytes keying material", km is not None, out[-400:])
    if not km:
        sc.kill()
        return
    ck, cs = km[:16], km[32:46]          # we are the DTLS client: client key + salt
    ssrc = 0x7A1C0001

    # generic NACK: the camera resends the protected packets unchanged
    wait(lambda: len([1 for _, p in relay.raw if struct.unpack(">I", p[8:12])[0] == vssrc]) > 130, 8)
    vid = [p for _, p in relay.raw if struct.unpack(">I", p[8:12])[0] == vssrc]
    pick = vid[-20]
    seq = struct.unpack(">H", pick[2:4])[0]
    nxt = {struct.unpack(">H", p[2:4])[0]: p for p in vid}
    n0 = len(relay.raw)
    old = (seq - 4000) & 0xFFFF
    for i, (pid, blp) in enumerate(((seq, 0b11), (old, 0))):
        vu.sendto(protect_rtcp(ck, cs, struct.pack(">BBHIIHH", 0x81, 205, 3, ssrc, vssrc, pid, blp), i), cam)
    time.sleep(0.4)
    again = [p for _, p in relay.raw[n0:]]
    want3 = [nxt.get((seq + k) & 0xFFFF) for k in range(3)]
    check("NACK for 3 recent video packets: each resent byte for byte, an old one not",
          None not in want3 and all(again.count(p) == 1 for p in want3) and
          not any(struct.unpack(">H", p[2:4])[0] == old for p in again), (seq, len(again)))
    n0 = len(relay.raw)
    seq2 = struct.unpack(">H", vid[-30][2:4])[0]
    for i in (2, 3):                      # the same NACK twice in a row
        vu.sendto(protect_rtcp(ck, cs, struct.pack(">BBHIIHH", 0x81, 205, 3, ssrc, vssrc, seq2, 0b11), i), cam)
    time.sleep(0.2)
    again = [p for _, p in relay.raw[n0:]]
    want3 = [nxt.get((seq2 + k) & 0xFFFF) for k in range(3)]
    check("the same NACK twice within 40 ms: each packet resent once",
          None not in want3 and all(again.count(p) == 1 for p in want3), [again.count(p) for p in want3])
    s0 = struct.unpack(">H", vid[-120][2:4])[0]
    fci = b"".join(struct.pack(">HH", (s0 + 17 * k) & 0xFFFF, 0xFFFF) for k in range(5))
    n0 = len(relay.raw)
    vu.sendto(protect_rtcp(ck, cs, struct.pack(">BBHII", 0x81, 205, 2 + 5, ssrc, vssrc) + fci, 4), cam)
    time.sleep(0.4)
    seqs = [struct.unpack(">H", p[2:4])[0] for _, p in relay.raw[n0:]]
    asked = {(s0 + k) & 0xFFFF for k in range(85)}
    got = [q for q in seqs if q in asked]
    RESENT[0] = len(got)
    # bitrate 100 -> the 1 Mbit/s pacing floor: 100 ms of deficit is 12.5 KB
    check("85 packets asked in one NACK: only the budget resent, no duplicates",
          0 < len(got) < 85 and len(set(got)) == len(got) and
          sum(len(nxt[q]) for q in got if q in nxt) <= 12500 + 625 + 1300, (len(got), len(seqs)))
    frames = {}
    for t, p in relay.raw:
        if struct.unpack(">I", p[8:12])[0] == vssrc:
            frames.setdefault(p[4:8], []).append((t, len(p)))
    big = max(frames.values(), key=lambda f: sum(n for _, n in f))
    need = (sum(n for _, n in big) - big[-1][1]) / 125000.0 - 0.005
    check("pacing: the biggest frame is spread at the 1 Mbit/s floor, not sent in one burst",
          len(big) > 3 and big[-1][0] - big[0][0] >= 0.5 * need,
          (len(big), sum(n for _, n in big), round(big[-1][0] - big[0][0], 3)))
    pay = ulaw_tone(160 * 40)

    def pkts(seq0, n, data=pay):
        return [protect(ck, cs, struct.pack(">BBHII", 0x80, 0x80 if i == 0 else 0, seq0 + i,
                                            160 * (seq0 + i), ssrc) + data[160 * i:160 * (i + 1)])
                for i in range(n)]

    def speaker():
        raw = open(ao, "rb").read() if os.path.exists(ao) else b""
        return list(struct.unpack("<%dh" % (len(raw) // 2), raw[:len(raw) // 2 * 2]))

    def sim_log():
        return open(d + "/sim.log").read()

    want = [ulaw_dec(b) for b in pay]
    first = pkts(1000, 40)
    for p in first:
        vu.sendto(p, cam)
        time.sleep(0.02)
    for p in first[:5]:                   # replays
        vu.sendto(p, cam)
    forged = bytearray(first[-1])
    forged[3] ^= 0x55
    vu.sendto(bytes(forged), cam)
    other = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    other.bind(("127.0.0.1", 0))
    for p in pkts(2000, 10):              # valid, but not from the bound peer
        other.sendto(p, cam)
        time.sleep(0.02)
    time.sleep(0.3)
    got = speaker()
    check("speaker got exactly the 40 decoded packets (%d samples); replays, a forgery and "
          "packets from another address dropped" % len(got), got == want, (len(got), len(want)))

    time.sleep(1.5)                       # WRTC_TALK_IDLE_US
    check("speaker given back 1 s after the mic went quiet, session still up",
          re.search(r"stopped talking \(40 packets, 0 dropped", sim_log()) is not None and sc.poll() is None)

    n0 = len(got)
    bpay = os.urandom(160 * 40)           # unique blocks (the tone repeats every 5)
    burst = pkts(3000, 40, bpay)
    for p in burst:                       # 800 ms of audio at once
        vu.sendto(p, cam)
    time.sleep(0.5)
    got = speaker()[n0:]
    acc = len(got) // 160
    bwant = [ulaw_dec(b) for b in bpay]
    blocks = [bwant[160 * i:160 * (i + 1)] for i in range(40)]
    idx = [blocks.index(got[160 * k:160 * (k + 1)]) if got[160 * k:160 * (k + 1)] in blocks else -1
           for k in range(acc)]
    check("a burst is capped at ~200 ms ahead of the clock (%d of 40 packets played, in order)" % acc,
          9 <= acc <= 13 and len(got) == acc * 160 and -1 not in idx and idx == sorted(set(idx)),
          (acc, idx))
    time.sleep(1.5)

    # a slow speaker open/close (~200 ms on a camera) must not stall the media
    open(d + "/ao_delay", "w").write("300")
    n0 = len(speaker())
    t0 = time.time()
    for p in pkts(5000, 30):
        vu.sendto(p, cam)
        time.sleep(0.02)
    time.sleep(1.6)                       # idle release, also delayed
    t1 = time.time()
    open(d + "/ao_delay", "w").write("0")
    arr = [t for t in relay.media if t0 <= t <= t1]
    gap = max((b - a for a, b in zip(arr, arr[1:])), default=9)
    played = (len(speaker()) - n0) // 160
    check("a 300 ms speaker open and close do not stall the media (longest gap %d ms, "
          "%d of 30 packets played)" % (gap * 1000, played),
          gap < 0.2 and 10 <= played <= 25 and
          re.search(r"stopped talking \(\d+ packets, \d+ dropped, longest speaker write 3\d\d ms",
                    sim_log()) is not None, (gap, played))

    r = e2e.urllib.request.Request("http://127.0.0.1:%d/webrtc/whep" % HTTP, method="POST",
                                   headers={"Content-Type": "application/sdp"},
                                   data=e2e.offer_sdp("WHuf", "whepwhepwhepwhepwhepwhep", [])
                                   .replace("SAVPF 111", "SAVPF 0").replace("a=rtpmap:111 opus/48000/2",
                                                                            "a=rtpmap:0 PCMU/8000").encode())
    try:
        wa = e2e.urllib.request.urlopen(r, timeout=10).read().decode()
    except Exception as ex:  # noqa: BLE001
        wa = "error %s" % ex
    check("LAN WHEP with webtorrent.talk = 1: audio PCMU answered sendonly",
          "a=rtpmap:0 PCMU/8000" in wa and "a=sendrecv" not in wa, wa[:400])

    control({"webtorrent": {"talk": 0}})
    time.sleep(1.5)                       # wt.c re-reads the config each second
    n0 = len(speaker())
    for p in pkts(4000, 10):
        vu.sendto(p, cam)
        time.sleep(0.02)
    time.sleep(0.3)
    check("webtorrent.talk = 0 stops talk-back on the running session",
          len(speaker()) == n0, len(speaker()) - n0)
    sc.kill()

    v2 = Viewer(tr.port)
    rest = offer(v2, key, ih, [("127.0.0.1", 50000)], nack=False)
    check("webtorrent.talk = 0: a new offer gets audio sendonly",
          rest is not None and "a=sendrecv" not in rest and control().get("webtorrent", {}).get("talk") == 0,
          rest)
    check("no generic NACK answered when the offer has none",
          rest is not None and re.search(r"a=rtcp-fb:\d+ nack\r\n", rest) is None, rest)

if __name__ == "__main__":
    main()
