#pragma once
#include <QtWidgets>
#include <functional>
#include <optional>

namespace q6 {
// Light and dark colours. The code names the light ones, this table holds their dark partners.
// Colours that are not listed stay the same in both.
class Theme {
  public:
    enum Mode { System, Light, Dark };

    static bool dark() {
        if (mode != System)
            return mode == Dark;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
        return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
#endif
    }
    static QColor color(const char *light) { return QColor(swap(QString::fromLatin1(light))); }
    static QString css(QString sheet) {
        if (!dark())
            return sheet;
        static const QRegularExpression parts("#[0-9a-f]{6}\\b|(?<=background:)white");
        QString out;
        qsizetype from = 0;
        for (auto i = parts.globalMatch(sheet); i.hasNext();) {
            const auto m = i.next();
            out += sheet.mid(from, m.capturedStart() - from) + swap(m.captured());
            from = m.capturedEnd();
        }
        return out + sheet.mid(from);
    }
    // Follows the system until the user chooses. once: do not touch the user's setting.
    static void begin(std::optional<Mode> once = {}) {
        fixed = once.has_value();
        mode = once ? *once : Mode(qBound(0, store().value("theme", 0).toInt(), 2));
        tell();
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, qApp, [] { repaint(); });
#endif
    }
    static void toggle() {
        const Mode wanted = dark() ? Light : Dark;
        mode = System; // choosing what the system uses anyway means following it again
        tell();
        if (dark() != (wanted == Dark)) {
            mode = wanted;
            tell();
        }
        if (!fixed)
            store().setValue("theme", int(mode));
        repaint();
    }
    static QString other() { return dark() ? "Light mode" : "Dark mode"; }
    // Runs now and after every change, as long as the window exists
    static void follow(QWidget *window, std::function<void()> paint) {
        paint();
        windows.push_back({window, paint});
    }

  private:
    static inline Mode mode = Light;
    static inline bool fixed = true;
    static inline std::vector<std::pair<QPointer<QWidget>, std::function<void()>>> windows;

    static QSettings &store() {
        static QSettings s(QSettings::IniFormat, QSettings::UserScope, "Q6Control", "Appearance");
        return s;
    }
    static void tell() { // the title bar and the dialogs of the system
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QGuiApplication::styleHints()->setColorScheme(mode == Dark    ? Qt::ColorScheme::Dark
                                                      : mode == Light ? Qt::ColorScheme::Light
                                                                      : Qt::ColorScheme::Unknown);
#endif
    }
    static void repaint() {
        std::erase_if(windows, [](const auto &w) { return !w.first; });
        for (const auto &w : windows) {
            w.second();
            for (auto child : w.first->findChildren<QWidget *>())
                child->update();
        }
    }
    static QString swap(const QString &light) {
        static const QHash<QString, QString> partner{
            {"white", "#182527"},   {"#f1f5f4", "#0f191b"}, {"#122e31", "#0a1315"}, {"#f3f8f6", "#1f3033"},
            {"#193638", "#e2edea"}, {"#627877", "#93aaa6"}, {"#527370", "#9bb3ae"}, {"#567371", "#9bb3ae"},
            {"#57706f", "#9bb3ae"}, {"#375957", "#a9c6c1"}, {"#436762", "#9cc0b8"}, {"#829191", "#6f8583"},
            {"#879896", "#6f8583"}, {"#c8d8d5", "#365054"}, {"#dce5e4", "#2a3b3e"}, {"#e3e9e7", "#2a3b3e"},
            {"#e8eded", "#1c2a2c"}, {"#f3f6f5", "#1c2a2c"}, {"#eaf1ef", "#26373a"}, {"#cddad7", "#3a4d50"},
            {"#dde7e6", "#3a4d50"}, {"#e4ecea", "#26373a"}, {"#f0f6f4", "#1f3033"}, {"#e5f4ee", "#234046"},
            {"#b6e2d6", "#2a5a50"}, {"#80b6ac", "#4f8a80"}, {"#d9f5e9", "#1c443c"}, {"#d6eee7", "#27524a"},
            {"#005947", "#a9f0d8"}, {"#148776", "#35b89f"}, {"#087667", "#0b8070"}, {"#075a51", "#0d9382"},
            {"#08765a", "#45cda4"}, {"#a86a00", "#f0b44a"}, {"#b93a2b", "#ff8f80"}, {"#a8491a", "#ffab7a"},
            {"#f6dcd8", "#4c2a27"}, {"#f8e8c8", "#4a3d1d"}, {"#d3ede2", "#1d473c"}, {"#008876", "#45cdb4"},
            {"#3d64cc", "#8fb0ff"}, {"#1f5fd0", "#5c9dff"}, {"#d02f2f", "#f06458"}, {"#7a4bb5", "#a97be8"},
            {"#2b8fc4", "#4aa8dc"}, {"#2a9d6f", "#3fbd8a"}, {"#d99000", "#e0a030"}, {"#dd5a1a", "#f27a3c"},
            {"#c4161c", "#ff5f5c"}};
        return dark() ? partner.value(light, light) : light;
    }
};

// Draw a chevron even when the desktop style has no drop-down icon.
class ProgramField : public QComboBox {
    void paintEvent(QPaintEvent *event) override {
        QComboBox::paintEvent(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(Theme::color("#57706f"), 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        int x = width() - 18, y = height() / 2;
        p.drawPolyline(QPolygon{{x - 4, y - 2}, {x, y + 2}, {x + 4, y - 2}});
    }
};
} // namespace q6
