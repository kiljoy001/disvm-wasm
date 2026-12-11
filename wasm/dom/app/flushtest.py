#!/usr/bin/env python3
# Raw 9P test for domserve's TFlush: park a .wait read, flush it, make sure
# no late Rread follows, and that the same connection still works.
import socket, struct, sys, time

HOST, PORT = "127.0.0.1", 5642

def s(b):
    b = b.encode() if isinstance(b, str) else b
    return struct.pack("<H", len(b)) + b

def msg(t, tag, body=b""):
    return struct.pack("<IBH", 7 + len(body), t, tag) + body

class Conn:
    def __init__(self):
        self.s = socket.create_connection((HOST, PORT), timeout=5)
        self.buf = b""

    def send(self, t, tag, body=b""):
        self.s.sendall(msg(t, tag, body))

    def recv(self, timeout=2.0):
        self.s.settimeout(timeout)
        while True:
            if len(self.buf) >= 4:
                n = struct.unpack("<I", self.buf[:4])[0]
                if len(self.buf) >= n:
                    m, self.buf = self.buf[:n], self.buf[n:]
                    size, t, tag = struct.unpack("<IBH", m[:7])
                    return t, tag, m[7:]
            try:
                b = self.s.recv(65536)
            except socket.timeout:
                return None
            if not b:
                return "closed"
            self.buf += b

def getstr(b, o):
    n = struct.unpack("<H", b[o:o+2])[0]
    return b[o+2:o+2+n].decode(), o + 2 + n

def expect(c, what, want_type=None, want_tag=None):
    r = c.recv()
    if r is None:
        print(f"FAIL: {what}: no reply"); sys.exit(1)
    t, tag, body = r
    if want_tag is not None and tag != want_tag:
        print(f"FAIL: {what}: tag {tag}, want {want_tag}"); sys.exit(1)
    if want_type is not None and t != want_type:
        print(f"FAIL: {what}: type {t}, want {want_type}"); sys.exit(1)
    err = ""
    if t == 107:  # Rerror
        err, _ = getstr(body, 0)
    return t, tag, body, err

c = Conn()
c.send(100, 0xFFFF, struct.pack("<I", 8192) + s("9P2000"))
t, tag, body, _ = expect(c, "version", 101, 0xFFFF)
msize = struct.unpack("<I", body[:4])[0]

c.send(104, 1, struct.pack("<II", 1, 0xFFFFFFFF) + s("test") + s(""))
expect(c, "attach", 105, 1)

# walk 1 -> body
c.send(110, 2, struct.pack("<IIH", 1, 2, 1) + s("body"))
t, tag, body, err = expect(c, "walk body", 111, 2)
nq = struct.unpack("<H", body[:2])[0]
if nq != 1:
    print("FAIL: walk body:", err or nq); sys.exit(1)

# walk 2 -> .wait
c.send(110, 3, struct.pack("<IIH", 2, 3, 1) + s(".wait"))
t, tag, body, err = expect(c, "walk .wait", 111, 3)
if struct.unpack("<H", body[:2])[0] != 1:
    print("FAIL: walk .wait:", err); sys.exit(1)

c.send(112, 4, struct.pack("<IB", 3, 0))
expect(c, "open", 113, 4)

# first read returns the current stamp
c.send(116, 10, struct.pack("<IQI", 3, 0, 64))
t, tag, body, err = expect(c, "first read", 117, 10)
cnt = struct.unpack("<I", body[:4])[0]
first = body[4:4+cnt].decode()
print("first read:", first)

# second read at offset 0 parks
c.send(116, 11, struct.pack("<IQI", 3, 0, 64))
time.sleep(0.4)
r = c.recv(timeout=0.2)
if r is not None:
    print("FAIL: parked read answered early:", r); sys.exit(1)
print("parked: no reply (good)")

# flush it
c.send(108, 12, struct.pack("<H", 11))
t, tag, body, err = expect(c, "flush", 109, 12)
print("flush: Rflush tag", tag)

# no late Rread for tag 11
r = c.recv(timeout=0.7)
if r is not None:
    print("FAIL: late reply after flush:", r); sys.exit(1)
print("no late reply (good)")

# the connection still works: park again, then poke the page from another
# connection and expect the read to return
c.send(116, 13, struct.pack("<IQI", 3, 0, 64))
time.sleep(0.3)

w = Conn()
w.send(100, 0xFFFF, struct.pack("<I", 8192) + s("9P2000"))
expect(w, "w version", 101, 0xFFFF)
w.send(104, 1, struct.pack("<II", 1, 0xFFFFFFFF) + s("test") + s(""))
expect(w, "w attach", 105, 1)
w.send(110, 2, struct.pack("<IIH", 1, 2, 1) + s("body"))
expect(w, "w walk body", 111, 2)
w.send(110, 3, struct.pack("<IIH", 2, 3, 1) + s("h1"))
expect(w, "w walk h1", 111, 3)
w.send(112, 4, struct.pack("<IB", 3, 1))  # OWRITE
expect(w, "w open h1", 113, 4)
w.send(110, 5, struct.pack("<IIH", 3, 5, 1) + s("text()"))
expect(w, "w walk text", 111, 5)
w.send(112, 6, struct.pack("<IB", 5, 1))
expect(w, "w open text", 113, 6)
data = b"Vaultfall"
w.send(118, 7, struct.pack("<IQI", 5, 0, len(data)) + data)
expect(w, "w write", 119, 7)

t, tag, body, err = expect(c, "read after touch", 117, 13)
cnt = struct.unpack("<I", body[:4])[0]
print("woken read:", body[4:4+cnt].decode())

print("PASS")
