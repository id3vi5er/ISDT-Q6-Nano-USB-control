#pragma once
#include "plans.h"
#include <cmath>
#include <optional>

namespace q6 {
// Adds up charge and energy from the readings. The charger does not report them over USB.
struct Count {
    double charge = 0, energy = 0; // mAh, mWh, without direction
    qint64 time = 0, missed = 0;   // ms measured, ms without readings (USB unplugged, PC asleep)
    qint64 bridged = 0;            // part of time: the app was closed, but the current was the same before and after
    bool partial = false;          // the task was already running when the app connected
    void add(qint64 at, int ma, int mv, qint64 gap) {
        const double i = qAbs(double(ma)), w = i * mv / 1000;
        const bool bridge = std::exchange(away, false) && steady && lastMa >= 50 && qAbs(i - lastMa) <= lastMa * .05;
        if (last >= 0) {
            const qint64 dt = at - last;
            if (dt > gap && !bridge)
                missed += dt;
            else {
                if (dt > gap)
                    bridged += dt;
                const double hours = dt / 3.6e6;
                charge += (i + lastMa) / 2 * hours;
                energy += (w + lastMw) / 2 * hours;
                time += dt;
            }
        }
        last = at;
        lastMa = i;
        lastMw = w;
    }
    // The app was closed in between and the task went on. constant: the charger holds the current in this task.
    void resume(bool constant) {
        away = true;
        steady = constant;
    }
    // The task ended in between, nobody knows when
    void lose(qint64 at) {
        if (last >= 0 && at > last)
            missed += at - last;
        last = -1;
    }
    QJsonArray save() const {
        return {charge, energy, double(time), double(missed), double(bridged), partial, double(last), lastMa, lastMw};
    }
    static Count load(const QJsonValue &v) {
        const auto a = v.toArray();
        Count c;
        c.charge = a[0].toDouble(), c.energy = a[1].toDouble();
        c.time = qint64(a[2].toDouble()), c.missed = qint64(a[3].toDouble()), c.bridged = qint64(a[4].toDouble());
        c.partial = a[5].toBool();
        c.last = qint64(a[6].toDouble(-1)), c.lastMa = a[7].toDouble(), c.lastMw = a[8].toDouble();
        return c;
    }
    static QString clock(qint64 ms) {
        const qint64 s = ms / 1000;
        return QString("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'));
    }
    QString describe() const {
        return QString("%1 mAh   ·   %2 Wh   ·   %3")
                   .arg(charge, 0, 'f', charge < 100 ? 1 : 0)
                   .arg(energy / 1000, 0, 'f', 2)
                   .arg(clock(time)) +
               (missed ? QString("   ·   %1 s not measured").arg(missed / 1000) : QString()) +
               (bridged ? QString("   ·   %1 s estimated").arg(bridged / 1000) : QString()) +
               (partial ? "   ·   since connecting" : "");
    }

  private:
    qint64 last = -1;
    double lastMa = 0, lastMw = 0;
    bool away = false, steady = false;
};

// Charge, rest, discharge, rest, then recharge for storage or fully. The discharge from full to empty is the
// capacity. This class only decides what comes next. The control window sends it to the charger, and the
// charger ends every task by itself.
class BatteryTest {
  public:
    enum Step { Idle, Charge, RestFull, Discharge, RestEmpty, Refill, Done, Failed };
    enum Want { Nothing, Start, TurnOff };
    struct Setup {
        QString name;
        int nominal = 0; // mAh on the label
        Plan charge, discharge, refill; // refill.mode < 0: leave it empty
    };
    static constexpr qint64 rest = 300000, settle = 10000; // ms

    Setup setup;
    Count charged, discharged, refilled;
    int full = 0;                     // mV after the rest, without load
    std::optional<double> resistance; // mΩ
    std::array<int, 6> cells{};       // last reading under load
    std::optional<int> hottest;
    QString problem;

    Step step() const { return now; }
    bool running() const { return now > Idle && now < Done; }
    bool measured() const { return now > Discharge && complete; } // the capacity is known
    void begin(const Setup &s, qint64 at) {
        *this = {};
        setup = s;
        enter(Charge, at);
    }
    void stop(QString why) {
        if (!running())
            return;
        problem = why;
        now = Failed;
    }
    const Plan &plan() const {
        return now == Charge ? setup.charge : now == Discharge ? setup.discharge : setup.refill;
    }
    // After the app was closed: is the charger still where this test can go on?
    bool fits(const Status &s) const {
        if (now == RestFull || now == RestEmpty || !launched)
            return !s.active();
        const Plan &p = plan();
        return s.finished() || ended ||
               (s.running && s.task.mode == p.mode && s.task.chemistry == p.chemistry && (s.task.cells == p.cells || p.peak()));
    }
    void resume(qint64 at, const Status &s) {
        low = -1;
        if (!launched || now == RestFull || now == RestEmpty)
            return;
        Count &c = now == Charge ? charged : now == Discharge ? discharged : refilled;
        if (s.running && !s.finished())
            c.resume(now == Discharge);
        else if (!ended)
            c.lose(at);
        if (s.finished())
            ended = false; // turn it off, again if need be
    }
    QJsonObject save() const {
        QJsonArray each;
        for (int mv : cells)
            each << mv;
        QJsonObject o{{"name", setup.name}, {"nominal", setup.nominal}, {"charge", setup.charge.save()},
                      {"discharge", setup.discharge.save()}, {"refill", setup.refill.save()}, {"charged", charged.save()},
                      {"discharged", discharged.save()}, {"refilled", refilled.save()}, {"full", full}, {"cells", each},
                      {"problem", problem}, {"step", int(now)}, {"since", double(since)}, {"loaded", double(loaded)},
                      {"launched", launched}, {"ended", ended}, {"complete", complete}};
        if (resistance)
            o["resistance"] = *resistance;
        if (hottest)
            o["hottest"] = *hottest;
        return o;
    }
    // Idle if there is nothing useful in it
    static BatteryTest load(const QJsonObject &o) {
        BatteryTest t;
        t.setup = {o["name"].toString(), o["nominal"].toInt(), Plan::load(o["charge"]), Plan::load(o["discharge"]), Plan::load(o["refill"])};
        const int step = o["step"].toInt();
        if (step <= Idle || step > Failed || !t.setup.charge.valid() || !t.setup.discharge.valid() ||
            (t.setup.refill.mode >= 0 && !t.setup.refill.valid()) || t.setup.nominal <= 0)
            return {};
        t.charged = Count::load(o["charged"]), t.discharged = Count::load(o["discharged"]), t.refilled = Count::load(o["refilled"]);
        t.full = o["full"].toInt();
        const auto each = o["cells"].toArray();
        for (int i = 0; i < 6; i++)
            t.cells[i] = each.at(i).toInt(); // 0 if there are fewer
        if (o.contains("resistance"))
            t.resistance = o["resistance"].toDouble();
        if (o.contains("hottest"))
            t.hottest = o["hottest"].toInt();
        t.problem = o["problem"].toString();
        t.now = Step(step);
        t.since = qint64(o["since"].toDouble()), t.loaded = qint64(o["loaded"].toDouble(-1));
        t.launched = o["launched"].toBool(), t.ended = o["ended"].toBool(), t.complete = o["complete"].toBool();
        return t;
    }
    qint64 restLeft(qint64 at) const { return qMax<qint64>(0, rest - (at - since)); }
    double percent() const { return setup.nominal ? discharged.charge * 100 / setup.nominal : 0; }
    // Below 80 % of the rated capacity a battery usually counts as worn out for demanding use.
    QString verdict() const { return percent() >= 80 ? "Good" : percent() >= 60 ? "Worn" : "Weak, replace it"; }
    // Lowest cell and distance to the highest one at the end of the discharge
    std::optional<std::pair<int, int>> weakest() const {
        int low = -1, high = 0, count = 0;
        for (int i = 0; i < 6; i++)
            if (cells[i]) {
                count++;
                high = qMax(high, cells[i]);
                if (low < 0 || cells[i] < cells[low])
                    low = i;
            }
        return count > 1 ? std::optional(std::pair{low, high - cells[low]}) : std::nullopt;
    }
    std::optional<double> efficiency() const {
        return now == Done && setup.refill == setup.charge && refilled.charge > 0 && !refilled.missed
                   ? std::optional(discharged.charge * 100 / refilled.charge)
                   : std::nullopt;
    }

    // Call this after every set of readings. idle: no request to the charger is in progress.
    Want tick(qint64 at, const Status &s, const Reading &r, bool idle, qint64 gap = 5000) {
        if (!running() || !idle)
            return Nothing;
        if (now == RestFull || now == RestEmpty) {
            if (s.active()) {
                stop("Something was started on the charger during the rest.");
                return Nothing;
            }
            if (now == RestFull)
                full = r.pack;
            if (at - since < rest)
                return Nothing;
            enter(now == RestFull ? Discharge : setup.refill.mode < 0 ? Done : Refill, at);
            if (now == Done)
                return Nothing;
        }
        const Plan &p = plan();
        if (!launched) {
            if (s.active())
                return Nothing;
            launched = true;
            return Start;
        }
        if (s.running && (s.task.mode != p.mode || (s.task.cells != p.cells && !p.peak()) || s.task.chemistry != p.chemistry)) {
            stop("Another task was started on the charger.");
            return Nothing;
        }
        if (s.finished()) {
            if (ended)
                return Nothing;
            ended = true;
            return TurnOff; // the charger keeps showing the finished task until then
        }
        if (s.wanted)
            return Nothing;
        if (!s.running) {
            if (!ended)
                stop(s.error().isEmpty() ? "The task was stopped on the charger." : s.error());
            else {
                complete |= now == Discharge;
                enter(now == Charge ? RestFull : now == Discharge ? RestEmpty : Done, at);
            }
            return Nothing;
        }
        if (s.noLead && p.lithium() && p.cells > 1) {
            stop("The balance lead came off.");
            return TurnOff;
        }
        (now == Charge ? charged : now == Discharge ? discharged : refilled).add(at, r.current, r.pack, gap);
        if (r.temperature)
            hottest = qMax(hottest.value_or(-100), *r.temperature);
        return now == Discharge ? load(at, p, r) : Nothing;
    }

  private:
    Step now = Idle;
    qint64 since = 0, loaded = -1, low = -1;
    bool launched = false, ended = false, complete = false;
    void enter(Step next, qint64 at) {
        now = next;
        since = at;
        launched = ended = false;
    }
    Want load(qint64 at, const Plan &p, const Reading &r) {
        const int ma = qAbs(r.current);
        if (ma >= 50) {
            if (loaded < 0)
                loaded = at;
            else if (!resistance && at - loaded >= settle && full >= 1000)
                resistance = (full - r.pack) * 1000. / ma;
        }
        const bool any = std::any_of(r.cells.begin(), r.cells.end(), [](int mv) { return mv > 0; });
        if (!any)
            return Nothing;
        cells = r.cells;
        // The charger should have stopped long before
        const bool deep = std::any_of(r.cells.begin(), r.cells.end(),
                                      [&](int mv) { return mv > 0 && mv < p.target - 200; });
        if (!deep)
            low = -1;
        else if (low < 0)
            low = at;
        else if (at - low >= 10000) {
            stop("One cell went far below the end voltage.");
            return TurnOff;
        }
        return Nothing;
    }
};
} // namespace q6
