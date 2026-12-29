"""The bridge's logic, built as a library, connected to the emulated charger. Used by the tests and fake_bridge.py."""
import ctypes as C
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "q6" / "extension"))
sys.dont_write_bytecode = True
from emulate import Charger, patched, stock  # noqa: E402
from targets import TARGETS  # noqa: E402

REPLY, SILENT, REFUSED = range(3)
EXCHANGE = C.CFUNCTYPE(C.c_bool, C.c_void_p, C.POINTER(C.c_uint8), C.POINTER(C.c_uint8), C.c_int)
MESSAGE = C.CFUNCTYPE(None, C.c_char_p, C.c_char_p)


def library():
    found = sorted((HERE / "build").rglob("core.dll")) + sorted((HERE / "build").rglob("core.so"))
    if not found:
        raise SystemExit("Build the library first: cmake -S bridge/test -B bridge/test/build && "
                         "cmake --build bridge/test/build --config Release")
    lib = C.CDLL(str(found[0]))
    lib.core_new.restype = C.c_void_p
    lib.core_state.restype = C.c_char_p
    for name in "free attach detach step client client_gone command state discovery".split():
        getattr(lib, "core_" + name).argtypes = [C.c_void_p] + {
            "attach": [C.c_uint32], "step": [C.c_uint32], "command": [C.c_char_p, C.c_char_p],
            "client": [C.c_int, C.c_char_p, C.c_char_p, C.c_uint32], "client_gone": [C.c_int], "discovery": [MESSAGE]}.get(name, [])
    lib.core_client_gone.restype = lib.core_free.restype = lib.core_detach.restype = lib.core_step.restype = lib.core_discovery.restype = None
    return lib


class Rig:
    """One bridge with one charger. Time only passes in run()."""
    START = 0xffffff00  # the 32-bit clock wraps early in every test

    def __init__(self, model="Q6nano", image=None, now=START):
        self.target = TARGETS[model]
        self.q = Charger(image or patched(self.target), target=self.target)
        self.now, self.dead, self.sent = now, False, []
        self.lib = library()
        self.callback = EXCHANGE(self.exchange)
        self.core = self.lib.core_new(self.callback)
        self.meter(24000, 0, 0, 30)

    def meter(self, input, output, current, celsius):
        if "meter" in self.target.data:
            m = self.target.data["meter"]
            for i, v in ((0, input), (4, output), (12, current)): self.q.p(m + i, v, "i")
            self.q.p(m + 92, celsius, "b")

    def exchange(self, _, out, reply, timeout):
        raw = bytes(out[:64])
        body = raw[5:raw[1] + 2].replace(b"\xaa\xaa", b"\xaa")[:-1]
        self.sent.append(body)
        answer = None if self.dead else self.q.report(raw)
        if answer is None:
            return False
        C.memmove(reply, answer, 64)
        return True

    def attach(self): return bool(self.lib.core_attach(self.core, self.now))
    def detach(self): self.lib.core_detach(self.core)
    def step(self): self.lib.core_step(self.core, self.now)
    def run(self, ms):
        for _ in range(ms // 10):
            self.now = (self.now + 10) & 0xffffffff
            self.q.gui(5)  # 2 ms each
            self.step()
    def set(self, name, value): return bool(self.lib.core_command(self.core, name.encode(), value.encode()))
    @property
    def state(self): return json.loads(self.lib.core_state(self.core).decode())

    def raw_client(self, id, report):
        reply = C.create_string_buffer(64)
        return self.lib.core_client(self.core, id, report, reply, self.now), reply.raw
    def client(self, id, data):
        """Ask as Q6-Control does. Returns the payload of the reply, or the kind of failure."""
        kind, t = self.raw_client(id, self.q.packet(data))
        if kind != REPLY:
            return kind
        body = t[5:t[1]].replace(b"\xaa\xaa", b"\xaa")[:-1]
        assert t[:t[1]] == self.q.packet(body, True)[:t[1]], "broken frame"
        return body
    def discovery(self):
        found = {}
        self.lib.core_discovery(self.core, MESSAGE(lambda t, m: found.__setitem__(t.decode(), m.decode())))
        return found
