"""Tests the bridge's logic against the charger's real firmware in the emulator. Needs Unicorn, see rig.py."""
from ctypes import c_uint32, c_void_p
import json
import re
from struct import pack
import sys
from rig import Rig, library, stock, TARGETS, SILENT, REFUSED

STATUS, SET, CONFIRM, OFF, METER = range(5)


def ready(**k):
    r = Rig(**k)
    assert r.attach(), r.state["message"]
    r.run(1500)
    return r
def order(action, seq=0, mode=0, chem=0, cells=0, on=0, ma=0, mv=0):
    return b"\xb6Q6\x02" + pack("<6B2H", action, seq, mode, chem, cells, on, ma, mv)


def test_readings():
    r = ready()
    r.meter(24760, 12010, -1500, 41)
    r.run(1100)
    s = r.state
    assert (s["output_v"], s["current_a"], s["input_v"], s["temperature_c"]) == (12.01, -1.5, 24.76, 41), s
    assert s["status"] == "Bereit" and s["power_w"] == 18.02 and s["dc"] == "OFF" and s["cell_1"] is None

def test_other_model():
    r = ready(model="Q6nanoB")
    assert r.state["status"] == "Bereit" and r.state["temperature_c"] is None and r.state["current_a"] is not None
    assert r.set("dc", "ON"); r.run(2500)
    assert r.state["dc"] == "ON", r.state

def test_switch():
    r = ready()
    assert r.set("dc_v", "12.3") and r.set("dc_a", "1.5"); r.run(2000)
    s = r.state
    assert (s["dc"], s["dc_v"], s["dc_a"], s["message"]) == ("OFF", 12.3, 1.5, "Gespeichert: 12,3 V, höchstens 1,5 A. Ausgang ist aus"), s
    assert not r.q.power
    r.set("dc", "ON"); r.run(2000)
    assert r.q.live() == (3, 12300, 1500) and r.q.power[-1][0] == "on" and r.state["status"] == "DC an", r.state
    r.set("dc_v", "5"); r.run(3000)  # live
    assert r.q.live() == (3, 5000, 1500) and r.state["dc_v"] == 5 and r.state["dc"] == "ON", r.state
    r.set("dc", "OFF"); r.run(1500)
    assert r.q.power[-1] == ("off",) and r.state["dc"] == "OFF" and r.state["message"] == "Ausgang ist aus", r.state

def test_refusals():
    r = ready()
    for name, value in (("dc_v", "30.1"), ("dc_v", "nan"), ("dc_v", "inf"), ("dc_v", ""), ("dc_v", "5V"), ("dc_a", "0.1"),
                        ("dc", "on"), ("stop", ""), ("nonsense", "ON")):
        assert not r.set(name, value), (name, value)
    r.meter(24000, 15800, 0, 30); r.run(1100)  # a battery at the output
    r.set("dc", "ON"); r.run(1500)
    assert not r.q.power and r.state["message"].startswith("Nicht eingeschaltet: Am Ausgang liegen schon 15,8 V"), r.state
    r.detach()
    r.set("dc", "ON")
    assert r.state["message"] == "Lader nicht verbunden, Befehl verworfen"
    r.meter(24000, 0, 0, 30)
    assert r.attach(); r.run(2000)
    assert not r.q.power, "an order from before the connection was carried out"

def test_off_wins():
    r = ready()
    r.set("dc", "ON"); r.run(20); r.set("dc", "OFF"); r.run(3000)
    assert r.state["dc"] == "OFF" and (not r.q.power or r.q.power[-1] == ("off",)), (r.state, r.q.power)
    r.set("dc", "ON"); r.set("stop", "PRESS"); r.run(2000)
    assert r.state["dc"] == "OFF"

def test_battery_task():
    r = ready()
    r.q.cells = 4
    r.run(5000)
    assert r.state["lead"] == "ON"
    s = r.q.send(SET, mode=0, chem=1, cells=4, ma=1500, mv=4200, on=1)
    r.run(1000)
    assert r.state["status"] == "Lädt" and r.state["program"] == "Laden LiPo 4S, 4,20 V/Zelle, 1,5 A", (s, r.state)
    r.meter(24000, 16000, 1500, 35)
    before = r.state["charge_mah"]
    r.run(24000)
    assert 9 <= r.state["charge_mah"] - before <= 11, (before, r.state)  # 1.5 A for 24 s are 10 mAh
    assert abs(r.state["energy_wh"] - r.state["charge_mah"] * .016) < .02
    r.set("dc", "ON"); r.run(300)
    assert r.state["message"].startswith("Lader ist beschäftigt") and r.state["status"] == "Lädt"
    r.set("dc", "OFF"); r.run(300)
    assert r.state["status"] == "Lädt", "the DC switch stopped a battery task"
    r.set("stop", "PRESS"); r.run(1500)
    assert r.state["status"] == "Bereit" and r.q.power[-1] == ("off",)

def test_started_unseen():
    """A task that began after the last poll, with the number the bridge would use next."""
    r = ready()
    r.q.cells = 4
    r.q.gui(200)
    r.q.send(SET, mode=0, chem=1, cells=4, ma=1500, mv=4200, on=1)
    r.set("dc", "ON"); r.run(1500)
    assert r.state["message"].startswith("Lader ist beschäftigt") and r.state["status"] == "Lädt", r.state

def test_cell_query():
    """E4 also silences the charger, so it must stay rare."""
    r = ready()
    r.sent.clear(); r.run(20000)
    assert b"\xe4" not in r.sent
    r.set("read_cells", "PRESS"); r.run(1100)
    assert r.sent.count(b"\xe4") == 1
    r.sent.clear(); r.q.cells = 4; r.run(20000)  # plugged in
    assert r.sent.count(b"\xe4") == 1
    r.q.send(SET, mode=0, chem=1, cells=4, ma=1500, mv=4200, on=1)
    r.sent.clear(); r.run(35000)
    assert 1 <= r.sent.count(b"\xe4") <= 2, r.sent.count(b"\xe4")

def test_stock():
    for model in TARGETS:
        r = ready(model=model, image=stock(TARGETS[model]))
        assert r.state["status"] == "Nur Messwerte" and r.state["input_v"] is not None
        r.set("dc", "ON")
        assert r.state["message"].startswith("Steuern geht nur")
        assert r.client(0, order(STATUS)) == SILENT
        r.run(2000)
        assert r.state["status"] == "Nur Messwerte"

def test_silence():
    r = ready()
    r.dead = True; r.run(5000)
    assert r.state["status"] == "Getrennt" and r.state["output_v"] is None
    r.dead = False
    assert r.attach()

def test_patience():
    """A charger that is plugged in but silent gets a new USB start, soon at first and then less often."""
    lib = library()
    lib.patience_new.restype = c_void_p
    lib.patience_unanswered.argtypes = [c_void_p, c_uint32]
    lib.patience_answered.argtypes = lib.patience_free.argtypes = [c_void_p]
    p = lib.patience_new()
    begin = 2**32 - 20000  # the clock wraps around
    def starts(seconds, since): return [t for t in range(0, seconds * 1000, 2500) if lib.patience_unanswered(p, (since + t) % 2**32)]
    assert not lib.patience_unanswered(p, begin)  # one missed answer is no reason
    lib.patience_answered(p)
    found = starts(400, begin)
    gaps = [b - a for a, b in zip(found, found[1:])]
    assert found[0] == 2500 and gaps[:4] == [5000, 10000, 20000, 40000] and set(gaps[4:]) == {60000}, found
    lib.patience_answered(p)
    assert starts(5, begin) == [2500]
    lib.patience_free(p)

def test_filter():
    r = ready()
    r.sent.clear()
    for bad in ("f0ac", "f6", "22000000 00", "0601", "a0", "a4", "ac", "ce", "02", "0a", "fe", "de02", "fccb", "e400",
                "c05253543132330000", "c04375724361 6c6300", "c0", "c00000000000000000", "c04100420000000000",
                "b651360205" + "00" * 9, "b651360247" + "00" * 9, "b651360201"):
        assert r.client(0, bytes.fromhex(bad)) == REFUSED, bad
    good = r.q.packet(b"\0")
    for i in range(7):
        assert r.raw_client(0, good[:i] + bytes([good[i] ^ 1]) + good[i + 1:])[0] == REFUSED, i
    assert not r.sent, "a refused message reached the charger"
    assert r.client(0, b"\0") == bytes.fromhex("0190ee01") and r.client(0, b"\xe0")[1:7] == b"Q6nano"
    assert r.client(0, order(0x41))[:5] == b"\xb7Q6\x02\x41" and len(r.client(0, order(METER))) == 14

class App:
    """Counts and repeats commands the way Q6-Control does (program.h)."""
    def __init__(self, rig, id): self.r, self.id = rig, id
    def ask(self, action=STATUS, seq=0, **plan):
        a = self.r.client(self.id, order(action, seq, **plan))
        assert len(a) == 29 and a[4] == action
        return a
    def send(self, action, **plan):
        seq = (self.ask()[5] + 1) & 255
        for _ in range(100):
            a = self.ask(action, seq, **plan)
            if a[5] == seq: break
            self.r.run(40)
        else: return "not taken"
        for _ in range(100):
            if a[5] != seq: return "another program"
            if a[6] != 1: return a[6]
            self.r.run(40)
            a = self.ask()
        return "no result"

def test_app():
    r = ready()
    app = App(r, 0)
    assert app.send(SET, mode=3, mv=9000, ma=1000, on=1) == 2
    r.run(1000)
    assert r.state["dc"] == "ON" and r.state["dc_v"] == 9
    r.set("dc", "OFF"); r.run(1500)
    assert r.state["dc"] == "OFF"
    for i in range(300):  # past the end of the 8-bit counters, in turns
        if i % 3 == 0: r.set("dc_v", str(5 + i % 7)); r.run(200)
        assert app.send(SET, mode=3, mv=6000 + 100 * (i % 50), ma=1000) == 2, i
        assert r.q.g(r.q.DC + 2, "H") == 6000 + 100 * (i % 50)
    assert app.send(OFF) == 2

def test_sharing():
    """Commands that meet must never be mistaken for one another."""
    for gap in range(0, 200, 10):
        r = ready()
        a, b = App(r, 0), App(r, 1)
        r.set("dc_v", "7")
        r.run(gap)
        sa, sb = (a.ask()[5] + 1) & 255, (b.ask()[5] + 1) & 255  # both count from the same state
        first = a.ask(SET, sa, mode=3, mv=8000, ma=1000)
        second = b.ask(SET, sb, mode=3, mv=9000, ma=1000)
        if first[5] == sa:  # taken: the other one must notice that its command is not in the charger
            assert second[5] != sb, gap
        for _ in range(60):
            r.run(40)
            if b.ask(SET, sb, mode=3, mv=9000, ma=1000)[5] == sb: break
        else: raise AssertionError(f"second command lost, gap {gap}")
        r.run(500)
        assert r.q.g(r.q.DC + 2, "H") == 9000, gap
        assert a.ask()[5] != sa, "the first program did not notice that it was replaced"
        r.set("dc", "ON"); r.run(1500)
        assert r.state["dc"] == "ON"
        assert b.send(OFF) == 2  # always possible
        r.run(300)
        assert r.state["dc"] == "OFF"

def test_replaced_command_is_not_repeated():
    r = ready()
    app = App(r, 0)
    seq = (app.ask()[5] + 1) & 255
    while app.ask(SET, seq, mode=3, mv=8000, ma=1000, on=1)[5] != seq: r.run(40)
    r.run(1000)
    r.set("stop", "PRESS"); r.run(1500)
    n = len(r.q.power)
    app.ask(SET, seq, mode=3, mv=8000, ma=1000, on=1); r.run(1500)
    assert len(r.q.power) == n and r.state["dc"] == "OFF", "an old start command came back"

def test_discovery():
    for model in TARGETS:
        r = ready(model=model)
        keys, found = json.loads(r.lib.core_state(r.core)), r.discovery()
        ids, longest = set(), 0
        for topic, text in found.items():
            m = json.loads(text)
            longest = max(longest, len(text.encode()))
            component, key = re.fullmatch(r"homeassistant/(\w+)/q6bridge_a1b2c3/(\w+)/config", topic).groups()
            assert m["unique_id"] not in ids and m["device"]["model"] == model
            ids.add(m["unique_id"])
            if component == "button": assert "state_topic" not in m
            else:
                assert m["value_template"] == "{{ value_json.%s }}" % key and key in keys, key
            assert ("command_topic" in m) == (component in ("switch", "number", "button"))
            if "command_topic" in m:  # every control does something
                assert r.set(m["command_topic"].rsplit("/", 1)[1], {"switch": "ON", "number": "3", "button": "PRESS"}[component]), key
        assert len(found) == 26
        print(f"    {len(found)} entities, longest discovery message {longest} bytes, state {len(json.dumps(keys))} bytes")


if __name__ == "__main__":
    tests = {k: f for k, f in globals().items() if k.startswith("test_")}
    for name in sys.argv[1:] or tests:
        tests[name]()
        print("ok  ", name, flush=True)
