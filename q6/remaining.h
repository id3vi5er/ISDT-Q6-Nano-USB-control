#pragma once
#include "plans.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace q6 {
// Estimates how long a lithium battery still needs to reach the end voltage. It compares the voltage so far with
// typical discharge curves for many capacities, and averages those that fit. The more they disagree, the less is
// known, and then it says nothing. Other types keep nearly the same voltage until the end, so it leaves them out.
class Remaining {
    struct Point {
        double charge, volts, amps; // mAh, mV per cell under load, A
    };
    using Curve = std::array<double, 12>;
    static constexpr Curve level{0, .05, .1, .2, .3, .4, .5, .6, .7, .8, .9, 1};
    std::vector<Curve> curves;
    std::vector<Point> points;
    double rest = 0, end = 0, label = 0, spacing = 1, amps = 0, charge = 0;
    qint64 worked = -1, finish = -1;
    Plan plan;
    int begun = 0; // mV

    static double line(double x, const Curve &from, const Curve &to) {
        if (x <= from.front())
            return to.front();
        for (size_t i = 1; i < from.size(); i++)
            if (x <= from[i])
                return to[i - 1] + (to[i] - to[i - 1]) * (x - from[i - 1]) / (from[i] - from[i - 1]);
        return to.back();
    }
    std::optional<double> left() const { // mAh
        struct Guess {
            double left, misfit, drop;
        };
        std::vector<Guess> all;
        const double n = 8, noise = 18, first = (rest - points.front().volts) / points.front().amps; // mΩ
        const double low = label ? label * .25 : std::max(charge, 50.), high = label ? label * 1.4 : std::max(charge * 25, 100.);
        const int sizes = 50;
        for (const Curve &c : curves) {
            const double start = line(rest, c, level);
            for (int k = 0; k < sizes; k++) {
                const double capacity = low * std::pow(high / low, double(k) / (sizes - 1));
                std::vector<double> open;
                double ri = 0, ii = 0;
                for (const Point &p : points) {
                    const double s = start - p.charge / capacity;
                    open.push_back(s < 0 ? c[0] + s * 20000 : line(s, level, c));
                    ri += (open.back() - p.volts) * p.amps / points.size();
                    ii += p.amps * p.amps / points.size();
                }
                // The resistance that fits best, not far from the one seen at the start
                const double trust = 1 / (25. * 25) * ii;
                const double r = (ri * n / (noise * noise) + first * trust) / (ii * n / (noise * noise) + trust);
                double misfit = (r - first) * (r - first) * trust;
                for (size_t i = 0; i < points.size(); i++) {
                    const double off = open[i] - r * points[i].amps - points[i].volts;
                    misfit += n * off * off / (noise * noise) / points.size();
                }
                if (label) // most batteries have a little less than the label says
                    misfit += std::pow(std::log(capacity / (.85 * label)) / .25, 2);
                const double drop = charge / capacity;
                all.push_back({std::max(0., start - drop - line(end + r * amps, c, level)) * capacity, misfit, drop});
            }
        }
        std::sort(all.begin(), all.end(), [](const Guess &a, const Guess &b) { return a.left < b.left; });
        double best = 1e9, sum = 0, drop = 0;
        for (const Guess &g : all)
            best = std::min(best, g.misfit);
        for (Guess &g : all) {
            g.misfit = std::exp(-.5 * (g.misfit - best));
            sum += g.misfit;
            drop += g.misfit * g.drop;
        }
        auto part = [&](double share) {
            double s = 0;
            for (const Guess &g : all)
                if ((s += g.misfit) >= share * sum)
                    return g.left;
            return all.back().left;
        };
        const double middle = part(.5);
        if ((part(.84) - part(.16)) / 2 > .2 * (middle + charge) || (!label && drop / sum < .08))
            return {};
        return middle;
    }

  public:
    // voltage: mV of the whole battery without load, just before the start. nominal: mAh on the label, 0 if unknown.
    void begin(const Plan &p, int voltage, int nominal = 0) {
        static constexpr Curve flat{3000, 3450, 3680, 3740, 3770, 3790, 3820, 3870, 3920, 3980, 4060, 4200},
            lipo{3270, 3610, 3690, 3730, 3770, 3800, 3840, 3870, 3950, 4020, 4110, 4200},
            nmc{3000, 3250, 3380, 3490, 3560, 3610, 3670, 3760, 3860, 3960, 4060, 4200},
            nca{2900, 3200, 3340, 3470, 3550, 3620, 3690, 3790, 3880, 3970, 4060, 4180};
        *this = {};
        plan = p;
        begun = voltage;
        const double cell = p.cells > 0 ? double(begun) / p.cells : 0;
        if (p.mode != 1 || !p.lithium() || p.chemistry == 3 || cell < p.target || cell > 4600)
            return;
        rest = cell;
        end = p.target;
        label = nominal;
        const double more = p.chemistry == 0 ? 150 : p.chemistry == 6 ? 250 : 0; // full at 4.35 V or 4.45 V
        for (const auto &[a, b] : {std::pair{flat, flat}, {lipo, lipo}, {nmc, nmc}, {nca, nca}, {flat, nmc}, {lipo, nmc}, {lipo, nca}}) {
            Curve c;
            for (size_t i = 0; i < c.size(); i++)
                c[i] = (a[i] + b[i]) / 2 + more * std::pow(level[i], 3);
            curves.push_back(c);
        }
        cells = p.cells;
    }
    // drawn: mAh since the start
    void add(qint64 at, double drawn, int ma, int mv) {
        const double a = qAbs(ma) / 1000.;
        if (curves.empty() || ma > -50 || mv <= 0)
            return;
        amps = points.empty() ? a : amps + (a - amps) * .1;
        charge = drawn;
        if (points.empty() || drawn - points.back().charge >= spacing)
            points.push_back({drawn, double(mv) / cells, a});
        if (points.size() > 64) { // half as many, twice as far apart
            for (size_t i = 0; i < points.size() / 2; i++)
                points[i] = points[2 * i];
            points.resize(points.size() / 2);
            spacing *= 2;
        }
        if (points.size() >= 4 && (worked < 0 || at - worked >= 10000)) {
            worked = at;
            const auto mAh = left();
            finish = mAh ? at + qint64(*mAh / amps * 3600) : -1; // 1 mAh / 1 A = 3600 ms
        }
    }
    std::optional<qint64> time(qint64 at) const { return finish < 0 ? std::nullopt : std::optional(qMax<qint64>(0, finish - at)); }
    bool possible() const { return !curves.empty(); }
    QJsonObject save() const {
        QJsonArray all;
        for (const Point &p : points)
            all << QJsonArray{p.charge, p.volts, p.amps};
        return {{"plan", plan.save()}, {"open", begun}, {"label", label}, {"points", all}, {"spacing", spacing}, {"amps", amps}, {"charge", charge}};
    }
    static Remaining load(const QJsonObject &o) {
        Remaining r;
        r.begin(Plan::load(o["plan"]), o["open"].toInt(), o["label"].toInt());
        if (!r.possible())
            return r;
        for (const auto &v : o["points"].toArray())
            if (const auto a = v.toArray(); a[2].toDouble() > 0)
                r.points.push_back({a[0].toDouble(), a[1].toDouble(), a[2].toDouble()});
        r.spacing = qMax(1., o["spacing"].toDouble()), r.amps = o["amps"].toDouble(), r.charge = o["charge"].toDouble();
        return r;
    }
    static QString describe(qint64 ms) {
        const qint64 minutes = (ms + 30000) / 60000, step = minutes > 30 ? 5 : 1, m = (minutes + step / 2) / step * step;
        return m < 1 ? QString("almost done") : m < 60 ? QString("about %1 min left").arg(m)
                                                      : QString("about %1:%2 h left").arg(m / 60).arg(m % 60, 2, 10, QChar('0'));
    }

  private:
    int cells = 1;
};
} // namespace q6
