"""A bridge without hardware: its real logic, the emulated charger, and Q6-Control's TCP port on this computer only.

  python bridge/test/fake_bridge.py [Q6nano|Q6nanoB]
  Q6-Control --bridge 127.0.0.1
"""
import select
import socket
import sys
import time
from rig import Rig, REPLY, REFUSED

def notice(text): return (b"\0Q6BRIDGE1 " + text).ljust(64, b"\0")

def main(model="Q6nano", port=3628):
    r = Rig(model, now=0)
    assert r.attach()
    r.meter(24000, 0, 0, 30)
    server = socket.create_server(("127.0.0.1", port))
    apps, last = {}, time.monotonic()
    print("Listening on port", port, flush=True)
    while True:
        for s in select.select([server, *apps], [], [], .002)[0]:
            if s is server:
                c, _ = server.accept()
                c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                free = [i for i in range(3) if i not in [a[0] for a in apps.values()]]
                c.sendall(notice(b"OK" if free else b"FULL"))
                if free: apps[c] = [free[0], b""]
                else: c.close()
                continue
            try: data = s.recv(4096)
            except OSError: data = b""
            a = apps[s]
            a[1] += data
            kind = REPLY
            while len(a[1]) >= 64 and kind != REFUSED:
                kind, reply = r.raw_client(a[0], a[1][:64])
                a[1] = a[1][64:]
                if kind == REPLY: s.sendall(reply)
                if kind == REFUSED: s.sendall(notice(b"REFUSED"))
            if not data or kind == REFUSED:
                r.lib.core_client_gone(r.core, a[0])
                del apps[s]
                s.close()
        ms = int((time.monotonic() - last) * 1000)
        if ms >= 8:
            last += ms / 1000
            r.now = (r.now + ms) & 0xffffffff
            r.q.gui(min(100, ms // 2))
            r.step()

if __name__ == "__main__":
    main(*sys.argv[1:2], *map(int, sys.argv[2:3]))
