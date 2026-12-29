#pragma once
#include "battery_test.h"
#include "remaining.h"
#include "theme.h"
#include <QtWidgets>

namespace q6 {
// Output voltage and current in large digits, like the display of a multimeter.
class Meter : public QWidget {
    std::optional<double> values[2];
    static QString digits(int i, double v) { // four digits, as far as the charger resolves them
        return QString::number(v, 'f', i == 0 && qAbs(v) >= 9.9995 ? 2 : 3).replace('-', "\u2212");
    }
    void paintEvent(QPaintEvent *) override {
        static const char *names[] = {"MEASURED VOLTAGE", "MEASURED CURRENT"}, *units[] = {"V", "A"}, *inks[] = {"#8cbcff", "#ff9a90"};
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::color("#122e31"));
        p.drawRoundedRect(rect(), 10, 10);
        p.setPen(Theme::color("#2b4a4d"));
        p.drawLine(width() / 2, 14, width() / 2, height() - 14);
        QFont small = font(), big = font();
        small.setPixelSize(12);
        small.setWeight(QFont::DemiBold);
        big.setWeight(QFont::DemiBold);
        for (int i = 0; i < 2; i++) {
            const QRect box(i * width() / 2 + 16, 9, width() / 2 - 32, height() - 18);
            p.setFont(small);
            p.setPen(Theme::color("#9dbdb8"));
            p.drawText(box, Qt::AlignLeft | Qt::AlignTop, names[i]);
            p.setPen(Theme::color(values[i] ? inks[i] : "#5d7c7d"));
            big.setPixelSize(height() > 100 ? 32 : 26);
            p.setFont(big);
            const int unit = p.fontMetrics().horizontalAdvance("V"), base = box.bottom() - 3;
            p.drawText(box.right() - unit, base, units[i]);
            const QString shown = values[i] ? digits(i, *values[i]) : QString("\u2013 \u2013 \u2013");
            for (int size = height() > 100 ? 76 : 54; size > 20; size -= 2) { // smaller only if it does not fit
                big.setPixelSize(size);
                if (QFontMetrics(big).horizontalAdvance(shown) <= box.width() - unit - 9)
                    break;
            }
            p.setFont(big);
            p.drawText(box.right() - unit - 9 - p.fontMetrics().horizontalAdvance(shown), base, shown);
        }
    }

  public:
    Meter() {
        setLarge(false);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAccessibleName("Output voltage and current");
        setStyleSheet("background:transparent;");
    }
    void show(std::optional<double> volts, std::optional<double> amps) {
        if (values[0] == volts && values[1] == amps)
            return;
        values[0] = volts;
        values[1] = amps;
        setAccessibleDescription(volts && amps ? digits(0, *volts) + " V, " + digits(1, *amps) + " A" : "No reading");
        update();
    }
    void setLarge(bool on) { setMinimumSize(460, on ? 124 : 88); }
    QSize sizeHint() const override { return minimumSize(); }
};

// Steps and result of a battery test: what is done, how much came out, and what that says about the battery.
class TestView : public QWidget {
    BatteryTest test;
    qint64 at = 0;
    std::optional<qint64> remaining; // ms, estimated
    static constexpr int resultTop = 98, tilesTop = 164;

    static QString amount(double mAh) { return QString::number(mAh, 'f', mAh < 100 ? 1 : 0); }
    static QColor ink(double percent) {
        return Theme::color(percent >= 80 ? "#08765a" : percent >= 60 ? "#a86a00" : "#b93a2b");
    }
    int steps() const { return test.setup.refill.mode < 0 ? 4 : 5; }
    QString name(int i) const {
        static const char *names[] = {"", "Charge", "Rest", "Discharge", "Rest", "Charge again"};
        return i == 5 && test.setup.refill.mode == 2 ? "To storage" : names[i];
    }
    const Count *count(int i) const {
        const Count *c = i == 1 ? &test.charged : i == 3 ? &test.discharged : i == 5 ? &test.refilled : nullptr;
        return c && c->time ? c : nullptr;
    }
    // The step that runs, or the one that broke off
    int current() const {
        if (test.step() != BatteryTest::Failed)
            return test.step();
        return test.refilled.time ? 5 : test.measured() ? 4 : test.discharged.time ? 3 : test.full ? 2 : 1;
    }
    struct Tile {
        QString name, value, more;
    };
    std::array<Tile, 3> tiles() const {
        const auto low = test.weakest();
        const auto back = test.efficiency();
        const bool known = test.measured();
        return {{{"INTERNAL RESISTANCE", test.resistance ? QString("%1 mΩ").arg(*test.resistance, 0, 'f', 0) : "\u2013",
                  "including cables"},
                 {"LOWEST CELL AT THE END", low && known ? QString("Cell %1").arg(low->first + 1) : "\u2013",
                  low && known                   ? QString("%1 mV below the highest").arg(low->second)
                  : test.setup.discharge.cells < 2 ? "one cell only"
                  : known                        ? "needs the balance lead"
                                                 : "after the discharge"},
                 {"CHARGE RECOVERED", back ? QString("%1 %").arg(*back, 0, 'f', 0) : "\u2013",
                  back                              ? "of the recharged mAh"
                  : test.setup.refill == test.setup.charge ? "after charging again"
                                                    : "needs a full recharge"}}};
    }
    void put(QPainter &p, QRectF box, int align, int size, QColor colour, QString s, bool bold = false) const {
        QFont f = font();
        f.setPixelSize(size);
        f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
        p.setFont(f);
        p.setPen(colour);
        p.drawText(box, align | Qt::TextDontClip, s);
    }
    void paintSteps(QPainter &p) const {
        const QColor green(Theme::color("#148776")), quiet(Theme::color("#c8d8d5")), dark(Theme::color("#193638")), muted(Theme::color("#627877")), red(Theme::color("#b93a2b"));
        const int n = steps(), here = current();
        const bool failed = test.step() == BatteryTest::Failed;
        const double wide = double(width()) / n;
        for (int i = 1; i <= n; i++) {
            const QPointF c((i - .5) * wide, 13);
            if (i < n) {
                p.setPen(QPen(i < here ? green : quiet, 2));
                p.drawLine(c + QPointF(18, 0), c + QPointF(wide - 18, 0));
            }
            const bool done = i < here, now = i == here;
            const QColor colour = now && failed ? red : done || now ? green : quiet;
            p.setPen(QPen(colour, 2));
            p.setBrush(done || (now && failed) ? colour : Theme::color("white"));
            p.drawEllipse(c, 11, 11);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(Theme::color("white"), 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            if (done)
                p.drawPolyline(QPolygonF{c + QPointF(-5, 0), c + QPointF(-1.5, 4), c + QPointF(5, -4)});
            else if (now && failed) {
                p.drawLine(c + QPointF(-4, -4), c + QPointF(4, 4));
                p.drawLine(c + QPointF(-4, 4), c + QPointF(4, -4));
            } else if (now) {
                p.setPen(Qt::NoPen);
                p.setBrush(green);
                p.drawEllipse(c, 5, 5);
            }
            const auto line = [&](int y, int h) { return QRectF((i - 1) * wide, y, wide, h); };
            put(p, line(30, 18), Qt::AlignCenter, 13, done || now ? dark : muted, name(i), done || now);
            if (const Count *a = count(i)) {
                put(p, line(48, 17), Qt::AlignCenter, 13, dark, amount(a->charge) + " mAh");
                put(p, line(65, 16), Qt::AlignCenter, 12, muted,
                    QString("%1 Wh · %2").arg(a->energy / 1000, 0, 'f', a->energy < 99995 ? 2 : 1).arg(Count::clock(a->time).section(':', 0, 1) + " h"));
            } else if (now && !failed && (i == 2 || i == 4))
                put(p, line(48, 17), Qt::AlignCenter, 13, muted, Count::clock(test.restLeft(at)).section(':', 1) + " left");
        }
    }
    void paintResult(QPainter &p) const {
        const QColor dark(Theme::color("#193638")), muted(Theme::color("#627877"));
        const bool known = test.measured(), under = test.step() == BatteryTest::Discharge;
        const double share = test.percent();
        const QColor colour = known ? ink(share) : under ? Theme::color("#148776") : Theme::color("#829191");
        const double left = 128, right = width();
        put(p, QRectF(0, resultTop - 4, left, 50), Qt::AlignLeft | Qt::AlignVCenter, 40, colour,
            known || under ? QString("%1 %").arg(share, 0, 'f', 0) : "\u2013 %", true);
        const QRectF head(left, resultTop - 2, right - left, 20);
        put(p, head, Qt::AlignLeft | Qt::AlignVCenter, 16, colour,
            known   ? test.verdict()
            : under ? (remaining ? "Measuring, " + Remaining::describe(*remaining) : QString("Measuring\u2026"))
            : test.step() == BatteryTest::Failed ? "No result, the test stopped" : "Known after the discharge", true);
        if (known || under)
            put(p, head, Qt::AlignRight | Qt::AlignVCenter, 14, dark,
                QString("%1 of %2 mAh").arg(amount(test.discharged.charge)).arg(test.setup.nominal));
        // The scale shows where a battery counts as worn or weak
        const QRectF bar(left, resultTop + 24, right - left, 12);
        const auto x = [&](double v) { return bar.left() + bar.width() * v / 100; };
        QPainterPath round;
        round.addRoundedRect(bar, 6, 6);
        p.save();
        p.setClipPath(round);
        p.fillRect(QRectF(x(0), bar.top(), x(60) - x(0), bar.height()), Theme::color("#f6dcd8"));
        p.fillRect(QRectF(x(60), bar.top(), x(80) - x(60), bar.height()), Theme::color("#f8e8c8"));
        p.fillRect(QRectF(x(80), bar.top(), x(100) - x(80), bar.height()), Theme::color("#d3ede2"));
        if (known || under)
            p.fillRect(QRectF(bar.left(), bar.top(), x(qMin(share, 100.)) - bar.left(), bar.height()), colour);
        p.setPen(QPen(Theme::color("white"), 2));
        for (int v : {60, 80})
            p.drawLine(QPointF(x(v), bar.top()), QPointF(x(v), bar.bottom()));
        p.restore();
        const double y = bar.bottom() + 2;
        put(p, QRectF(x(0), y, x(60) - x(0), 15), Qt::AlignCenter, 11, muted, "Weak");
        put(p, QRectF(x(60), y, x(80) - x(60), 15), Qt::AlignCenter, 11, muted, "Worn");
        put(p, QRectF(x(80), y, x(100) - x(80), 15), Qt::AlignCenter, 11, muted, "Good");
        put(p, QRectF(x(60) - 20, y, 40, 15), Qt::AlignCenter, 11, muted, "60");
        put(p, QRectF(x(80) - 20, y, 40, 15), Qt::AlignCenter, 11, muted, "80");
    }
    void paintEvent(QPaintEvent *) override {
        if (test.step() == BatteryTest::Idle)
            return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        paintSteps(p);
        paintResult(p);
        const auto all = tiles();
        const double wide = (width() - 2 * 8) / 3.;
        for (int i = 0; i < 3; i++) {
            const QRectF box(i * (wide + 8) + .5, tilesTop + .5, wide - 1, 65);
            p.setPen(Theme::color("#dce5e4"));
            p.setBrush(Theme::color("#f3f8f6"));
            p.drawRoundedRect(box, 8, 8);
            const QRectF in = box.adjusted(11, 7, -6, -6);
            const bool empty = all[i].value == "\u2013";
            put(p, in, Qt::AlignLeft | Qt::AlignTop, 11, Theme::color("#527370"), all[i].name, true);
            put(p, in.translated(0, 1), Qt::AlignLeft | Qt::AlignVCenter, 19, Theme::color(empty ? "#829191" : "#193638"), all[i].value, true);
            put(p, in, Qt::AlignLeft | Qt::AlignBottom, 12, Theme::color("#627877"), all[i].more);
        }
    }

  public:
    TestView() {
        setMinimumSize(500, tilesTop + 67);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAccessibleName("Battery test");
        setStyleSheet("background:transparent;");
    }
    void show(const BatteryTest &t, qint64 now, std::optional<qint64> discharging) {
        test = t;
        at = now;
        remaining = discharging;
        setAccessibleDescription(describe());
        update();
    }
    // The same in words, for screen readers and the tests
    QString describe() const {
        QStringList all;
        for (int i = 1; i <= steps(); i++)
            if (const Count *c = count(i))
                all << name(i) + " " + c->describe();
        if (test.measured())
            all << QString("%1, %2 %, %3 of %4 mAh").arg(test.verdict()).arg(test.percent(), 0, 'f', 0).arg(amount(test.discharged.charge)).arg(test.setup.nominal);
        else if (test.step() == BatteryTest::Failed)
            all << "Test stopped";
        else if (test.step() == BatteryTest::Discharge && remaining)
            all << Remaining::describe(*remaining);
        for (const Tile &t : tiles())
            if (t.value != "\u2013")
                all << t.name.toLower() + " " + t.value + ", " + t.more;
        return all.join(". ");
    }
    QSize sizeHint() const override { return minimumSize(); }
};
} // namespace q6
