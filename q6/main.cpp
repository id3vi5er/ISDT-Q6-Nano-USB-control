#include "link.h"
#include <QtWidgets>
#include "program.h"
#include <cmath>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace q6;
static QString volts(int mv) { return QString::number(mv / 1000., 'f', 3); }
static QString clockText(quint32 s) {
    return QString("%1:%2:%3")
        .arg(s / 3600, 2, 10, QChar('0'))
        .arg(s / 60 % 60, 2, 10, QChar('0'))
        .arg(s % 60, 2, 10, QChar('0'));
}
struct Sample {
    QDateTime at;
    Reading data;
    bool snapshot;
};

class Plot : public QWidget {
  public:
    QVector<Sample> samples;
    int channel = 0;
    Plot() {
        setMinimumSize(310, 158);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    void paintEvent(QPaintEvent *) override {
        auto samples = this->samples;
        if (channel) // readings without a current must not show up as zero
            samples.removeIf([](const Sample &s) { return !s.data.hasCurrent; });
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QRectF area(56, 15, width() - 72, height() - 45);
        QFont font("Roboto");
        font.setPixelSize(12);
        p.setFont(font);
        auto val = [this](const Reading &r) { return (channel ? r.current : r.pack) / 1000.; };
        double hi = 0, lo = 0;
        qint64 end = samples.empty() ? 0 : samples.last().at.toMSecsSinceEpoch();
        if (!samples.empty()) {
            lo = hi = val(samples.last().data);
            for (auto it = samples.crbegin();
                 it != samples.crend() && it->at.toMSecsSinceEpoch() >= end - 120000; ++it) {
                double y = val(it->data);
                lo = qMin(lo, y);
                hi = qMax(hi, y);
            }
        }
        double pad = qMax(.05, (hi - lo) * .15);
        hi = std::ceil((hi + pad) * 100) / 100;
        lo = std::floor((lo - pad) * 100) / 100;
        if (!channel)
            lo = qMax(0., lo);
        for (int i = 0; i < 5; i++) {
            double y = area.top() + i * area.height() / 4.;
            p.setPen(Theme::color("#dde7e6"));
            p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
            p.setPen(Theme::color("#627877"));
            if (!samples.empty())
                p.drawText(QRectF(0, y - 9, 48, 18), Qt::AlignVCenter | Qt::AlignRight,
                           QString::number(hi - i * (hi - lo) / 4., 'f', hi - lo < .25 ? 3 : 2));
            p.drawText(QRectF(area.left() + i * area.width() / 4. - 22, area.bottom() + 6, 44, 18),
                       Qt::AlignCenter, i == 4 ? "0 s" : QString("−%1 s").arg(120 - 30 * i));
        }
        if (samples.empty()) {
            p.setPen(Theme::color("#567371"));
            p.drawText(area, Qt::AlignCenter, "Waiting for USB readings");
            return;
        }
        QPainterPath path;
        // The Q6nano gives its current only every few seconds. Do not take that for a gap.
        const int gap = channel && samples.last().data.older ? 7500 : 3500;
        for (int i = qMax(0, int(samples.size()) - 260); i < samples.size(); i++) {
            const auto &s = samples[i];
            qint64 age = end - s.at.toMSecsSinceEpoch();
            if (age > 120000)
                continue;
            QPointF pt(area.right() - age / 120000. * area.width(),
                       area.bottom() - (val(s.data) - lo) / (hi - lo) * area.height());
            if (!path.elementCount() || samples[i - 1].at.msecsTo(s.at) > gap)
                path.moveTo(pt);
            else
                path.lineTo(pt);
        }
        QColor ink(Theme::color(channel ? "#3d64cc" : "#008876"));
        p.setPen(QPen(ink, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
        p.setBrush(ink);
        p.drawEllipse(path.currentPosition(), 3.5, 3.5);
    }
};

static QLabel *label(QString text, QString role = "") {
    auto l = new QLabel(text);
    l->setObjectName(role);
    l->setTextFormat(Qt::PlainText);
    return l;
}
static QVBoxLayout *card(QBoxLayout *parent, int stretch = 1) {
    auto frame = new QFrame;
    frame->setObjectName("card");
    auto box = new QVBoxLayout(frame);
    box->setContentsMargins(19, 16, 19, 16);
    box->setSpacing(8);
    parent->addWidget(frame, stretch);
    return box;
}
static QPushButton *button(QString title, QString role = "") {
    auto b = new QPushButton(title);
    b->setObjectName(role);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}
static Bytes demoReply(Op op, int tick) {
    Bytes p;
    auto put = [&](int i, quint16 v) { qToLittleEndian(v, p.data() + i); };
    int mv = 15700 + tick % 240 + qRound(12 * std::sin(tick / 5.));
    switch (op) {
    case Op::Link:
        return hex("0191ee01");
    case Op::Model:
        return hex("e1") + Bytes("Q6nanoB\0", 8) + Bytes(8, 0) + hex("0102000b") + Bytes("Q6nanoB\0", 8) +
               Bytes(2, 0);
    case Op::Pack:
        p = hex("df01030901").leftJustified(26, 0);
        put(8, mv);
        break;
    case Op::Task:
        p = hex("df00030901").leftJustified(26, 0);
        put(8, mv);
        put(10, 2150 + qRound(28 * std::sin(tick * .33)));
        put(22, tick + 600);
        break;
    case Op::Input:
        p = hex("07").leftJustified(12, 0);
        put(6, 19805);
        put(8, mv);
        break;
    case Op::Cells:
        p = hex("e506").leftJustified(28, 0);
        put(2, 19805);
        put(4, 2150);
        put(8, mv);
        put(10, 2150);
        for (int i = 0; i < 4; i++)
            put(14 + i * 2, mv / 4 + std::array<int, 4>{-3, 1, 6, -4}[i]);
        break;
    default:
        throw std::runtime_error("Device actions are disabled in demo mode");
    }
    return p;
}

namespace q6 {
void testTransport();
}
class Panel : public QWidget {
    friend void q6::testTransport();
    Link usb;
    QTimer poll;
    bool demo = false, cli = false, linked = false, ready = false, busy = false, paused = false,
         confirming = false;
    int tick = 0;
    static constexpr int cellEvery = 5; // seconds, Q6nano only
    int cellWait = 0;                   // polls until that model's next cell reading
    quint64 generation = 0;
    Op waiting = Op::Link;
    enum class Mode { Monitor, Snapshot, Rename, Restart } mode = Mode::Monitor;
    Reading reading;
    Bytes newName;
    QString dev;
    QLabel *status, *note, *port, *sampleCount, *snapshotAt, *spread;
    QLabel *values[5], *cells[6];
    QProgressBar *bars[6];
    QPushButton *link, *pause, *snapshot, *rename, *restart, *save;
    Plot *plot;
    QPointer<Program> programLab, controls;
    void layoutUi() {
        setWindowTitle(demo ? "Q6 Control  /  Demo" : "Q6 Control");
        resize(995, 675);
        setObjectName("window");
        const QString sheet = R"(
        QWidget {font: 14px "Roboto"; color:#193638;}
        #window {background:#f1f5f4;}
        #head {background:#122e31;}
        #title {font-size:23px;font-weight:700;color:white;}
        #subtitle {font-size:13px;color:#accac8;}
        #tag {color:#b6eddd; font-weight:600; padding:6px;}
        #card {background:white;border:1px solid #dce5e4;border-radius:12px;}
        #section {font-weight:600;font-size:17px;}
        #muted {color:#57706f;font-size:13px;}
        #metric {font-size:30px;font-weight:600;}
        #small {font-size:15px;font-weight:600;}
        #notice {color:#375957;font-size:13px;}
        QPushButton, QComboBox {background:white;border:1px solid #c8d8d5;border-radius:7px;padding:8px 13px;font-weight:500;min-height:16px;}
        QPushButton:hover, QComboBox:hover {background:#e5f4ee;border:1px solid #80b6ac;}
        QPushButton:pressed {background:#b6e2d6;}
        QPushButton:disabled {background:#f3f6f5;color:#879896;border-color:#e3e9e7;}
        QPushButton#connect {background:#a0f3ce;border:none;color:#113e36;padding:10px 20px;font-weight:600;}
        QPushButton#connect:hover {background:#bcffde;}
        QPushButton#action:enabled {background:#087667;border:1px solid #087667;color:white;}
        QPushButton#action:hover {background:#075a51;}
        QProgressBar {background:#eaf1ef;border:none;border-radius:4px;}
        QProgressBar::chunk {background:#26a58c;border-radius:4px;}
        QComboBox {padding:5px 10px;}
        QComboBox::drop-down {width:17px;border:none;}
        QComboBox QAbstractItemView {background:white;color:#193638;selection-background-color:#d6eee7;selection-color:#193638;}
        QToolTip {background:#122e31;color:white;padding:5px;}
        QDialog, QLineEdit {background:white;color:#193638;}
        )";
        auto root = new QVBoxLayout(this);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);
        auto head = new QFrame;
        head->setObjectName("head");
        auto h = new QHBoxLayout(head);
        h->setContentsMargins(24, 18, 24, 18);
        auto logo = new QLabel;
        QPixmap pm(88, 88);
        pm.fill(Qt::transparent);
        {
            QPainter p(&pm);
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor("#a0f3ce"));
            p.drawRoundedRect(0, 0, 88, 88, 22, 22);
            p.setBrush(QColor("#122e31"));
            p.drawPolygon(QPolygon{{50, 10}, {20, 50}, {41, 50}, {36, 78}, {68, 36}, {47, 36}});
        }
        pm.setDevicePixelRatio(2);
        logo->setPixmap(pm);
        setWindowIcon(QIcon(pm));
        h->addWidget(logo);
        h->addSpacing(7);
        auto title = new QVBoxLayout;
        title->setSpacing(1);
        title->addWidget(label("Q6 Control", "title"));
        title->addWidget(port = label("", "subtitle"));
        h->addLayout(title);
        h->addStretch();
        h->addWidget(status = label("", "tag"));
        h->addSpacing(8);
        auto control = button("Control");
        control->setToolTip("Set voltage and current, start tasks and turn the output on or off over USB");
        control->setEnabled(!demo);
        h->addWidget(control);
        connect(control, &QPushButton::clicked, this, [this] {
            if (busy && (mode == Mode::Rename || mode == Mode::Restart))
                return;
            if (!controls) { // Only one window at a time can use the USB link
                if (linked)
                    stop("Monitoring is off while the control window uses the charger. Close it, then select Connect.");
                controls = new Program(false, false);
                controls->setAttribute(Qt::WA_DeleteOnClose);
                controls->offerOverview([this] { comeBack(); });
            }
            controls->showNormal();
            controls->raise();
            controls->activateWindow();
        });
        auto programs = button("Program lab");
        programs->setToolTip("Edit presets and simulate Start offline. No USB control.");
        h->addWidget(programs);
        connect(programs, &QPushButton::clicked, this, [this] {
            if (!programLab) {
                programLab = new Program(true, false);
                programLab->setAttribute(Qt::WA_DeleteOnClose);
            }
            programLab->showNormal();
            programLab->raise();
            programLab->activateWindow();
        });
        auto where = button("Connection…");
        where->setToolTip("USB cable or Wi-Fi bridge");
        where->setEnabled(!demo);
        h->addWidget(where);
        connect(where, &QPushButton::clicked, this, [this] {
            if (controls) {
                note->setText("Close the control window first.");
                return;
            }
            if (busy && (mode == Mode::Rename || mode == Mode::Restart))
                return;
            if (!Link::choose(this))
                return;
            if (linked)
                stop({});
            updateUi();
            note->setText("Now set to " + Link::name() + ". Select Connect.");
        });
        auto look = button("");
        h->addWidget(look);
        connect(look, &QPushButton::clicked, this, [] { Theme::toggle(); });
        Theme::follow(this, [this, look, sheet] {
            setStyleSheet(Theme::css(sheet));
            look->setText(Theme::other());
        });
        h->addWidget(link = button("Connect", "connect"));
        root->addWidget(head);
        auto body = new QVBoxLayout;
        body->setContentsMargins(22, 18, 22, 15);
        body->setSpacing(14);
        root->addLayout(body, 1);
        auto row = new QHBoxLayout;
        row->setSpacing(13);
        body->addLayout(row);
        QStringList names = {"Output voltage", "Signed current", "Output power", "Input voltage", "Task time"};
        for (int i = 0; i < 5; i++) {
            auto box = card(row);
            box->addWidget(label(names[i], "muted"));
            box->addWidget(values[i] = label("—", "metric"));
        }
        auto mid = new QHBoxLayout;
        mid->setSpacing(14);
        body->addLayout(mid, 1);
        auto c = card(mid, 58);
        auto toolbar = new QHBoxLayout;
        toolbar->addWidget(label("Live readings", "section"));
        toolbar->addStretch();
        auto channel = new QComboBox;
        channel->addItems({"Voltage (V)", "Current (A)"});
        toolbar->addWidget(channel);
        toolbar->addWidget(pause = button("Pause"));
        c->addLayout(toolbar);
        c->addWidget(plot = new Plot, 1);
        connect(channel, &QComboBox::currentIndexChanged, this, [this](int n) {
            plot->channel = n;
            plot->update();
        });
        auto row2 = new QHBoxLayout;
        row2->addWidget(sampleCount = label("No samples", "muted"));
        row2->addStretch();
        row2->addWidget(save = button("Export CSV"));
        c->addLayout(row2);
        auto b = card(mid, 42);
        auto top = new QHBoxLayout;
        top->addWidget(label("Cell snapshot", "section"));
        top->addStretch();
        top->addWidget(snapshot = button("Read cells", "action"));
        snapshot->setToolTip("Read the six balance channels now.");
        b->addLayout(top);
        for (int i = 0; i < 6; i++) {
            auto line = new QHBoxLayout;
            line->addWidget(label(QString("C%1").arg(i + 1), "muted"));
            line->addSpacing(6);
            bars[i] = new QProgressBar;
            bars[i]->setRange(0, 5000);
            bars[i]->setTextVisible(false);
            bars[i]->setFixedHeight(8);
            line->addWidget(bars[i], 1);
            cells[i] = label("—", "small");
            cells[i]->setFixedWidth(76);
            cells[i]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            line->addWidget(cells[i]);
            b->addLayout(line, 1);
        }
        b->addWidget(spread = label("Cell spread  —", "small"));
        b->addWidget(snapshotAt = label("", "muted"));
        auto settings = new QHBoxLayout;
        body->addLayout(settings);
        auto controls = card(settings);
        auto line = new QHBoxLayout;
        auto txt = new QVBoxLayout;
        txt->addWidget(label("Device controls", "section"));
        auto tip = label("Disconnect the battery and load first. Both actions restart the charger.", "muted");
        tip->setWordWrap(true);
        txt->addWidget(tip);
        line->addLayout(txt, 1);
        line->addWidget(rename = button("Rename…"));
        line->addWidget(restart = button("Restart…"));
        controls->addLayout(line);
        body->addWidget(note = label("", "notice"));
        note->setWordWrap(true);
        note->setMinimumHeight(32);
        connect(link, &QPushButton::clicked, this, [this] {
            if (linked)
                stop("Disconnected. Charging tasks remain under front-panel control.");
            else if (plot->samples.empty() ||
                     QMessageBox::question(
                         this, "Start new session",
                         "Connecting starts a new graph and clears the previous session. Continue?",
                         QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
                start();
        });
        connect(pause, &QPushButton::clicked, this, [this] {
            paused = !paused;
            updateUi();
            if (!paused)
                begin(Mode::Monitor);
        });
        connect(snapshot, &QPushButton::clicked, this, [this] { begin(Mode::Snapshot); });
        connect(restart, &QPushButton::clicked, this, [this] { action(Mode::Restart); });
        connect(rename, &QPushButton::clicked, this, [this] { action(Mode::Rename); });
        connect(save, &QPushButton::clicked, this, [this] {
            auto path = QFileDialog::getSaveFileName(this, "Export readings",
                                                     demo ? "q6-demo.csv" : "q6-session.csv", "CSV (*.csv)");
            if (!path.isEmpty())
                exportData(path);
        });
    }
    void updateUi() {
        bool can = linked && ready && !busy && !confirming;
        link->setText(linked ? "Disconnect" : "Connect");
        link->setEnabled(!confirming && !(busy && (mode == Mode::Rename || mode == Mode::Restart)));
        status->setText((demo ? QString("DEMO   •   ") : QString()) + (!linked  ? "Offline"
                                                                       : !ready ? "Connecting…"
                                                                       : paused ? "Paused"
                                                                                : "●   Connected"));
        port->setText(QString("ISDT Q6 Nano%1    /    ").arg(ready && reading.older ? "" : " B") +
                      (ready ? QString("v%1    /    ").arg(reading.version()) + dev : demo ? "Simulated USB" : Link::name()));
        pause->setText(paused ? "Resume" : "Pause");
        pause->setEnabled(can);
        snapshot->setEnabled(can);
        save->setEnabled(!plot->samples.empty() && !confirming);
        rename->setEnabled(can && !demo && !reading.older);
        restart->setEnabled(can && !demo && !reading.older);
        sampleCount->setText(QString("%1 samples   ·   2 min view").arg(plot->samples.size()));
    }
    void clearValues() {
        for (auto v : values)
            v->setText("—");
        for (int i = 0; i < 6; i++) {
            cells[i]->setText("—");
            bars[i]->setValue(0);
        }
        snapshotAt->setText("No cell reading yet");
        spread->setText("Cell spread  —");
    }
    void record(bool snap, QDateTime now) {
        values[0]->setText(volts(reading.pack) + " V");
        if (reading.hasCurrent) { // otherwise the last current stays until the next one arrives
            values[1]->setText(volts(reading.current) + " A");
            values[2]->setText(
                QString::number(std::abs(reading.pack * double(reading.current)) / 1e6, 'f', 2) + " W");
        }
        values[3]->setText(volts(reading.input) + " V");
        values[4]->setText(reading.older ? "—" : clockText(reading.elapsed));
        if (snap) {
            int mn = 65536, mx = 0, count = 0;
            for (int i = 0; i < 6; i++) {
                int v = reading.cells[i];
                if (v) {
                    mn = qMin(v, mn);
                    mx = qMax(v, mx);
                    count++;
                }
                cells[i]->setText(v ? volts(v) + " V" : "—");
                bars[i]->setValue(qMin(v, 5000));
            }
            spread->setText("Cell spread  " + (count > 1 ? QString::number(mx - mn) + " mV" : "—"));
            snapshotAt->setText("Read at " + now.toString("HH:mm:ss") + "   ·   " + QString::number(count) +
                                " active taps");
        }
        if (plot->samples.size() >= 86400)
            plot->samples.removeFirst();
        plot->samples.append({now, reading, snap});
        plot->update();
    }
    void exportData(QString path) {
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly)) {
            note->setText(f.errorString());
            return;
        }
        QTextStream out(&f);
        out << "timestamp,source,output_mV,current_mA,power_W,task_seconds,input_mV,C1_mV,C2_mV,C3_mV,C4_mV,"
               "C5_mV,C6_mV\n";
        for (const auto &s : plot->samples) {
            const auto &r = s.data;
            out << s.at.toUTC().toString(Qt::ISODateWithMs) << ',' << (demo ? "demo" : "usb") << ',' << r.pack
                << ',' << (r.hasCurrent ? QString::number(r.current) : QString()) << ','
                << (r.hasCurrent ? QString::number(std::abs(r.pack * double(r.current)) / 1e6, 'f', 4) : QString())
                << ',' << (r.older ? QString() : QString::number(r.elapsed)) << ',' << r.input;
            if (s.snapshot)
                for (auto v : r.cells)
                    out << ',' << v;
            else
                out << ",,,,,,";
            out << '\n';
        }
        out.flush();
        if (out.status() != QTextStream::Ok || !f.commit())
            note->setText("Could not save CSV. " + f.errorString());
        else
            note->setText("Saved " + path);
    }
    void stop(QString reason, int code = 1) {
        ++generation;
        poll.stop();
        usb.close();
        linked = ready = busy = paused = false;
        clearValues();
        updateUi();
        note->setText(reason);
        if (cli) {
            std::cerr << reason.toStdString() << "\n";
            QCoreApplication::exit(code);
        }
    }
    void send(Op op) {
        waiting = op;
        try {
            auto report = frame(request(op, newName));
            if (demo) {
                QTimer::singleShot(12, this, [this, op, g = generation] {
                    if (linked && g == generation)
                        receive(frame(demoReply(op, tick), true));
                });
            } else
                usb.send(report);
        } catch (const std::exception &e) {
            stop(e.what());
        }
    }
    void begin(Mode m) {
        if (!linked || !ready || busy || confirming)
            return;
        if (reading.older && m != Mode::Monitor && m != Mode::Snapshot)
            return; // read-only on this model
        if (reading.older && (m == Mode::Snapshot || --cellWait <= 0)) {
            m = Mode::Snapshot; // this reply holds the voltages as well
            cellWait = cellEvery;
        }
        busy = true;
        mode = m;
        const bool older = reading.older;
        reading = {};
        reading.older = older;
        ++tick;
        updateUi();
        if (older)
            send(m == Mode::Monitor ? Op::Input : Op::Cells);
        else
            send(Op::Task);
    }
    void receive(const Bytes &packet) {
        try {
            auto p = decode(packet);
            parse(waiting, p, reading);
            switch (waiting) {
            case Op::Link:
                send(Op::Model);
                return;
            case Op::Model:
                ready = true;
                busy = false;
                cellWait = 2; // voltages first, then the cells
                note->setText(demo ? "Simulated data only. USB is disabled."
                              : reading.older
                                  ? QString("Q6nano: current and cells refresh every %1 seconds. Control needs the "
                                            "modified firmware for this model.")
                                        .arg(cellEvery)
                                   : "Set charging tasks on the charger. Pause stops polling only. Verify "
                                     "readings on the charger.");
                if (!cli)
                    poll.start(1000);
                begin(demo ? Mode::Snapshot : Mode::Monitor);
                return;
            case Op::Task:
                send(Op::Pack);
                return;
            case Op::Pack:
                send(mode == Mode::Monitor ? Op::Input : Op::Cells);
                return;
            case Op::Input:
                break;
            case Op::Cells:
                if (mode == Mode::Restart || mode == Mode::Rename) {
                    if (reading.isolated()) {
                        send(mode == Mode::Restart ? Op::Restart : Op::Rename);
                        return;
                    }
                    note->setText("Action blocked. Output, current or cell readings indicate a connected "
                                  "pack or load.");
                }
                break;
            case Op::Rename:
                stop("Rename acknowledged. Reconnect after restart. The USB model ID stays Q6nanoB.", 0);
                return;
            case Op::Restart:
                stop("Restart acknowledged. Reconnect after the charger boots.", 0);
                return;
            }
            record(mode != Mode::Monitor, QDateTime::currentDateTime());
            busy = false;
            updateUi();
            if (cli) {
                std::cout << reading.model() << " " << reading.version() << "   " << reading.pack << " mV   ";
                if (!reading.older)
                    std::cout << reading.current << " mA   " << reading.elapsed << " s   ";
                std::cout << "input " << reading.input << " mV\n";
                usb.close();
                QCoreApplication::exit(0);
            }
        } catch (const std::exception &e) {
            stop(QString("USB check failed. ") + e.what());
        }
    }
    void action(Mode m) {
        if (demo || !ready || busy || confirming || reading.older)
            return;
        confirming = true;
        updateUi();
        auto g = generation;
        auto confirm = [&] {
            QString prompt = "Restart the charger?";
            if (m == Mode::Rename) {
                bool ok = false;
                auto s =
                    QInputDialog::getText(this, "Rename charger", "New name (1–8 letters, digits or hyphens)",
                                          QLineEdit::Normal, {}, &ok);
                if (!ok || !linked)
                    return false;
                newName = s.toUtf8();
                if (!validName(newName)) {
                    note->setText("Invalid name. Use 1–8 ASCII letters, digits or hyphens. RST and CUR "
                                  "prefixes are reserved.");
                    return false;
                }
                prompt = "Save the name “" + s + "” and restart the charger?";
            }
            return QMessageBox::warning(this, "Confirm device action",
                                        prompt + "\n\nStop any task on the charger and disconnect the "
                                                 "battery, balance cable and load first. Confirm only when "
                                                 "the output is idle.",
                                        QMessageBox::Ok | QMessageBox::Cancel,
                                        QMessageBox::Cancel) == QMessageBox::Ok;
        };
        bool ok = confirm();
        confirming = false;
        updateUi();
        if (ok && generation == g)
            begin(m);
    }

  public:
    Panel(bool simulate, bool check) : demo(simulate), cli(check) {
        layoutUi();
        clearValues();
        updateUi();
        usb.reply = [this](Bytes p) { receive(p); };
        usb.fail = [this](QString why) {
            if (waiting == Op::Rename || waiting == Op::Restart)
                why += " Device action unconfirmed. Verify on the charger before retrying.";
            stop(why);
        };
        connect(&poll, &QTimer::timeout, this, [this] {
            if (!paused)
                begin(Mode::Monitor);
        });
    }
    // From the control window, which has just closed its connection
    void comeBack() {
        showNormal();
        raise();
        activateWindow();
        QTimer::singleShot(300, this, [this] { start(); });
    }
    void start() {
        if (linked)
            return;
        try {
            dev = demo ? "Simulated USB" : usb.open();
            plot->samples.clear();
            plot->update();
            clearValues();
            newName.clear();
            if (demo)
                for (tick = 0; tick < 120; ++tick) {
                    parse(Op::Pack, demoReply(Op::Pack, tick), reading);
                    parse(Op::Task, demoReply(Op::Task, tick), reading);
                    parse(Op::Input, demoReply(Op::Input, tick), reading);
                    record(false, QDateTime::currentDateTime().addSecs(tick - 120));
                }
            linked = busy = true;
            ready = paused = false;
            mode = Mode::Monitor;
            note->setText("Checking charger identity…");
            updateUi();
            send(Op::Link);
        } catch (const std::exception &e) {
            stop(e.what());
        }
    }
    bool testDemo() {
        if (!ready || busy || plot->samples.size() < 121 || restart->isEnabled() || rename->isEnabled())
            return false;
        pause->click();
        if (!paused)
            return false;
        QTemporaryDir tmp;
        if (!tmp.isValid())
            return false;
        auto path = tmp.filePath("data.csv");
        exportData(path);
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly) || !f.readAll().contains(",demo,"))
            return false;
        link->click();
        return !linked && !snapshot->isEnabled() && values[0]->text() == "—";
    }
};
#include "transport_test.h"
static void historyTest() {
    auto expect = [](bool ok) { require(ok, "History test failed"); };
    History h;
    h.resize(480, 400);
    for (int c = 0; c < History::Channels; c++)
        h.show(c, c == History::Voltage);
    expect(!h.range(History::Voltage));
    h.grab(); // nothing to draw yet
    // 26 hours, once a second: 12 V with one dip of a single reading three hours before the end
    const qint64 end = 26 * 3600000LL, dip = end - 3 * 3600000LL;
    for (qint64 t = 0; t <= end; t += 1000)
        h.add({t, t == dip ? 7000 : 12000 + int(t / 1000 % 3), -1500, {}, t > end - 600000 ? 3 : -1});
    expect(h.size() >= 86400 && h.size() <= 86400 + 601); // older readings are gone
    const std::pair flat{12., 12.002}, dipped{7., 12.002};
    for (int i = 0; i < int(std::size(History::spans)); i++) {
        h.setSpan(i);
        expect(h.range(History::Voltage) == (History::spans[i].seconds >= 3 * 3600 ? dipped : flat));
        // Even in the widest view the dip must reach the lower part of the plot
        if (History::spans[i].seconds >= 3 * 3600) {
            auto image = h.grab().toImage();
            bool low = false;
            const double scale = image.width() / 480.;
            for (int px = int(60 * scale); px < int(440 * scale); px++) {
                auto c = image.pixelColor(px, int(185 * scale)); // 12 V are at 75, 7 V at 196
                low |= c.red() < 90 && c.blue() > 170;
            }
            expect(low);
        }
    }
    expect(h.range(History::Current) == std::pair{-1.5, -1.5} && h.range(History::Power)->first == 10.5);
    expect(!h.range(History::Temperature)); // none reported
    expect(History::heat(10) == History::heat(20) && History::heat(90) == History::heat(60) && History::heat(25) != History::heat(55));
    for (int c = 0; c < History::Channels; c++)
        h.show(c, true);
    h.grab();
    int chosen = -1;
    h.zoomed = [&](int i) { chosen = i; };
    auto wheel = [&](int delta) {
        QWheelEvent e({200, 200}, {200, 200}, {}, {0, delta}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(&h, &e);
        return chosen;
    };
    const int last = int(std::size(History::spans)) - 1;
    expect(wheel(120) == last - 1 && wheel(60) == last - 1 && wheel(60) == last - 2 && wheel(-120) == last - 1);
    expect(wheel(120 * 50) == 0 && wheel(-120 * 50) == last);
    // Dragging to the right shows earlier readings and stays there, although new ones arrive
    auto press = [&](QEvent::Type type, QPointF at) {
        const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
        QMouseEvent e(type, at, at, button, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&h, &e);
    };
    auto dragTo = [&](double from, double to) {
        press(QEvent::MouseButtonPress, {from, 200});
        press(QEvent::MouseMove, {to, 200});
        press(QEvent::MouseButtonRelease, {to, 200});
    };
    for (int c = 0; c < History::Channels; c++)
        h.show(c, c == History::Voltage);
    h.setSpan(4); // 1 hour on 422 pixels
    dragTo(200, 201);
    expect(h.live() && h.end() == end);
    dragTo(100, 311);
    const qint64 moved = h.end();
    expect(!h.live() && qAbs(moved - (end - 1800000)) < 10000);
    h.add({end + 1000, 12000, -1500, {}, 3});
    expect(h.end() == moved);
    for (int i = 0; i < 5; i++)
        dragTo(60, 460);
    expect(h.end() < dip && h.end() + 3600000 > end - 5 * 3600000LL && h.range(History::Voltage) == flat);
    h.moveTo(dip + 1000);
    expect(h.range(History::Voltage) == dipped);
    h.grab();
    wheel(120); // the time under the mouse stays: 200 is 266 of 422 pixels from the right edge
    expect(qAbs((dip + 1000 - h.end()) - 1800000 * 266 / 422) < 10000);
    h.moveTo(0);
    expect(!h.live() && h.end() > 0 && h.end() < end - 23 * 3600000LL); // the oldest reading is in the middle
    press(QEvent::MouseButtonPress, {440, 10}); // Back to now
    expect(h.live() && h.end() == end + 1000);
    h.moveTo(dip);
    dragTo(460, -1000000);
    expect(h.live());
    // The voltage goes from zero to half a volt above the highest one
    for (double v : {0., .7, 4.2, 4.755, 12.6, 25.2, 30.})
        for (int lines : {3, 5, 12}) {
            const auto [s, count] = History::voltageScale(v, lines);
            const double top = count * s.step;
            expect(s.lo == 0 && top >= v + .5 - 1e-6 && top < v + .6 && count <= lines + 1e-6 && count > 1);
        }
}
// The order of the steps and the sums, with made-up readings of a battery that gives 1 A for exactly one hour
// Discharges of made-up batteries whose curves are not among those of the estimate
static void remainingTest() {
    auto expect = [](bool ok, QString what) { require(ok, qUtf8Printable("Remaining time: " + what)); };
    const std::vector<double> level{0, .08, .2, .45, .7, .9, 1};
    struct Cell {
        std::vector<double> mv;
        double capacity, resistance, start; // mAh, mΩ, 0 to 1
        int cells, label, ma;
        double limit; // allowed error as part of the whole time
    };
    for (const Cell &c : {Cell{{2950, 3350, 3580, 3700, 3890, 4060, 4195}, 2400, 90, 1, 1, 3000, 1000, .1},
                          Cell{{3050, 3540, 3660, 3790, 3930, 4080, 4200}, 1450, 45, 1, 3, 2200, 1000, .3}, // worn and unusual, the kind that it gets wrong
                          Cell{{2900, 3300, 3490, 3640, 3850, 4055, 4190}, 2900, 240, 1, 1, 3000, 500, .1},
                          Cell{{3000, 3400, 3600, 3730, 3900, 4070, 4200}, 2000, 70, .95, 2, 0, 1000, .1}}) {
        auto rested = [&](double s) {
            size_t i = 1;
            while (i + 1 < level.size() && s > level[i])
                i++;
            return c.mv[i - 1] + (c.mv[i] - c.mv[i - 1]) * (s - level[i - 1]) / (level[i] - level[i - 1]);
        };
        Remaining r;
        r.begin({1, 1, c.cells, 3300, c.ma}, qRound(rested(c.start) * c.cells), c.label);
        std::vector<std::pair<qint64, std::optional<qint64>>> said;
        bool stored = false;
        qint64 at = 0;
        double drawn = 0;
        for (;; at += 5000, drawn += c.ma * 5 / 3600.) {
            const double mv = rested(c.start - drawn / c.capacity) - c.ma * c.resistance / 1000;
            if (mv <= 3300)
                break;
            if (!stored && drawn > c.capacity / 2) { // through the file of the app
                stored = true;
                r = Remaining::load(QJsonDocument::fromJson(QJsonDocument(r.save()).toJson()).object());
            }
            r.add(at, drawn, -c.ma, qRound(mv * c.cells));
            said.push_back({at, r.time(at)});
        }
        expect(!said[10].second, "said something right after the start.");
        for (double part : {.5, .7, .9, .98}) {
            const auto &[when, left] = said[size_t(said.size() * part)];
            expect(left.has_value() || part < .6, QString("nothing at %1.").arg(part));
            expect(!left || qAbs(double(*left - (at - when))) < c.limit * at,
                   QString("%1 instead of %2 s at %3.").arg(left.value_or(0) / 1000).arg((at - when) / 1000).arg(part));
        }
    }
    Remaining r;
    for (const Plan &p : {Plan{0, 1, 1, 4200, 1000}, Plan{1, 5, 1, 1000, 500}, Plan{1, 3, 1, 3000, 500}}) {
        r.begin(p, 4100);
        expect(!r.possible(), "estimates something it cannot know.");
    }
    expect(Remaining::describe(95 * 60000) == "about 1:35 h left" && Remaining::describe(47 * 60000) == "about 45 min left" &&
               Remaining::describe(59 * 60000) == "about 1:00 h left" && Remaining::describe(8 * 60000) == "about 8 min left" &&
               Remaining::describe(10000) == "almost done", "wrong words.");
}
static void batteryLogicTest() {
    auto expect = [](bool ok, int line) {
        require(ok, qUtf8Printable(QString("Battery test logic failed in line %1").arg(line)));
    };
    const BatteryTest::Setup setup{"", 1250, {0, 1, 2, 4200, 1000}, {1, 1, 2, 3300, 1000}, {0, 1, 2, 4200, 1000}};
    BatteryTest t;
    qint64 at = 0;
    Status s;
    Reading r;
    r.temperature = 30;
    auto tick = [&](int ms = 500) { return t.tick(at += ms, s, r, true); };
    auto run = [&](const Plan &p, int seconds, int ma, int mv) {
        expect(tick() == BatteryTest::Start && t.plan() == p, __LINE__);
        expect(t.tick(at, s, r, false) == BatteryTest::Nothing, __LINE__); // the request is on its way
        s.running = 3;
        s.task = p;
        r.current = ma, r.pack = mv;
        for (int i = 0; i <= seconds * 2; i++)
            expect(tick() == BatteryTest::Nothing, __LINE__);
    };
    auto complete = [&] {
        s.running = 6;
        expect(tick() == BatteryTest::TurnOff && tick() == BatteryTest::Nothing, __LINE__);
        s.running = 0;
        expect(tick() == BatteryTest::Nothing, __LINE__);
        r.current = 0;
    };
    auto wait = [&] {
        for (int i = 0; i < 598; i++)
            expect(tick() == BatteryTest::Nothing, __LINE__);
    };
    t.begin(setup, 0);
    run(setup.charge, 1800, 1000, 8000);
    complete();
    expect(t.step() == BatteryTest::RestFull && qAbs(t.charged.charge - 500) < .5 && qAbs(t.charged.energy - 4000) < 4, __LINE__);
    r.pack = 8350;
    wait();
    expect(tick() == BatteryTest::Nothing, __LINE__);
    r.cells = {4110, 4090};
    run(setup.discharge, 3600, -1000, 8200);
    r.cells = {3420, 3310};
    tick();
    complete();
    expect(t.measured() && qAbs(t.discharged.charge - 1000) < 1 && qAbs(t.percent() - 80) < .1 && t.verdict() == "Good", __LINE__);
    expect(t.resistance && qAbs(*t.resistance - 150) < .1 && t.weakest() == std::pair{1, 110}, __LINE__);
    // A gap in the readings is reported, not guessed. A stop on the charger ends the test but keeps the capacity.
    wait();
    expect(tick() == BatteryTest::Nothing, __LINE__);
    run(setup.refill, 60, 1000, 8000);
    tick(60000);
    expect(t.refilled.missed == 60000 && qAbs(t.refilled.charge - 16.7) < .3, __LINE__);
    s.running = 0;
    tick();
    expect(t.step() == BatteryTest::Failed && t.measured() && !t.efficiency(), __LINE__);
    // Closed and opened again in every step. A discharge has a constant current, so a pause in it can be filled in.
    const auto reopen = [&](int ms) {
        t = BatteryTest::load(QJsonDocument::fromJson(QJsonDocument(t.save()).toJson()).object());
        at += ms;
        expect(t.running() && t.fits(s), __LINE__);
        t.resume(at, s);
    };
    s = {}, r.cells = {};
    t.begin(setup, at);
    run(setup.charge, 60, 1000, 8000);
    reopen(60000);
    tick();
    expect(t.charged.missed == 60500 && !t.charged.bridged && qAbs(t.charged.charge - 16.7) < .3, __LINE__);
    complete();
    reopen(120000);
    r.pack = 8350;
    expect(t.setup.refill == setup.refill && t.restLeft(at) == 180000, __LINE__);
    while (t.restLeft(at) > 500)
        expect(tick() == BatteryTest::Nothing, __LINE__);
    r.cells = {4110, 4090};
    run(setup.discharge, 1800, -1000, 8200);
    reopen(1800000);
    tick();
    expect(!t.discharged.missed && t.discharged.bridged == 1800500 && qAbs(t.discharged.charge - 1000) < 1 && t.resistance, __LINE__);
    BatteryTest other = t; // the current had changed
    other.resume(at, s);
    r.current = -500;
    other.tick(at + 60000, s, r, true);
    expect(other.discharged.missed == 60000, __LINE__);
    r.current = -1000;
    Status foreign = s;
    foreign.task.cells = 3;
    expect(!t.fits(foreign) && !t.fits(Status{}), __LINE__);
    s.running = 6; // the discharge ended while the app was closed
    reopen(60000);
    expect(tick() == BatteryTest::TurnOff && t.discharged.missed == 60000, __LINE__);
    reopen(1000); // closed again before it was turned off
    expect(tick() == BatteryTest::TurnOff && t.discharged.missed == 60000, __LINE__);
    s.running = 0;
    tick();
    expect(t.measured() && t.step() == BatteryTest::RestEmpty && !BatteryTest::load({}).running(), __LINE__);
    s = {};
    t.begin(setup, at);
    expect(tick() == BatteryTest::Start, __LINE__);
    s.running = 3, s.task = setup.charge;
    const auto whole = t.save(); // a damaged file does no harm
    for (const QString &key : whole.keys())
        for (const QJsonValue &v : {QJsonValue(), QJsonValue("x"), QJsonValue(QJsonArray()), QJsonValue(-7)}) {
            auto part = whole;
            part[key] = v;
            BatteryTest::load(part);
            Remaining::load(part);
        }
    // Readings in the file, one of them too old
    Bytes file;
    const qint64 day = 86400000;
    for (const History::Sample &v : {History::Sample{5, 1, 2, 3, 0}, {day, 4200, -1000, 25, 1}, {day + 500, 30000, 5000, {}, -1}})
        History::pack(file, v);
    const auto back = History::unpack(file + "torn", day + 1000);
    expect(file.size() == 3 * History::record && back.size() == 2 && back[0].current == -1000 && back[0].temperature == 25 &&
               back[0].task == 1 && back[1].pack == 30000 && !back[1].temperature && back[1].task == -1, __LINE__);
    s = {};
    // Reasons to switch off: a lost balance lead and a cell far below the end voltage
    for (bool lead : {true, false}) {
        s = {}, r.cells = {};
        t.begin(setup, at);
        run(setup.charge, 5, 1000, 8000);
        if (lead) {
            s.noLead = true;
            expect(tick() == BatteryTest::TurnOff && t.step() == BatteryTest::Failed, __LINE__);
            continue;
        }
        complete();
        wait();
        tick();
        run(setup.discharge, 5, -1000, 8000);
        r.cells = {3500, 3000};
        expect(tick() == BatteryTest::Nothing && tick(4000) == BatteryTest::Nothing && tick(6000) == BatteryTest::TurnOff, __LINE__);
        expect(!t.measured(), __LINE__);
    }
}
// Labels against a simulated printer, which puts the label together again from what it was sent
static void labelTest() {
    auto expect = [](bool ok, int line) {
        require(ok, qUtf8Printable(QString("Label test failed in line %1").arg(line)));
    };
    struct Printer : LabelPrinter::Channel {
        int fault = 0, asked = 0, busy = 2;
        QImage paper;
        Bytes said, order;
        void wait(int) override {}
        Bytes receive(int) override { return std::exchange(said, {}); }
        void answer(int command, const Bytes &data) { said += LabelPrinter::packet(command, data); }
        void send(const Bytes &b) override {
            const int skip = b[0] == 3, command = byte(b, skip + 2);
            const Bytes d = b.mid(skip + 4, byte(b, skip + 3));
            if (command >= 0x83 && command <= 0x85) {
                const int at = byte(d, 0) << 8 | byte(d, 1), n = byte(d, command == 0x84 ? 2 : 5);
                for (int x = at; x < at + n; x++)
                    for (int i = 0; i < 96; i++) {
                        bool on = command == 0x85 && byte(d, 6 + i / 8) & 0x80 >> i % 8;
                        for (int k = 6; command == 0x83 && k < d.size(); k += 2)
                            on |= byte(d, k + 1) == i;
                        paper.setPixel(x, 95 - i, on);
                    }
                return;
            }
            order += char(command);
            switch (command) {
            case 0xc1: return answer(0xc2, hex("03"));
            case 0xa5: return answer(0xb5, Bytes(11, 0) + hex("0301"));
            case 0xdc: return answer(0xd9, hex("0f1a024a0000010000"));
            case 0x1a: // a transparent roll of 14 × 30 mm, as read
                return answer(0x1b, hex("881dfe31851410800d3639373238343237343337323510504330484332333332333030333930380" "0fc001805"));
            case 0x01:
            case 0xf3: return answer(command + 1, Bytes(1, busy-- <= 0)); // busy at first
            case 0x13:
                paper = QImage(byte(d, 0) << 8 | byte(d, 1), byte(d, 3), QImage::Format_Mono);
                paper.setColorTable({qRgb(255, 255, 255), qRgb(0, 0, 0)});
                paper.fill(1); // what is never sent stays black
                return answer(0x14, hex("01"));
            case 0xa3:
                if (fault)
                    return answer(0xdb, Bytes(1, char(fault)));
                return answer(0xb3, Bytes(1, 0) + char(asked++ > 1) + hex("6464"));
            case 0x23: return answer(0x33, Bytes(1, d == hex("05")));
            default: return answer(command + (command == 0xe3 ? 1 : 16), hex("01"));
            }
        }
    };
    expect(LabelPrinter::packet(0x13, hex("00f00060")) == hex("5555130400f0006087aaaa") && LabelPrinter::packet(0xc1) == hex("035555c10101c1aaaa"), __LINE__);
    QTemporaryDir dir;
    QFile list(dir.filePath("t.csv"));
    expect(list.open(QIODevice::WriteOnly), __LINE__);
    list.write("date,name,type,cells,nominal_mAh,measured_mAh,measured_Wh,percent,discharge_mA,end_mV_per_cell,resistance_mOhm,cell_spread_mV,missed_s,note,measurements\n"
               "2026-12-29T10:26:18,\"\",\"LiPo\",1,4000,2518,9.10,62.9,1000,3300,240,,0,\"\",\"a.csv\"\n"
               "2026-12-30T10:00:00,\"a \"\"b\"\", c\",\"NiMH/Cd\",16,30000,30100,580.4,100.3,1000,900,,,0,\"\",\"b.csv\"\nbroken,line\n");
    list.close();
    const auto all = Tested::read(list.fileName());
    expect(all.size() == 2 && all[0].name == "a \"b\", c" && !all[0].resistance && all[0].percent() > 100, __LINE__);
    expect(all[1].charge == 2518 && all[1].resistance == 240 && all[1].battery == "LiPo" && qRound(all[1].percent()) == 63, __LINE__);
    for (const Tested &t : all)
        for (int mm : {30, 40}) {
            const QImage label = Label::draw(t, mm);
            expect(label.size() == QSize(mm * 8, 96), __LINE__);
            for (int y = 0; y < 96; y++) // nothing runs off the label
                expect(!label.pixelIndex(mm * 8 - 5, y) && !label.pixelIndex(5, y), __LINE__);
            Printer p;
            LabelPrinter(p).print(label);
            expect(p.paper == label && p.order.startsWith(hex("c1a5dc1a23210101")) && p.order.endsWith(char(0xf3)), __LINE__);
        }
    Printer p;
    p.fault = 2;
    try {
        LabelPrinter(p).print(Label::draw(all[1], 30));
        expect(false, __LINE__);
    } catch (const std::runtime_error &e) {
        expect(QString(e.what()) == "The printer has no labels." && p.order.endsWith(char(0xf3)), __LINE__);
    }
}
// The Wi-Fi link against a small server that plays the bridge
static void linkTest() {
    auto expect = [](bool ok, const char *why) { require(ok, why); };
    for (auto h : {"q6-bridge.local", "192.168.1.5", "bridge:4000", ""})
        expect(Link::validHost(h), "Bridge address refused");
    for (auto h : {"http://bridge", "a b", "-x", "bridge:", "bridge/"})
        expect(!Link::validHost(h), "Bad bridge address accepted");
    QTcpServer server;
    expect(server.listen(QHostAddress::LocalHost), "No test server");
    Link::useOnce("127.0.0.1:" + QString::number(server.serverPort()));
    auto notice = [](const char *t) { return (Bytes(1, 0) + "Q6BRIDGE1 " + t).leftJustified(64, 0); };
    auto wait = [](auto done) {
        QElapsedTimer t;
        t.start();
        while (!done() && t.elapsed() < 3000)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        return done();
    };
    const Bytes question = frame(request(Op::Link)), answer = frame(hex("0190ee01"), true);
    struct Case {
        Bytes hello, after; // after: sent once the question has arrived
        bool hangup;
        const char *reason; // empty: works
    };
    const Case cases[] = {{notice("OK"), answer, false, ""},
                          {notice("OK"), notice("LOST"), true, "lost the charger"},
                          {notice("OK"), {}, true, "closed the connection"},
                          {notice("NOCHARGER"), {}, true, "no charger"},
                          {notice("FULL"), {}, true, "Too many"},
                          {Bytes("HTTP/1.1 400").leftJustified(64, ' '), {}, false, "not a Q6 bridge"}};
    for (const auto &c : cases) {
        Link link;
        QString why;
        Bytes got;
        int failures = 0;
        link.fail = [&](QString s) { why = s, ++failures; };
        link.reply = [&](Bytes p) { got = p; };
        link.open();
        link.send(question); // at once, as the windows do
        expect(wait([&] { return server.hasPendingConnections(); }), "Bridge link did not connect");
        std::unique_ptr<QTcpSocket> peer(server.nextPendingConnection());
        peer->write(c.hello.left(10)); // in pieces
        peer->flush();
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        peer->write(c.hello.mid(10));
        if (c.hello == notice("OK")) {
            Bytes seen;
            expect(wait([&] { return (seen += peer->readAll()).size() >= 64; }) && seen == question, "Question not sent");
            peer->write(c.after);
        }
        if (c.hangup)
            peer->disconnectFromHost();
        expect(wait([&] { return !got.isEmpty() || failures; }), "Bridge link hangs");
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        if (*c.reason)
            expect(failures == 1 && got.isEmpty() && why.contains(c.reason), "Wrong message from the bridge link");
        else
            expect(!failures && got == answer, "Bridge link failed");
    }
}
static void tests() {
    auto expect = [](bool ok) { require(ok, "Self-test failed"); };
    auto rejects = [&](auto fn) {
        bool caught = false;
        try {
            fn();
        } catch (const std::runtime_error &) {
            caught = true;
        }
        expect(caught);
    };
    expect(frame(request(Op::Link)) == hex("0105aa12010013").leftJustified(64, 0));
    expect(frame(request(Op::Model)) == hex("0105aa1201e0f3").leftJustified(64, 0));
    expect(frame(request(Op::Task)) == hex("0106aa1202de00f2").leftJustified(64, 0));
    expect(frame(request(Op::Pack)) == hex("0106aa1202de01f3").leftJustified(64, 0));
    expect(frame(request(Op::Input)) == hex("0106aa120206001a").leftJustified(64, 0));
    expect(frame(request(Op::Cells)) == hex("0105aa1201e4f7").leftJustified(64, 0));
    expect(frame(request(Op::Restart)) == hex("0106aa1202fccaDa").leftJustified(64, 0));
    expect(request(Op::Rename, "Q6-B") == hex("c051362d4200000000"));
    for (auto s : {"", "C1_5000", "C2_5000", "RST123", "CurCalc", "ninechars", "a b"})
        rejects([&] { request(Op::Rename, s); });
    // 21 + 04 + 01 + 91 + ee + 01 = a6 modulo 256.
    auto data = hex("020aaa21040191ee01a6").leftJustified(64, 0);
    expect(decode(data) == hex("0191ee01"));
    for (int n = 0; n < 10; n++) {
        auto bad = data;
        bad[n] = bad[n] ^ 1;
        rejects([&] { decode(bad); });
    }
    for (int i = 0; i < 256; i++) {
        Bytes a(2, char(i));
        a += char(0xaa);
        expect(decode(frame(a, true)) == a);
    }
    Reading r;
    for (Op op : {Op::Link, Op::Model, Op::Task, Op::Pack, Op::Cells})
        parse(op, decode(frame(demoReply(op, 0), true)), r);
    expect(r.current == 2150 && r.pack == 15700 && r.cells[2] == 3931 && r.input == 19805 && !r.isolated());
    parse(Op::Input, hex("070000000000d25000000000"), r); // as read from a charger
    expect(r.input == 20690 && r.pack == 15700);
    rejects([&] { parse(Op::Input, demoReply(Op::Pack, 0), r); });
    auto wrong = demoReply(Op::Model, 0);
    wrong[20] = 12;
    rejects([&] { parse(Op::Model, wrong, r); });
    auto task = demoReply(Op::Task, 0);
    qToLittleEndian<qint16>(-170, task.data() + 10);
    parse(Op::Task, task, r);
    expect(r.current == -170);
    rejects([&] { parse(Op::Pack, task, r); });
    rejects([&] { decode(data.left(9)); });
    auto idle = Reading{};
    expect(!idle.isolated());
    idle.snapshotIdle = true;
    expect(idle.isolated());
    idle.cells[5] = 3700;
    expect(!idle.isolated());
    parse(Op::Restart, hex("fd"), r);
    parse(Op::Rename, hex("c100"), r);
    // The first Q6 Nano. Handshake, identity and idle readings as read from a charger
    Reading first;
    auto id = hex("e151366e616e6f000001000001010100000101000c51366e616e6f00000000");
    rejects([&] { parse(Op::Model, id, first); });
    parse(Op::Link, hex("0190ee01"), first);
    parse(Op::Model, id, first);
    rejects([&] { parse(Op::Model, demoReply(Op::Model, 0), first); });
    parse(Op::Input, hex("070000000000911200000000"), first);
    expect(first.older && !first.hasCurrent && first.input == 4753 && first.pack == 0);
    parse(Op::Cells, hex("e50690120000000000000000000000000000000000000000" "0000"), first);
    expect(first.hasCurrent && first.input == 4752 && first.isolated());
    parse(Op::Cells, hex("e506204e660800004c3d66080000640f690f5a0f620f00000000"), first);
    expect(first.input == 20000 && first.current == 2150 && first.pack == 15692 && first.cells[3] == 3938);
    expect(!first.temperature);
    parseMeter(hex("b751360204384a543d9af7ffff20"), first);
    expect(first.input == 19000 && first.pack == 15700 && first.current == -2150 && first.temperature == 32);
    parseMeter(hex("b751360204384a543d9af7fffff9"), first);
    expect(first.temperature == -7);
    rejects([&] { parseMeter(hex("b751360203384a543d9af7ffff20"), first); });
    // Direct control requests and replies
    expect(command(Act::Status) == hex("b651360200000000000000000000"));
    expect(command(Act::Set, 170, {3, 0, 0, 12000, 1000}, true) == hex("b651360201aa03000001e803e02e"));
    expect(command(Act::Set, 1, {0, 1, 4, 4200, 1500}) == hex("b6513602010100010400dc056810"));
    expect(command(Act::Off, 9) == hex("b651360203090000000000000000"));
    expect(programTable(6) == hex("b651360246000000000000000000"));
    auto reply = hex("b751360201aa020c050e0003010" "4e803e02e01e803e02e010901000001");
    auto st = Status::parse(reply, Act::Set);
    expect(st.seq == 170 && st.result == Status::Done && st.supply() && st.dcOn && st.moving && st.noLead &&
           st.task == Plan{3, 0, 0, 12000, 1000} && st.dc == st.task && st.error().isEmpty());
    rejects([&] { Status::parse(reply, Act::Off); });
    rejects([&] { Status::parse(reply.left(28), Act::Set); });
    reply[7] = 18;
    expect(!Status::parse(reply, Act::Set).error().isEmpty());
    expect(Plan{0, 1, 4, 4205, 1500}.rounded() == Plan{0, 1, 4, 4200, 1500} && Plan{0, 1, 4, 4200, 1500}.valid() &&
           !Plan{0, 1, 4, 4210, 1500}.valid() && !Plan{3, 0, 0, 9050, 1500}.valid() && !Plan{3, 0, 0, 9000, 5100}.valid());
    const Plan nickel{0, 5, 8, 8, 1000}, high{0, 2, 1, 4200, 1000};
    expect(nickel.valid() && nickel.rounded() == nickel && nickel.goal() == "−Δ 8 mV" && !nickel.lithium() && nickel.recent());
    expect(!Plan{0, 5, 8, 16, 1000}.valid() && Plan{1, 5, 16, 900, 500}.valid() && !Plan{1, 5, 17, 900, 500}.valid());
    expect(high.valid() && high.recent() && !Plan{0, 2, 1, 4210, 1000}.valid() && !Plan{0, 2, 1, 4100, 1000}.recent());
    expect(Plan{0, 6, 2, 4450, 1000}.valid() && Plan{0, 6, 2, 4450, 1000}.lithium() && !Plan{0, 6, 7, 4450, 1000}.valid());
}
#ifdef _WIN32
// The program is built without a console. Borrow the one it was started from, unless output is redirected.
static void useConsole() {
    qputenv("QT_FORCE_STDERR_LOGGING", "1");
    qputenv("QT_QPA_FONTDIR", qgetenv("SystemRoot") + "\\Fonts"); // for the windowless modes
    if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_UNKNOWN ||
        !AttachConsole(ATTACH_PARENT_PROCESS))
        return;
    FILE *f;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
    std::cout.clear();
    std::cerr.clear();
}
#endif
int main(int argc, char **argv) {
#ifdef _WIN32
    if (argc > 1)
        useConsole();
#endif
    QStringList args;
    for (int i = 1; i < argc; i++)
        args << argv[i];
    QString bridge;
    if (int i = args.indexOf("--bridge"); i >= 0 && i + 1 < args.size()) {
        bridge = args.takeAt(i + 1);
        args.removeAt(i);
        if (bridge.isEmpty() || !Link::validHost(bridge)) {
            std::cerr << "The address of the bridge is not valid.\n";
            return 2;
        }
        Link::useOnce(bridge);
    }
    bool self = args.contains("--self-test"), check = args.contains("--check"),
         preview = args.contains("--preview");
    bool lab = args.contains("--lab") || args.contains("--lab-test"), program = args.contains("--program"),
         labTest = args.contains("--lab-test"), older = lab && args.removeAll("Q6nano") > 0;
    std::optional<Theme::Mode> look;
    if (args.removeAll("--dark"))
        look = Theme::Dark;
    if (args.removeAll("--light"))
        look = Theme::Light;
    const bool batteryTest = args.contains("--battery-test"), battery = batteryTest || args.contains("--lab-battery");
    lab |= battery;
    labTest |= batteryTest;
    bool help = args.size() == 1 && (args.first() == "-h" || args.first() == "--help");
    if (args.size() > 1 ||
        (!args.empty() && !lab && !program && !check && !self && !preview && !args.contains("--demo"))) {
        (help ? std::cout : std::cerr)
            << "Q6-Control [--lab | --lab-battery | --program | --demo | --check | --self-test | --preview] [--bridge HOST] [--dark | --light]\n"
               "  No option    Open the USB dashboard for Q6nanoB 1.2.0.11 and Q6nano 1.1.0.12\n"
               "  --lab        Edit and test programs in the offline lab. Add Q6nano for that model\n"
               "  --lab-battery  The lab for the Q6nano with a simulated battery, much faster than real time\n"
               "  --program    Set values, start tasks and switch the output over USB\n"
               "  --demo       Use simulated data without USB\n"
               "  --check      Query the charger once without changing settings\n"
               "  --self-test  Run offline tests\n"
               "  --preview    Save a simulated dashboard to q6-preview.png\n"
               "  --dark, --light  Use this look now, whatever is set\n"
               "  --bridge HOST  Use this Wi-Fi bridge now, whatever is set under Connection\n";
        return help ? 0 : 2;
    }
    if (check || self || preview || labTest)
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
#ifdef _WIN32
    QFont::insertSubstitution("Roboto", "Segoe UI"); // Windows does not ship Roboto
    app.setFont(QFont("Segoe UI", 9));
#endif
    app.setStyle("Fusion");
    app.setApplicationName("Q6 Control");
    if (!look && (self || preview || check || labTest))
        look = Theme::Light; // the same everywhere
    Theme::begin(look);
    if (lab || program) {
        std::unique_ptr<Panel> overview;
        Program panel(lab, labTest, older || battery ? "Q6nano" : "Q6nanoB", batteryTest ? 10 : battery ? 3 : 0);
        if (!lab)
            panel.offerOverview([&] {
                overview = std::make_unique<Panel>(false, false);
                overview->comeBack();
            });
        panel.show();
        return app.exec();
    }
    if (self)
        try {
            Link::useOnce(""); // whatever this user has set
            tests();
            historyTest();
            batteryLogicTest();
            remainingTest();
            labelTest();
            q6::testTransport();
            linkTest();
        } catch (const std::exception &e) {
            qCritical() << e.what();
            return 1;
        }
    Panel panel(self || preview || args.contains("--demo"), check);
    if (!check)
        panel.show();
    QTimer::singleShot(0, &panel, [&] { panel.start(); });
    if (self || preview)
        QTimer::singleShot(400, &panel, [&] {
            if (preview)
                app.exit(panel.grab().save("q6-preview.png") ? 0 : 1);
            else {
                bool ok = panel.testDemo();
                std::cout << (ok ? "Tests passed" : "Demo test failed") << "\n";
                app.exit(ok ? 0 : 1);
            }
        });
    return app.exec();
}
