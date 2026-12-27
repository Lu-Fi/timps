#!/usr/bin/env python3
"""Independent (Python) check of src/webrtc/stun.c: verify what the C code
emits, and hand it a request the C code must accept."""
import binascii, hashlib, hmac, os, struct, subprocess, sys, zlib

BIN = sys.argv[1]
PWD = b"VOkJxbRl1RmTxUk/WvJxBt"
MAGIC = 0x2112A442


def integrity(msg):
    """HMAC-SHA1 over msg with the length field patched to include MI."""
    plen = len(msg) - 20 + 24
    m = msg[:2] + struct.pack(">H", plen) + msg[4:]
    return hmac.new(PWD, m, hashlib.sha1).digest()


def fingerprint(msg):
    plen = len(msg) - 20 + 8
    m = msg[:2] + struct.pack(">H", plen) + msg[4:]
    return (zlib.crc32(m) & 0xFFFFFFFF) ^ 0x5354554E


def attrs(msg):
    off, out = 20, []
    while off + 4 <= len(msg):
        t, l = struct.unpack(">HH", msg[off:off + 4])
        out.append((t, off, msg[off + 4:off + 4 + l]))
        off = (off + 4 + l + 3) & ~3
    return out


# --- 1. check the response the C code builds ---------------------------------
txid = os.urandom(12)
ip, port = "192.0.2.77", 51234
hexout = subprocess.check_output(
    [BIN, "resp", binascii.hexlify(txid).decode(), ip, str(port)]).strip()
msg = binascii.unhexlify(hexout)

assert struct.unpack(">H", msg[0:2])[0] == 0x0101, "not a success response"
assert struct.unpack(">H", msg[2:4])[0] == len(msg) - 20, "bad length field"
assert msg[4:8] == struct.pack(">I", MAGIC)
assert msg[8:20] == txid, "txid not echoed"

got = dict((t, (off, v)) for t, off, v in attrs(msg))
assert 0x0020 in got and 0x0008 in got and 0x8028 in got, "missing attributes"

off, v = got[0x0020]
assert v[1] == 1, "not IPv4"
xport = struct.unpack(">H", v[2:4])[0] ^ (MAGIC >> 16)
xaddr = struct.unpack(">I", v[4:8])[0] ^ MAGIC
assert xport == port, xport
assert struct.pack(">I", xaddr) == bytes(int(x) for x in ip.split(".")), xaddr

off, v = got[0x0008]
assert v == integrity(msg[:off]), "MESSAGE-INTEGRITY mismatch"
off, v = got[0x8028]
assert struct.unpack(">I", v)[0] == fingerprint(msg[:off]), "FINGERPRINT mismatch"
print("response OK: XOR-MAPPED-ADDRESS, MESSAGE-INTEGRITY, FINGERPRINT all verify")


# --- 2. hand the C code a request it must accept -----------------------------
def build_request(username, use_candidate, break_mi=False, break_fp=False,
                  late_candidate=False):
    txid = os.urandom(12)
    body = b""

    def attr(t, v):
        return struct.pack(">HH", t, len(v)) + v + b"\x00" * ((4 - len(v) % 4) % 4)

    body += attr(0x0006, username)                     # USERNAME
    body += attr(0x0024, struct.pack(">I", 0x6E7F1EFF))  # PRIORITY
    body += attr(0x802A, os.urandom(8))                # ICE-CONTROLLING
    if use_candidate:
        body += attr(0x0025, b"")
    hdr = struct.pack(">HHI", 0x0001, len(body), MAGIC) + txid
    mi = integrity(hdr + body)
    if break_mi:
        mi = bytes(b ^ 1 for b in mi)
    body += struct.pack(">HH", 0x0008, 20) + mi
    if late_candidate:                                 # outside the MI's coverage
        body += attr(0x0025, b"")
    hdr = struct.pack(">HHI", 0x0001, len(body), MAGIC) + txid
    fp = fingerprint(hdr + body)
    if break_fp:
        fp ^= 1
    body += struct.pack(">HH", 0x8028, 4) + struct.pack(">I", fp)
    hdr = struct.pack(">HHI", 0x0001, len(body), MAGIC) + txid
    return hdr + body


def run_parse(req, user=None):
    argv = [BIN, "parse", binascii.hexlify(req).decode()]
    if user is not None:
        argv.append(user)
    p = subprocess.run(argv, capture_output=True, text=True)
    return p.stdout.strip()


r = run_parse(build_request(b"LFRG:RFRG", False))
assert r == "1 LFRG:RFRG 0", r
print("request accepted:", r)
r = run_parse(build_request(b"LFRG:RFRG", True))
assert r == "1 LFRG:RFRG 1", r
print("nominated request accepted:", r)
r = run_parse(build_request(b"LFRG:RFRG", True, break_mi=True))
assert r.startswith("0"), r
print("tampered MESSAGE-INTEGRITY rejected")
r = run_parse(build_request(b"LFRG:RFRG", True, break_fp=True))
assert r.startswith("0"), r
print("tampered FINGERPRINT rejected")
r = run_parse(build_request(b"LFRG:RFRG", False, late_candidate=True))
assert r == "1 LFRG:RFRG 0", r
print("USE-CANDIDATE after MESSAGE-INTEGRITY ignored:", r)
r = run_parse(build_request(b"LFRG:RFRG", False), "LFRG:RFRG")
assert r == "1 LFRG:RFRG 0", r
r = run_parse(build_request(b"LFRG:XXXX", False), "LFRG:RFRG")
assert r.startswith("0"), r
print("expected USERNAME enforced")


def fp_attr(msg_wo_fp):
    """a valid FINGERPRINT for msg (header length already covering it)"""
    return struct.pack(">HH", 0x8028, 4) + struct.pack(">I", fingerprint(msg_wo_fp))


def relen(msg, extra):
    return msg[:2] + struct.pack(">H", len(msg) - 20 + extra) + msg[4:]


# a FINGERPRINT that is not the last attribute (here: several of them)
req = build_request(b"LFRG:RFRG", False)
req = relen(req, 8)
req = req + fp_attr(req)
assert attrs(req)[-1][0] == 0x8028 and attrs(req)[-2][0] == 0x8028
r = run_parse(req)
assert r.startswith("0"), r
print("repeated FINGERPRINT rejected")

# --- 3. client side (USE_WEBTORRENT): requests the camera sends ---------------
if subprocess.run([BIN, "req", "00" * 12], capture_output=True).returncode == 0:
    txid = os.urandom(12)
    plain = binascii.unhexlify(subprocess.check_output(
        [BIN, "req", binascii.hexlify(txid).decode()]).strip())
    assert plain == struct.pack(">HHI", 0x0001, 0, MAGIC) + txid, plain
    print("bare Binding Request OK (srflx query)")

    tb = os.urandom(8)
    user = "rfrag:LFRG"
    req = binascii.unhexlify(subprocess.check_output(
        [BIN, "req", binascii.hexlify(txid).decode(), user, "1694498815",
         binascii.hexlify(tb).decode()]).strip())
    assert struct.unpack(">H", req[0:2])[0] == 0x0001
    assert struct.unpack(">H", req[2:4])[0] == len(req) - 20
    assert req[8:20] == txid
    got = dict((t, (off, v)) for t, off, v in attrs(req))
    assert got[0x0006][1] == user.encode(), got[0x0006]
    assert got[0x8029][1] == tb, "ICE-CONTROLLED tiebreaker"
    assert struct.unpack(">I", got[0x0024][1])[0] == 1694498815, "PRIORITY"
    off, v = got[0x0008]
    assert v == integrity(req[:off]), "check MESSAGE-INTEGRITY mismatch"
    off, v = got[0x8028]
    assert struct.unpack(">I", v)[0] == fingerprint(req[:off]), "check FINGERPRINT mismatch"
    assert attrs(req)[-1][0] == 0x8028 and attrs(req)[-2][0] == 0x0008
    print("ICE check OK: USERNAME, ICE-CONTROLLED, PRIORITY, MESSAGE-INTEGRITY, FINGERPRINT")
    r = run_parse(req)
    assert r == "1 rfrag:LFRG 0", r
    print("our own responder accepts the check:", r)

    def success(txid, attrs_):
        body = b"".join(struct.pack(">HH", t, len(v)) + v for t, v in attrs_)
        return struct.pack(">HHI", 0x0101, len(body), MAGIC) + txid + body

    def xma(ip, port):
        a = struct.unpack(">I", bytes(int(x) for x in ip.split(".")))[0] ^ MAGIC
        return struct.pack(">BBHI", 0, 1, port ^ (MAGIC >> 16), a)

    def ma(ip, port):
        return struct.pack(">BBH", 0, 1, port) + bytes(int(x) for x in ip.split("."))

    def run_success(msg, txid):
        return subprocess.run([BIN, "success", binascii.hexlify(msg).decode(),
                               binascii.hexlify(txid).decode()],
                              capture_output=True, text=True).stdout.strip()

    r = run_success(success(txid, [(0x0020, xma("203.0.113.9", 40001))]), txid)
    assert r == "1 203.0.113.9 40001", r
    r = run_success(success(txid, [(0x0001, ma("198.51.100.1", 1)),
                                   (0x0020, xma("203.0.113.9", 40001))]), txid)
    assert r == "1 203.0.113.9 40001", r
    r = run_success(success(txid, [(0x0020, xma("203.0.113.9", 40001)),
                                   (0x0001, ma("198.51.100.1", 1))]), txid)
    assert r == "1 203.0.113.9 40001", "XOR-MAPPED-ADDRESS must win: " + r
    r = run_success(success(txid, [(0x0001, ma("198.51.100.1", 3478))]), txid)
    assert r == "1 198.51.100.1 3478", r
    r = run_success(success(os.urandom(12), [(0x0020, xma("203.0.113.9", 1))]), txid)
    assert r == "0", "foreign txid accepted: " + r
    r = run_success(success(txid, [(0x0020, struct.pack(">BBH", 0, 2, 1) + bytes(16))]), txid)
    assert r == "0", "IPv6 mapped address accepted: " + r
    print("Binding Success parse OK (XOR-MAPPED wins, txid match, IPv4 only)")
print("ALL OK")
