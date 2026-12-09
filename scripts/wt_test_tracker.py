#!/usr/bin/env python3
"""Minimal WebTorrent tracker (the WebSocket mailbox part only), stdlib only.

Relays offers from an announcing peer to the other peers of the room and an
answer to its to_peer_id, as bittorrent-tracker does, and like the public
trackers passes on only "type" and "sdp" of an offer or answer. Used by
scripts/test_wt_e2e.py; also runs on its own for a LAN test with a copy of
the viewer page pointed at it:

    scripts/wt_test_tracker.py --port 8000                # ws://host:8000
    scripts/wt_test_tracker.py --port 8443 --cert c.pem --key k.pem   # wss://

Not a public tracker: no limits, no stats, one thread per connection."""
import argparse, base64, hashlib, json, socket, ssl, struct, sys, threading, time

GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def ws_frame(op, payload, mask=False):
    n = len(payload)
    b1 = 0x80 if mask else 0
    if n < 126:
        h = bytes([0x80 | op, b1 | n])
    elif n < 65536:
        h = bytes([0x80 | op, b1 | 126]) + struct.pack(">H", n)
    else:
        h = bytes([0x80 | op, b1 | 127]) + struct.pack(">Q", n)
    if mask:
        import os
        m = os.urandom(4)
        return h + m + bytes(c ^ m[i % 4] for i, c in enumerate(payload))
    return h + payload


def ws_read(sock):
    """One message: (opcode, payload); fragments joined, control frames returned as they come."""
    def exact(n):
        d = b""
        while len(d) < n:
            c = sock.recv(n - len(d))
            if not c:
                raise OSError("closed")
            d += c
        return d
    data, op0 = b"", None
    while True:
        h = exact(2)
        op, fin, n = h[0] & 0x0F, h[0] & 0x80, h[1] & 0x7F
        if n == 126:
            n = struct.unpack(">H", exact(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", exact(8))[0]
        m = exact(4) if h[1] & 0x80 else None
        p = exact(n)
        if m:
            p = bytes(c ^ m[i % 4] for i, c in enumerate(p))
        if op >= 8:
            return op, p
        if op:
            op0, data = op, p
        else:
            data += p
        if fin:
            return op0, data


def ws_accept(conn):
    req = b""
    while b"\r\n\r\n" not in req:
        c = conn.recv(1024)
        if not c:
            raise OSError("closed")
        req += c
    key = ""
    for line in req.decode("latin-1").split("\r\n"):
        if line.lower().startswith("sec-websocket-key:"):
            key = line.split(":", 1)[1].strip()
    acc = base64.b64encode(hashlib.sha1(key.encode() + GUID).digest()).decode()
    conn.sendall(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                  "Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n" % acc).encode())


def is_id(v):
    return isinstance(v, str) and len(v) == 20 and all(ord(c) < 256 for c in v)


class Tracker:
    def __init__(self, port=0, cert=None, key=None, interval=120, verbose=False):
        self.ctx = None
        if cert:
            self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            self.ctx.load_cert_chain(cert, key)
        self.ls = socket.socket()
        self.ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.ls.bind(("0.0.0.0", port))
        self.ls.listen(16)
        self.ls.settimeout(0.5)
        self.port = self.ls.getsockname()[1]
        self.interval = interval
        self.verbose = verbose
        self.rooms = {}            # info_hash -> {peer_id: conn}
        self.events = []           # (time, peer_id, message) as received
        self.bad_ids = []
        self.lock = threading.Lock()
        self.stop_ev = threading.Event()
        threading.Thread(target=self._accept, daemon=True).start()

    def close(self):
        self.stop_ev.set()
        self.ls.close()

    def _accept(self):
        while not self.stop_ev.is_set():
            try:
                raw, addr = self.ls.accept()
            except (socket.timeout, OSError):
                continue
            threading.Thread(target=self._serve, args=(raw, addr), daemon=True).start()

    def _send(self, conn, obj):
        data = ws_frame(1, json.dumps(obj).encode())
        with self.lock:
            try:
                conn.sendall(data)
            except OSError:
                pass

    def _serve(self, raw, addr):
        conn, me = raw, set()
        try:
            if self.ctx:
                conn = self.ctx.wrap_socket(raw, server_side=True)
            ws_accept(conn)
            while not self.stop_ev.is_set():
                op, p = ws_read(conn)
                if op == 8:
                    break
                if op == 9:
                    with self.lock:
                        conn.sendall(ws_frame(10, p))
                    continue
                if op != 1:
                    continue
                m = json.loads(p.decode())
                with self.lock:
                    self.events.append((time.time(), m.get("peer_id"), m))
                if self.verbose:
                    print("%s: %s" % (addr[0], ",".join(sorted(m))), file=sys.stderr)
                self._handle(conn, m, me)
        except (OSError, ValueError, ssl.SSLError):
            pass
        finally:
            with self.lock:
                for ih, pid in me:
                    if self.rooms.get(ih, {}).get(pid) is conn:
                        del self.rooms[ih][pid]
            try:
                conn.close()
            except OSError:
                pass

    def _handle(self, conn, m, me):
        if m.get("action") != "announce":
            return
        ih, pid = m.get("info_hash"), m.get("peer_id")
        for f in ("info_hash", "peer_id", "to_peer_id", "offer_id"):
            if f in m and not is_id(m[f]):
                self.bad_ids.append("%s=%r" % (f, m[f]))
        if not is_id(ih) or not is_id(pid):
            return
        with self.lock:
            room = self.rooms.setdefault(ih, {})
            if m.get("event") == "stopped":
                if room.get(pid) is conn:
                    del room[pid]
                me.discard((ih, pid))
                return
            room[pid] = conn
            me.add((ih, pid))
            others = [(p, c) for p, c in room.items() if p != pid]
        if "answer" in m:
            to = m.get("to_peer_id")
            dst = self.rooms.get(ih, {}).get(to)
            a = m["answer"]
            if dst:
                self._send(dst, {"action": "announce", "info_hash": ih, "peer_id": pid,
                                 "answer": {"type": a.get("type"), "sdp": a.get("sdp")},
                                 "offer_id": m.get("offer_id")})
            return
        self._send(conn, {"action": "announce", "interval": self.interval, "info_hash": ih,
                          "complete": 0, "incomplete": len(others) + 1})
        for o, (p, c) in zip(m.get("offers") or [], others[:max(0, int(m.get("numwant", 0)))]):
            off = o.get("offer") or {}
            self._send(c, {"action": "announce", "info_hash": ih, "peer_id": pid,
                           "offer": {"type": off.get("type"), "sdp": off.get("sdp")},
                           "offer_id": o.get("offer_id")})


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", type=int, default=8000)
    ap.add_argument("--cert")
    ap.add_argument("--key")
    ap.add_argument("--interval", type=int, default=120)
    a = ap.parse_args()
    t = Tracker(a.port, a.cert, a.key, a.interval, verbose=True)
    print("tracker on %s://0.0.0.0:%d" % ("wss" if a.cert else "ws", t.port), file=sys.stderr)
    try:
        while True:
            time.sleep(3600)
    except KeyboardInterrupt:
        t.close()
