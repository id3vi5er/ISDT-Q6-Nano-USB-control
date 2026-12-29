#pragma once
#include <QtWidgets>
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace q6 {
// Readings over time, from the last minute to the last day. Every quantity has its own scale, so each gets a
// plot of its own. All of them share one time axis. The readings stay in memory while the window is open.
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
        int seconds, step; // step: distance of the time marks
    };
    static constexpr Span spans[] = {
        {"1 minute", 60, 15},      {"5 minutes", 300, 60},    {"15 minutes", 900, 300}, {"30 minutes", 1800, 600},
        {"1 hour", 3600, 900},     {"2 hours", 7200, 1800},   {"4 hours", 14400, 3600}, {"8 hours", 28800, 7200},
        {"12 hours", 43200, 10800}, {"24 hours", 86400, 21600}};
    enum Channel { Voltage, Current, Power, Temperature, Channels };
    static const char *name(int c) {
        static const char *names[] = {"Voltage", "Current", "Power", "Temperature"};
        return names[c];
    }
    static QColor ink(int c) {
        static const char *inks[] = {"#1f5fd0", "#d02f2f", "#7a4bb5", "#d99000"};
        return QColor(inks[c]);
    }
    // The temperature line takes its colour from its value: cool below 20 °C, hot from 60 °C.
    static QColor heat(double celsius) {
        static const std::pair<double, QColor> marks[] = {
            {20, "#2b8fc4"}, {32, "#2a9d6f"}, {42, "#d99000"}, {52, "#dd5a1a"}, {60, "#c4161c"}};
        if (celsius <= marks[0].first)
            return marks[0].second;
        for (int i = 1; i < int(std::size(marks)); i++)
            if (celsius < marks[i].first) {
                const double f = (celsius - marks[i - 1].first) / (marks[i].first - marks[i - 1].first);
                const QColor a = marks[i - 1].second, b = marks[i].second;
                return QColor::fromRgbF(float(a.redF() + f * (b.redF() - a.redF())),
                                        float(a.greenF() + f * (b.greenF() - a.greenF())),
                                        float(a.blueF() + f * (b.blueF() - a.blueF())));
            }
        return marks[std::size(marks) - 1].second;
    }
    QString empty = "Waiting for USB readings";
    int gap = 5000; // ms without readings that break the line

    History() {
        setMinimumSize(420, 300);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMouseTracking(true);
    }
    void add(const Sample &s) {
        samples.push_back(s);
        // Forget what no span can show. In larger steps, because this moves the whole list.
        if (s.at - samples.front().at > (keep + 600) * 1000LL)
            samples.erase(samples.begin(), since(s.at - keep * 1000LL));
        update();
    }
    void setSpan(int index) {
        span = std::clamp(index, 0, int(std::size(spans)) - 1);
        update();
    }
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
            for (auto it = since(start()); it != samples.end(); ++it)
                if (auto v = value(*it, channel))
                    r = r ? std::pair{qMin(r->first, *v), qMax(r->second, *v)} : std::pair{*v, *v};
        return r;
    }
    static QString text(int channel, double v) {
        static const char *units[] = {" V", " A", " W", " °C"};
        static const int digits[] = {3, 3, 2, 0};
        return QString::number(v, 'f', digits[channel]) + units[channel];
    }

  private:
    static constexpr int keep = spans[std::size(spans) - 1].seconds;
    std::vector<Sample> samples;
    int span = 1;
    bool shown[Channels] = {true, true, false, true};
    std::optional<double> mouse;

    qint64 start() const { return samples.back().at - spans[span].seconds * 1000LL; }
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
    void mouseMoveEvent(QMouseEvent *e) override {
        mouse = e->position().x();
        update();
    }
    void leaveEvent(QEvent *) override {
        mouse.reset();
        update();
    }
    // The reading under the mouse
    const Sample *pointed(const QRectF &area) const {
        if (!mouse || samples.empty() || *mouse < area.left() || *mouse > area.right())
            return nullptr;
        const double perPixel = spans[span].seconds * 1000. / area.width();
        const qint64 wanted = samples.back().at - qint64((area.right() - *mouse) * perPixel);
        const Sample *best = nullptr;
        const auto from = since(wanted);
        for (auto it = from == samples.begin() ? from : from - 1; it != samples.end() && it <= from; ++it)
            if (it->at >= start() && (!best || qAbs(it->at - wanted) < qAbs(best->at - wanted)))
                best = &*it;
        return best && qAbs(best->at - wanted) <= qMax(12 * perPixel, double(gap)) ? best : nullptr;
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.fillRect(rect(), Qt::white);
        p.setRenderHint(QPainter::Antialiasing);
        QFont font = this->font();
        font.setPixelSize(12);
        p.setFont(font);
        const QColor muted("#627877");
        QList<int> channels;
        for (int c = 0; c < Channels; c++)
            if (shown[c])
                channels << c;
        const QRectF all(48, 20, width() - 62, height() - 44);
        if (samples.empty() || channels.isEmpty()) {
            p.setPen(QColor("#567371"));
            p.drawText(rect(), Qt::AlignCenter, samples.empty() ? empty : "Choose what to show");
            return;
        }
        const int seconds = spans[span].seconds;
        auto x = [&](qint64 at) { return all.right() - (samples.back().at - at) / 1000. / seconds * all.width(); };

        // Tint the times in which a task was running, and name them where there is room
        for (auto it = since(start()); it != samples.end();) {
            static const char *names[] = {"Charge", "Discharge", "Storage", "DC Power"};
            auto last = it, next = it + 1;
            while (next != samples.end() && next->task == it->task && next->at - last->at <= gap)
                last = next++;
            if (it->task >= 0 && it->task < 4) {
                const QRectF r(x(it->at), all.top(), qMax(1., x(last->at) - x(it->at)), all.height());
                p.fillRect(r, QColor("#eff5f3"));
                if (r.width() > p.fontMetrics().horizontalAdvance(names[it->task]) + 8) {
                    p.setPen(muted);
                    p.drawText(QRectF(r.left(), 0, r.width(), 18), Qt::AlignCenter, names[it->task]);
                }
            }
            it = next;
        }
        const Sample *under = pointed(all);
        p.setPen(muted);
        if (!under)
            for (int s = 0; s <= seconds; s += spans[span].step)
                p.drawText(QRectF(all.right() - double(s) / seconds * all.width() - 32, all.bottom() + 5, 64, 18),
                           Qt::AlignCenter, s ? "−" + duration(s) : "now");
        else {
            p.drawLine(QPointF(x(under->at), all.top()), QPointF(x(under->at), all.bottom()));
            p.setPen(QColor("#193638"));
            const double w = 110;
            p.drawText(QRectF(qBound(all.left(), x(under->at) - w / 2, all.right() + 12 - w), all.bottom() + 5, w, 18),
                       Qt::AlignCenter, ago(samples.back().at - under->at));
        }
        const double row = all.height() / channels.size();
        for (int i = 0; i < channels.size(); i++)
            plot(p, channels[i], QRectF(all.left(), all.top() + i * row + 26, all.width(), row - 38), x, under);
    }
    template <class X> void plot(QPainter &p, int channel, const QRectF &area, X x, const Sample *under) const {
        const QColor muted("#627877"), dark("#193638");
        const auto limits = range(channel);
        const double latest = value(samples.back(), channel).value_or(0);
        // Heading: name, value now or under the mouse, lowest and highest value
        const QRectF head(area.left(), area.top() - 24, area.width(), 18);
        const auto shownValue = under ? value(*under, channel) : value(samples.back(), channel);
        p.setPen(Qt::NoPen);
        p.setBrush(channel == Temperature && shownValue ? heat(*shownValue) : ink(channel));
        p.drawRoundedRect(QRectF(head.left() + 4, head.top() + 4, 10, 10), 3, 3);
        p.setPen(dark);
        QFont bold = p.font(), normal = p.font();
        bold.setWeight(QFont::DemiBold);
        p.setFont(bold);
        p.drawText(head.adjusted(20, 0, 0, 0), Qt::AlignVCenter,
                   QString(name(channel)) + (shownValue ? "   " + text(channel, *shownValue) : QString()));
        p.setFont(normal);
        p.setPen(muted);
        if (!limits) {
            p.drawText(area, Qt::AlignCenter, "Not reported by this charger");
            return;
        }
        p.drawText(head.adjusted(0, 0, -4, 0), Qt::AlignVCenter | Qt::AlignRight,
                   text(channel, limits->first) + "  to  " + text(channel, limits->second));

        // Lines at round values: 1, 2 or 5 times a power of ten apart
        const double pad = qMax(channel == Temperature ? 1 : channel == Power ? .1 : .02,
                                (limits->second - limits->first) * .05);
        const double rough = (limits->second - limits->first + 2 * pad) / qBound(2., area.height() / 45, 5.);
        const double power = std::pow(10., std::floor(std::log10(rough)));
        const double mark = power * (rough > 5 * power ? 10 : rough > 2 * power ? 5 : rough > power ? 2 : 1);
        double lo = std::floor((limits->first - pad) / mark) * mark;
        const double hi = std::ceil((limits->second + pad) / mark) * mark;
        if (channel == Voltage || channel == Power)
            lo = qMax(0., lo);
        auto y = [&](double v) { return area.bottom() - (v - lo) / (hi - lo) * area.height(); };
        const int digits = qMax(0, -int(std::floor(std::log10(mark) + 1e-9)));
        for (int i = 0, lines = qMax(1, qRound((hi - lo) / mark)); i <= lines; i++) {
            const double line = area.bottom() - i * area.height() / lines;
            const double at = lo + i * mark;
            // Zero matters for the current: it separates charging from discharging
            p.setPen(QColor(channel == Current && lo < -mark / 2 && qAbs(at) < mark / 2 ? "#9fb5b2" : "#dde7e6"));
            p.drawLine(QPointF(area.left(), line), QPointF(area.right(), line));
            p.setPen(muted);
            p.drawText(QRectF(0, line - 9, area.left() - 7, 18), Qt::AlignVCenter | Qt::AlignRight,
                       QString::number(qAbs(at) < mark / 2 ? 0. : at, 'f', digits));
        }

        // Hours of readings are far more than there are pixels. First, lowest, highest and last value of
        // every pixel column draw the same line, and no short dip gets lost.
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
        for (auto it = since(start()); it != samples.end(); ++it) {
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
        } else {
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
        auto dot = [&](double px, double v) {
            p.setPen(QPen(Qt::white, 2));
            p.setBrush(channel == Temperature ? heat(v) : ink(channel));
            p.drawEllipse(QPointF(px, y(v)), 4.5, 4.5);
        };
        if (under) {
            if (shownValue)
                dot(x(under->at), *shownValue);
        } else if (value(samples.back(), channel))
            dot(area.right(), latest);
    }
};
} // namespace q6
