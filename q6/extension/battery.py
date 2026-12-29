"""A simulated battery for the emulated Q6nano. It answers the start of a task with voltages, a current and the
end of the task, the way the charger's power stage would. For tests and the offline lab, not a battery model."""

CURVE = ((0, 3000), (.05, 3450), (.1, 3600), (.2, 3700), (.4, 3780), (.6, 3880), (.8, 4030), (1, 4200))
CHARGED, DISCHARGED, STORED = 6, 11, 13  # task states that the charger shows with a check mark


def rested(level):
    """Voltage of a cell without load in mV"""
    level = max(0, min(1, level))
    for (a, low), (b, high) in zip(CURVE, CURVE[1:]):
        if level <= b:
            return low + (high - low) * (level - a) / (b - a)


class Battery:
    LEADS = .03  # ohm

    def __init__(self, capacities=(430, 430, 400), resistance=.04, level=.5):
        self.capacities, self.resistance = capacities, resistance  # mAh, ohm of one cell
        self.charge = [c * level for c in capacities]
        self.current, self.heat = 0, 25

    def cells(self, ma):
        return [rested(q / c) + ma * self.resistance for q, c in zip(self.charge, self.capacities)]

    def step(self, q, seconds):
        """Pass time for charger q, which reads the result through its own measurements."""
        while seconds > 0:
            part = min(seconds, 5)
            seconds -= part
            self.current = self.regulate(q)
            self.charge = [c + self.current * part / 3600 for c in self.charge]
            self.heat += (25 + abs(self.current) / 60 - self.heat) * min(1, part / 300)
        cells, meter = self.cells(self.current), q.t.data["meter"]
        q.p(meter, 24760, "I")
        q.p(meter + 4, round(sum(cells) + self.current * self.LEADS), "I")
        q.p(meter + 12, round(self.current), "i")
        q.p(meter + 92, round(self.heat), "b")
        for i in range(6):
            q.p(meter + 40 + 2 * i, round(cells[i]) if i < len(cells) else 0, "H")

    def regulate(self, q):
        """Current in mA for the running task. Ends the task when it is done."""
        state = q.t.power_battery + 29
        mode, target, limit = q.live()
        if mode > 2 or q.g(q.t.power, "I") != q.t.power_battery or q.g(state) != 3:
            return 0
        if mode == 2:  # storage goes in either direction
            mode = 0 if sum(self.cells(0)) < target * len(self.charge) else 1
            done = STORED
        else:
            done = CHARGED if mode == 0 else DISCHARGED
        if mode == 0:
            ma = min(limit, (target - max(self.cells(0))) / self.resistance)
            if ma > limit / 10: return ma
        elif min(self.cells(-limit)) > target:
            return -limit
        q.p(state, done)
        return 0
