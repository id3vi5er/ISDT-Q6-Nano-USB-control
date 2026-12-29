#pragma once
#include "theme.h"
#include <QtWidgets>
#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <vector>

namespace q6 {
// Readings over time, from the last minute to the last day. Voltage, current and power share one plot, each with
// its own scale in its own colour. The temperature has a plot of the same height below. The readings stay in
// memory while the window is open. The mouse wheel changes the time span, dragging moves to earlier readings.
class History : public QWidget {
  public:
    struct Sample {
        qint64 at = 0;             // ms on a clock that never jumps
        int pack = 0, current = 0; // mV, mA
        std::optional<int> temperature;
        int task = -1; // running task: charge, discharge, storage, DC, or none
    };
    struct Span {
        const char *name;
        int seconds, label, line; // distance of the time labels and of the lines
    };
    static constexpr Span spans[] = {{"1 minute", 60, 15, 5},           {"5 minutes", 300, 60, 30},
                                     {"15 minutes", 900, 300, 60},      {"30 minutes", 1800, 600, 300},
                                     {"1 hour", 3600, 900, 300},        {"2 hours", 7200, 1800, 600},
                                     {"4 hours", 14400, 3600, 1800},    {"8 hours", 28800, 7200, 3600},
                                     {"12 hours", 43200, 10800, 3600},  {"24 hours", 86400, 21600, 7200}};
    enum Channel { Voltage, Current, Power, Temperature, Channels };
    static const char *name(int c) {
        static const char *names[] = {"Voltage", "Current", "Power", "Temperature"};
        return names[c];
    }
    static QColor ink(int c) {
        static const char *inks[] = {"#1f5fd0", "#d02f2f", "#7a4bb5", "#d99000"};
        return Theme::color(inks[c]);
    }
    // The temperature line takes its colour from its value: cool below 20 °C, hot from 60 °C.
    static QColor heat(double celsius) {
        static const std::pair<double, const char *> marks[] = {
            {20, "#2b8fc4"}, {32, "#2a9d6f"}, {42, "#d99000"}, {52, "#dd5a1a"}, {60, "#c4161c"}};
        if (celsius <= marks[0].first)
            return Theme::color(marks[0].second);
        for (int i = 1; i < int(std::size(marks)); i++)
            if (celsius < marks[i].first) {
                const double f = (celsius - marks[i - 1].first) / (marks[i].first - marks[i - 1].first);
                const QColor a = Theme::color(marks[i - 1].second), b = Theme::color(marks[i].second);
                return QColor::fromRgbF(float(a.redF() + f * (b.redF() - a.redF())),
                                        float(a.greenF() + f * (b.greenF() - a.greenF())),
                                        float(a.blueF() + f * (b.blueF() - a.blueF())));
            }
        return Theme::color(marks[std::size(marks) - 1].second);
    }
    QString empty = "Waiting for USB readings";
    int gap = 5000; // ms without readings that break the line
    std::function<void(int)> zoomed; // the wheel chose another span

    History() {
        setMinimumSize(420, 300);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMouseTracking(true);
        setCursor(Qt::OpenHandCursor);
    }
    // For the file that keeps the readings while the app is closed: 19 bytes each
    static constexpr int record = 19;
    static void pack(QByteArray &to, const Sample &s) {
        QDataStream out(&to, QIODevice::Append);
        out << s.at << qint32(s.pack) << qint32(s.current) << qint16(s.temperature.value_or(-32768)) << qint8(s.task);
    }
    static std::vector<Sample> unpack(const QByteArray &from, qint64 now) {
        std::vector<Sample> all;
        QDataStream in(from);
        for (qsizetype i = from.size() / record; i > 0; i--) {
            qint64 at;
            qint32 pack, current;
            qint16 temperature;
            qint8 task;
            in >> at >> pack >> current >> temperature >> task;
            if (at < now - keep * 1000LL || at >= now || (!all.empty() && at < all.back().at))
                continue;
            all.push_back({at, pack, current, temperature == -32768 ? std::nullopt : std::optional<int>(temperature), task});
        }
        return all;
    }
    QByteArray packed() const {
        QByteArray all;
        for (const Sample &s : samples)
            pack(all, s);
        return all;
    }
    void restore(const std::vector<Sample> &earlier) {
        samples.insert(samples.begin(), earlier.begin(), earlier.end());
        update();
    }
    void clear() {
        samples.clear();
        until.reset();
    }
    void add(const Sample &s) {
        samples.push_back(s);
        // Forget what no span can show. In larger steps, because this moves the whole list.
        if (s.at - samples.front().at > (keep + 600) * 1000LL)
            samples.erase(samples.begin(), since(s.at - keep * 1000LL));
        if (until)
            moveTo(*until);
        update();
    }
    void setSpan(int index) {
        span = std::clamp(index, 0, int(std::size(spans)) - 1);
        if (until)
            moveTo(*until);
        update();
    }
    // Shows the time up to the given one and stays there, or follows the readings again once it reaches the last one.
    // The oldest reading can be moved to the middle.
    void moveTo(qint64 end) {
        if (samples.empty())
            return;
        end = qMax(end, samples.front().at + spans[span].seconds * 500LL);
        until = end < samples.back().at ? std::optional(end) : std::nullopt;
        update();
    }
    bool live() const { return !until; }
    qint64 end() const { return until ? *until : samples.empty() ? 0 : samples.back().at; }
    void show(int channel, bool on) {
        shown[channel] = on;
        update();
    }
    bool shows(int channel) const { return shown[channel]; }
    size_t size() const { return samples.size(); }
    // Lowest and highest value in the time shown, or nothing
    std::optional<std::pair<double, double>> range(int channel) const {
        std::optional<std::pair<double, double>> r;
        if (!samples.empty())
            for (auto it = since(start()), last = since(end() + 1); it != last; ++it)
                if (auto v = value(*it, channel))
                    r = r ? std::pair{qMin(r->first, *v), qMax(r->second, *v)} : std::pair{*v, *v};
        return r;
    }
    static QString text(int channel, double v) {
        static const char *units[] = {" V", " A", " W", " °C"};
        static const int digits[] = {3, 3, 2, 0};
        return QString::number(v, 'f', digits[channel]) + units[channel];
    }

    struct Scale {
        double lo = 0, step = 1;
        int digits = 0;
    };
    // The voltage starts at zero and ends half a volt above the highest one. Its lines are at round values, so
    // the last one can be below the top.
    static std::pair<Scale, double> voltageScale(double most, int lines) {
        const double top = std::ceil((most + .5) * 10 - 1e-6) / 10;
        for (double power = .01;; power *= 10)
            for (double f : {1., 2., 5.})
                if (const double step = f * power; top / step <= lines + 1e-9)
                    return {{0, step, qMax(0, -int(std::floor(std::log10(step) + 1e-9)))}, top / step};
    }

  private:
    static constexpr int keep = spans[std::size(spans) - 1].seconds;
    std::vector<Sample> samples;
    int span = 1;
    bool shown[Channels] = {true, true, true, true};
    std::optional<double> mouse;
    int wheel = 0;
    std::optional<qint64> until; // the right edge, unless it follows the last reading
    struct Drag {
        double x;
        qint64 end;
        bool moved;
    };
    std::optional<Drag> drag;

    qint64 start() const { return end() - spans[span].seconds * 1000LL; }
    QRectF area() const {
        const int electric = shown[Voltage] + shown[Current] + shown[Power];
        const double margin = electric > 1 ? 40. * (electric - 1) + 4 : 14;
        return {44, 20, width() - 44 - margin, height() - 44.};
    }
    double perPixel() const { return spans[span].seconds * 1000. / qMax(1., area().width()); } // ms
    QRectF backButton() const { return {area().right() - 96, 0, 96, 20}; }
    std::vector<Sample>::const_iterator since(qint64 at) const {
        return std::lower_bound(samples.begin(), samples.end(), at,
                                [](const Sample &s, qint64 t) { return s.at < t; });
    }
    static std::optional<double> value(const Sample &s, int channel) {
        switch (channel) {
        case Voltage:
            return s.pack / 1000.;
        case Current:
            return s.current / 1000.;
        case Power:
            return qAbs(double(s.pack) * s.current) / 1e6;
        default:
            return s.temperature ? std::optional<double>(*s.temperature) : std::nullopt;
        }
    }
    static QString duration(int s) {
        return s % 3600 == 0 ? QString("%1 h").arg(s / 3600)
               : s % 60 == 0 ? QString("%1 min").arg(s / 60)
                             : QString("%1 s").arg(s);
    }
    static QString ago(qint64 ms) {
        const int s = int(ms / 1000);
        return s < 1      ? QString("now")
               : s < 60   ? QString("%1 s ago").arg(s)
               : s < 3600 ? QString("%1:%2 min ago").arg(s / 60).arg(s % 60, 2, 10, QChar('0'))
                          : QString("%1:%2 h ago").arg(s / 3600).arg(s / 60 % 60, 2, 10, QChar('0'));
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (samples.empty() || (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton))
            return;
        if (!live() && backButton().contains(e->position())) {
            moveTo(samples.back().at);
            setCursor(Qt::OpenHandCursor);
            return;
        }
        drag = {e->position().x(), end(), false};
        setCursor(Qt::ClosedHandCursor);
    }
    void mouseReleaseEvent(QMouseEvent *) override {
        drag.reset();
        setCursor(Qt::OpenHandCursor);
        update();
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        mouse = e->position().x();
        if (drag) {
            const double by = *mouse - drag->x;
            drag->moved |= qAbs(by) >= 3; // a click alone does not hold the diagram
            if (drag->moved)
                moveTo(drag->end - qint64(by * perPixel()));
        } else {
            setCursor(!live() && backButton().contains(e->position()) ? Qt::PointingHandCursor : Qt::OpenHandCursor);
        }
        update();
    }
    void wheelEvent(QWheelEvent *e) override {
        wheel += e->angleDelta().y(); // a touchpad sends many small steps
        const int steps = wheel / 120;
        wheel -= steps * 120;
        const int next = std::clamp(span - steps, 0, int(std::size(spans)) - 1); // up: closer
        if (next != span) {
            const double right = area().right() - qBound(area().left(), e->position().x(), area().right());
            const qint64 under = end() - qint64(right * perPixel());
            const bool follow = live();
            setSpan(next);
            if (!follow && !samples.empty()) // the time under the mouse stays there
                moveTo(under + qint64(right * perPixel()));
            drag.reset();
            if (zoomed)
                zoomed(next);
        }
        e->accept();
    }
    void leaveEvent(QEvent *) override {
        mouse.reset();
        update();
    }
    // The reading under the mouse
    const Sample *pointed(const QRectF &area) const {
        if (!mouse || (drag && drag->moved) || samples.empty() || *mouse < area.left() || *mouse > area.right())
            return nullptr;
        const qint64 wanted = end() - qint64((area.right() - *mouse) * perPixel());
        const Sample *best = nullptr;
        const auto from = since(wanted);
        for (auto it = from == samples.begin() ? from : from - 1; it != samples.end() && it <= from; ++it)
            if (it->at >= start() && it->at <= end() && (!best || qAbs(it->at - wanted) < qAbs(best->at - wanted)))
                best = &*it;
        return best && qAbs(best->at - wanted) <= qMax(12 * perPixel(), double(gap)) ? best : nullptr;
    }
    // Round numbers so that the given count of lines covers the values. All scales in a plot share its lines.
    static Scale scale(int channel, double least, double most, double lines) {
        const double pad = qMax(channel == Temperature ? 1. : channel == Power ? .1 : .02, (most - least) * .04);
        least = least < 0 ? least - pad : qMax(0., least - pad); // no scale below zero without values there
        most += pad;
        double power = std::pow(10., std::floor(std::log10((most - least) / lines)));
        for (;; power *= 10)
            for (double f : {1., 2., 5.}) {
                const double step = f * power, lo = std::floor(least / step + 1e-9) * step;
                if (lo + lines * step >= most - 1e-9)
                    return {lo, step, qMax(0, -int(std::floor(std::log10(step) + 1e-9)))};
            }
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), Theme::color("white"));
        p.setRenderHint(QPainter::Antialiasing);
        QFont font = this->font();
        font.setPixelSize(12);
        p.setFont(font);
        const QColor muted(Theme::color("#627877"));
        QList<int> electric;
        for (int c : {Voltage, Current, Power})
            if (shown[c])
                electric << c;
        const bool warmth = shown[Temperature];
        if (samples.empty() || (electric.isEmpty() && !warmth)) {
            p.setPen(Theme::color("#567371"));
            p.drawText(rect(), Qt::AlignCenter, samples.empty() ? empty : "Choose what to show");
            return;
        }
        const QRectF all = area();
        const int seconds = spans[span].seconds;
        auto x = [&](qint64 at) { return all.right() - (end() - at) / 1000. / seconds * all.width(); };
        QList<std::pair<QList<int>, QRectF>> plots;
        const int count = !electric.isEmpty() + warmth;
        for (int i = 0; i < count; i++) {
            const double row = all.height() / count;
            plots.append({i || electric.isEmpty() ? QList<int>{Temperature} : electric,
                          QRectF(all.left(), all.top() + i * row + 40, all.width(), row - 50)});
        }

        // Tint the times in which a task was running, and name them where there is room
        for (auto it = since(start()), stop = since(end() + 1); it != stop;) {
            static const char *names[] = {"Charge", "Discharge", "Storage", "DC Power"};
            auto last = it, next = it + 1;
            while (next != stop && next->task == it->task && next->at - last->at <= gap)
                last = next++;
            if (it->task >= 0 && it->task < 4) {
                const double left = x(it->at), wide = qMax(1., x(last->at) - left);
                for (const auto &[channels, area] : plots)
                    p.fillRect(QRectF(left, area.top(), wide, area.height()), Theme::color("#f0f6f4"));
                if (wide > p.fontMetrics().horizontalAdvance(names[it->task]) + 8) {
                    p.setPen(muted);
                    p.drawText(QRectF(left, 0, wide, 18), Qt::AlignCenter, names[it->task]);
                }
            }
            it = next;
        }
        const Sample *under = pointed(all);
        // Following the readings: distance to now. Moved to earlier ones: time of day, so that the lines stay.
        auto clock = [&](qint64 at, bool exact) {
            return QDateTime::fromMSecsSinceEpoch(at).toString(exact ? "HH:mm:ss" : "HH:mm");
        };
        const qint64 zone = QDateTime::fromMSecsSinceEpoch(end()).offsetFromUtc();
        const int first = live() ? 0 : int((end() / 1000 + zone) % spans[span].line);
        for (int s = first; s <= seconds; s += spans[span].line) {
            const qint64 time = end() / 1000 * 1000 - s * 1000LL;
            const double at = live() ? all.right() - double(s) / seconds * all.width() : x(time);
            if (at < all.left() - .5)
                break;
            const bool labelled = (live() ? s : (time / 1000 + zone)) % spans[span].label == 0;
            p.setPen(Theme::color(labelled ? "#cddad7" : "#e4ecea"));
            for (const auto &[channels, area] : plots)
                p.drawLine(QPointF(at, area.top()), QPointF(at, area.bottom()));
            if (labelled && !under) {
                p.setPen(muted);
                p.drawText(QRectF(at - 32, all.bottom() + 1, 64, 18), Qt::AlignCenter,
                           !live() ? clock(time, spans[span].label < 60) : s ? "−" + duration(s) : "now");
            }
        }
        if (under) {
            p.setPen(Theme::color("#193638"));
            const double w = 110;
            p.drawText(QRectF(qBound(all.left(), x(under->at) - w / 2, all.right() + 12 - w), all.bottom() + 1, w, 18),
                       Qt::AlignCenter, live() ? ago(samples.back().at - under->at) : clock(under->at, true));
        }
        if (!live()) {
            p.setPen(QPen(Theme::color("#cddad7"), 1));
            p.setBrush(Theme::color("#f0f6f4"));
            p.drawRoundedRect(backButton().adjusted(.5, .5, -.5, -.5), 6, 6);
            p.setPen(Theme::color("#193638"));
            p.drawText(backButton(), Qt::AlignCenter, "Back to now");
        }
        for (const auto &[channels, area] : plots)
            plot(p, channels, area, x, under);
    }
    template <class X>
    void plot(QPainter &p, const QList<int> &channels, const QRectF &area, X x, const Sample *under) const {
        const QColor muted(Theme::color("#627877")), dark(Theme::color("#193638"));
        double lines = std::clamp(int(area.height() / 38), 2, 8); // not a whole number with a voltage
        Scale volts;
        if (const auto limits = range(Voltage); limits && channels.contains(Voltage))
            std::tie(volts, lines) = voltageScale(limits->second, std::clamp(int(area.height() / 30), 3, 12));
        const int whole = int(lines + 1e-9);
        for (int i = 0; i <= whole; i++) {
            const double at = area.bottom() - i * area.height() / lines;
            p.setPen(Theme::color("#cddad7"));
            p.drawLine(QPointF(area.left(), at), QPointF(area.right(), at));
        }
        if (under) {
            p.setPen(Theme::color("#627877"));
            p.drawLine(QPointF(x(under->at), area.top()), QPointF(x(under->at), area.bottom()));
        }
        QFont bold = p.font(), normal = p.font();
        bold.setWeight(QFont::DemiBold);
        const Sample *last = nullptr; // in the time shown
        if (const auto after = since(end() + 1); after != samples.begin() && (after - 1)->at >= start())
            last = &*(after - 1);
        if (!last) {
            p.setPen(muted);
            p.drawText(area, Qt::AlignCenter, "No readings at this time");
        }
        const double wide = (width() - area.left()) / qMax(channels.size(), qsizetype(3));
        // The voltage on top, because the other two are often flat
        for (int i = int(channels.size()) - 1; i >= 0; i--) {
            const int channel = channels[i];
            const auto limits = range(channel);
            const Sample *current = under ? under : last;
            const auto now = current ? value(*current, channel) : std::nullopt;
            const QColor colour = channel == Temperature && now ? heat(*now) : ink(channel);
            // Name and value now or under the mouse, below that the lowest and highest value
            const double left = area.left() + i * wide;
            p.setPen(Qt::NoPen);
            p.setBrush(colour);
            p.drawRoundedRect(QRectF(left, area.top() - 33, 10, 10), 3, 3);
            p.setPen(dark);
            p.setFont(bold);
            p.drawText(QRectF(left + 15, area.top() - 37, wide * 2, 18), Qt::AlignVCenter,
                       QString(name(channel)) + (now ? "  " + text(channel, *now) : QString()));
            p.setFont(normal);
            p.setPen(muted);
            if (!limits) {
                if (!last)
                    continue;
                p.drawText(area, Qt::AlignCenter, "Not reported by this charger");
                continue;
            }
            p.drawText(QRectF(left + 15, area.top() - 21, wide * 2, 18), Qt::AlignVCenter,
                       number(channel, limits->first) + " to " + number(channel, limits->second));
            const Scale s = channel == Voltage ? volts : scale(channel, limits->first, limits->second, lines);
            auto y = [&](double v) { return area.bottom() - (v - s.lo) / (s.step * lines) * area.height(); };
            // The first scale on the left, the others on the right, each in the colour of its line
            p.setPen(channel == Temperature ? muted : colour);
            for (int n = 0; n <= whole; n++) {
                const double v = s.lo + n * s.step, at = area.bottom() - n * area.height() / lines;
                const QRectF box = i ? QRectF(area.right() + 5 + (i - 1) * 40, at - 9, 38, 18) : QRectF(0, at - 9, area.left() - 6, 18);
                p.drawText(box, Qt::AlignVCenter | (i ? Qt::AlignLeft : Qt::AlignRight),
                           QString::number(qAbs(v) < s.step / 2 ? 0. : v, 'f', s.digits));
            }
            line(p, channel, x, y);
            if (now) {
                p.setPen(QPen(Theme::color("white"), 2));
                p.setBrush(colour);
                p.drawEllipse(QPointF(x(current->at), y(*now)), 4.5, 4.5);
            }
        }
    }
    static QString number(int channel, double v) {
        const auto s = text(channel, v);
        return s.left(s.indexOf(' '));
    }
    // Hours of readings are far more than there are pixels. First, lowest, highest and last value of every pixel
    // column draw the same line, and no short dip gets lost.
    template <class X, class Y> void line(QPainter &p, int channel, X x, Y y) const {
        struct Point {
            double x, v;
            bool move;
        };
        std::vector<Point> points;
        const Sample *before = nullptr;
        int column = -1;
        double low = 0, high = 0, last = 0;
        auto flush = [&] {
            if (column >= 0)
                for (double v : {low, high, last})
                    if (points.back().v != v)
                        points.push_back({column + .5, v, false});
        };
        for (auto it = since(start()), stop = since(end() + 1); it != stop; ++it) {
            const auto v = value(*it, channel);
            if (!v)
                continue;
            const bool cut = !before || it->at - before->at > gap;
            if (const int px = int(x(it->at)); cut || px != column) {
                flush();
                column = px;
                low = high = *v;
                points.push_back({column + .5, *v, cut});
            }
            low = qMin(low, *v);
            high = qMax(high, *v);
            last = *v;
            before = &*it;
        }
        flush();
        if (channel == Temperature) {
            for (size_t i = 1; i < points.size(); i++)
                if (!points[i].move) {
                    p.setPen(QPen(heat((points[i - 1].v + points[i].v) / 2), 2.4, Qt::SolidLine, Qt::RoundCap));
                    p.drawLine(QPointF(points[i - 1].x, y(points[i - 1].v)), QPointF(points[i].x, y(points[i].v)));
                }
            return;
        }
        QPainterPath path;
        for (const auto &pt : points)
            if (pt.move)
                path.moveTo(pt.x, y(pt.v));
            else
                path.lineTo(pt.x, y(pt.v));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(ink(channel), 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
    }
};
} // namespace q6
