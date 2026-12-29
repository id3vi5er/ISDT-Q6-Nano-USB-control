#pragma once
#include "protocol.h"
#include "theme.h"
#include <QtWidgets>
#include <atomic>
#include <deque>
#include <functional>

namespace q6 {
// One line of battery-tests.csv
struct Tested {
    QDateTime when;
    QString name, battery;
    int cells = 0, nominal = 0;
    double charge = 0, energy = 0; // mAh, Wh
    std::optional<double> resistance;

    double percent() const { return nominal ? charge * 100 / nominal : 0; }
    QString title() const {
        return QLocale::system().toString(when, QLocale::ShortFormat) + "   ·   " + (name.isEmpty() ? "" : name + "   ·   ") +
               QString("%1 %2S   ·   %3 mAh").arg(battery).arg(cells).arg(charge, 0, 'f', 0);
    }
    static QStringList fields(const QString &line) {
        QStringList all{""};
        bool quoted = false; // a doubled quote inside quotes switches off and on again
        for (int i = 0; i < line.size(); i++) {
            const QChar c = line[i];
            if (c == '"') {
                if (!quoted && i && line[i - 1] == '"')
                    all.last() += c;
                quoted = !quoted;
            } else if (c == ',' && !quoted)
                all << "";
            else
                all.last() += c;
        }
        return all;
    }
    // Newest first. Lines that make no sense are left out.
    static std::vector<Tested> read(const QString &file) {
        std::vector<Tested> all;
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            return all;
        for (const QString &line : QString::fromUtf8(f.readAll()).split('\n')) {
            const auto a = fields(line);
            if (a.size() < 11)
                continue;
            Tested t{QDateTime::fromString(a[0], Qt::ISODate), a[1], a[2], a[3].toInt(), a[4].toInt(), a[5].toDouble(), a[6].toDouble(), {}};
            if (!a[10].isEmpty())
                t.resistance = a[10].toDouble();
            if (t.when.isValid() && t.cells > 0 && t.nominal > 0 && t.charge > 0)
                all.insert(all.begin(), t);
        }
        return all;
    }
};

// A label for a label printer with 8 dots per mm and a head of 12 mm: battery with its state of health on the left,
// on the right the measured capacity, type and label capacity, resistance and date. Only black and white.
struct Label {
    static constexpr int height = 96;
    static QImage draw(const Tested &t, int mm) {
        const bool wide = mm >= 40, german = QLocale::system().language() == QLocale::German;
        const int width = mm * 8, left = wide ? 24 : 14, right = wide ? 10 : 8, symbol = 52, x = left + symbol + 12;
        QImage page(width, height, QImage::Format_RGB32);
        page.fill(Qt::white);
        QPainter p(&page);
        p.setRenderHint(QPainter::TextAntialiasing, false);
        // Battery with a bar for every 20 %
        p.setPen(QPen(Qt::black, 3, Qt::SolidLine, Qt::SquareCap, Qt::RoundJoin));
        p.drawRoundedRect(QRect(left + 1, 21, 44, 28), 4, 4);
        p.fillRect(left + 46, 29, 6, 12, Qt::black);
        for (int i = 0; i < qBound(0, qRound(t.percent() / 20), 5); i++)
            p.fillRect(left + 6 + i * 7, 26, 5, 19, Qt::black);
        const QString share = QString::number(t.percent(), 'f', 0);
        write(p, {left - 2, 84, symbol + 2}, 22, 22, {share + " %", share + "%"}, true);
        p.fillRect(x - 8, 9, 2, 76, Qt::black);
        const int room = width - right - x;
        write(p, {x, 35, room}, 38, 26, {QString("%1 mAh").arg(t.charge, 0, 'f', 0)});
        const QString type = QString("%1 %2S").arg(t.battery).arg(t.cells), rated = QString::number(t.nominal);
        write(p, {x, 61, room}, 22, 18,
              {type + (german ? " · neu " : " · new ") + rated, type + " · " + rated, t.battery.section('/', 0, 0) + QString(" %1S ").arg(t.cells) + rated});
        const QString value = t.resistance ? QString("%1 mΩ").arg(*t.resistance, 0, 'f', 0)
                                           : QString::number(t.energy, 'f', 1).replace('.', german ? ',' : '.') + " Wh";
        write(p, {x, 84, room}, 22, 18, {value + " · " + t.when.toString(german ? "dd.MM.yy" : "yyyy-MM-dd"), value + " · " + t.when.toString("MM/yy")});
        p.end();
        // The printer knows no grey
        QImage out(width, height, QImage::Format_Mono);
        out.setColorTable({qRgb(255, 255, 255), qRgb(0, 0, 0)});
        for (int y = 0; y < height; y++)
            for (int i = 0; i < width; i++)
                out.setPixel(i, y, qGray(page.pixel(i, y)) < 128);
        return out;
    }

  private:
    struct Line {
        int x, base, width;
    };
    static QFont font(int size, bool narrow) {
        static const bool has = QFontDatabase::families().contains("Arial Narrow");
        QFont f(narrow && has ? "Arial Narrow" : "Arial");
        if (narrow && !has)
            f.setStretch(82);
        f.setPixelSize(size);
        f.setBold(true);
        f.setStyleStrategy(QFont::NoAntialias);
        return f;
    }
    // The first wording that fits, in normal or narrow letters, before it gets smaller
    static void write(QPainter &p, Line at, int size, int least, const QStringList &wordings, bool centred = false) {
        QFont best = font(least, true);
        QString text = wordings.last();
        const auto fits = [&](const QFont &f, const QString &s) { return QFontMetrics(f).horizontalAdvance(s) <= at.width; };
        const auto choose = [&] {
            for (int n = size; n >= least; n--)
                for (const QString &s : wordings)
                    for (bool narrow : {false, true})
                        if (fits(font(n, narrow), s) && !(narrow && n > least + 4 && fits(font(n - 5, false), s))) {
                            best = font(n, narrow);
                            text = s;
                            return;
                        }
        };
        choose();
        p.setFont(best);
        p.setPen(Qt::black);
        p.drawText(at.x + (centred ? (at.width - QFontMetrics(best).horizontalAdvance(text)) / 2 : 0), at.base, text);
    }
};

// Niimbot D110_M (protocol 3.00 and 3.01), one label per job. Order of the commands after MultiMote/niimbluelib.
class LabelPrinter {
  public:
    struct Channel {
        virtual ~Channel() = default;
        virtual void send(const Bytes &) = 0;
        virtual Bytes receive(int ms) = 0; // empty: nothing came in that time
        virtual void wait(int ms) = 0;
    };
    explicit LabelPrinter(Channel &c) : channel(c) {}

    static Bytes packet(int command, const Bytes &data = Bytes(1, 1)) {
        int sum = command ^ int(data.size());
        for (char c : data)
            sum ^= quint8(c);
        Bytes b = hex("5555") + char(command) + char(data.size()) + data + char(sum) + hex("aaaa");
        return command == 0xc1 ? Bytes(1, 3) + b : b;
    }
    // Columns of the label from left to right are the lines of the printer. Equal ones go in one packet.
    static QList<Bytes> lines(const QImage &label) {
        require(label.format() == QImage::Format_Mono && label.height() == Label::height, "Wrong label size.");
        const auto column = [&](int x) {
            Bytes b(Label::height / 8, 0);
            for (int i = 0; i < Label::height; i++)
                if (label.pixelIndex(x, Label::height - 1 - i))
                    b[i / 8] = char(b[i / 8] | 0x80 >> i % 8);
            return b;
        };
        QList<Bytes> all;
        for (int x = 0, n; x < label.width(); x += n) {
            const Bytes b = column(x);
            for (n = 1; x + n < label.width() && n < 255 && column(x + n) == b;)
                n++;
            const Bytes place = big(x);
            Bytes count, dots;
            for (int part = 0; part < 3; part++) {
                int sum = 0;
                for (int i = part * 32; i < part * 32 + 32; i++)
                    if (quint8(b[i / 8]) & 0x80 >> i % 8) {
                        sum++;
                        dots += big(i);
                    }
                count += char(sum);
            }
            if (dots.isEmpty())
                all << packet(0x84, place + char(n));
            else if (dots.size() <= 12)
                all << packet(0x83, place + count + char(n) + dots);
            else
                all << packet(0x85, place + count + char(n) + b);
        }
        return all;
    }
    // Returns when the label is out. Everything that goes wrong is an exception with a text for the user.
    void print(const QImage &label, int density = 3) {
        const auto data = lines(label);
        require(ask(0xc1, {0xc2}).startsWith(char(3)), "The printer refused the connection.");
        const Bytes about = ask(0xa5, {0xb5});
        const int version = about.size() >= 13 ? byte(about, 11) * 100 + byte(about, 12) : 0;
        require(version == 300 || version == 301, "This printer is not supported, only the Niimbot D110_M.");
        const Bytes state = ask(0xdc, {0xd9}, Bytes(1, 4));
        require(state.size() >= 6, "Unexpected answer from the printer.");
        require(!byte(state, 4), "The cover of the printer is open.");
        require(!byte(state, 5), "The printer has no labels.");
        ask(0x23, {0x33}, Bytes(1, char(paper())));
        ask(0x21, {0x31}, Bytes(1, char(density)));
        try {
            accept(0x01, 0x02, 20, hex("000100000000000100")); // one page, one colour
            send(packet(0xa3));
            ask(0x13, {0x14}, big(label.width()) + big(Label::height) + big(1) + Bytes(7, 0));
            for (const Bytes &b : data)
                send(b);
            accept(0xe3, 0xe4, 1);
            for (int i = 0;; i++) {
                const Bytes s = ask(0xa3, {0xb3});
                if (s.size() >= 10 && s[6])
                    fail(byte(s, 6));
                if (s.size() >= 2 && (s[0] || s[1]))
                    break;
                require(i < 60, "The printer did not report the label as printed. Is the roll empty?");
                channel.wait(300);
            }
        } catch (const std::runtime_error &) {
            try {
                ask(0xf3, {0xf4}, Bytes(1, 1), 2000); // end the job
            } catch (const std::runtime_error &) { // the connection may be gone
            }
            throw;
        }
        accept(0xf3, 0xf4, 40); // it refuses the next job until this is confirmed
    }

  private:
    Channel &channel;
    Bytes input;
    std::deque<std::pair<int, Bytes>> answers;

    static Bytes big(int n) { return Bytes(1, char(n >> 8)) + char(n); }
    [[noreturn]] static void fail(int code) {
        static const QHash<int, const char *> known{{1, "The cover of the printer is open."}, {2, "The printer has no labels."},
            {3, "The battery of the printer is low."}, {4, "The battery of the printer has a fault."}, {5, "Cancelled at the printer."},
            {6, "The printer reports wrong data."}, {7, "The print head is too hot."}, {8, "The label is stuck."}, {9, "The printer is busy."},
            {10, "The printer finds no print head."}, {11, "The printer is too cold."}, {16, "The printer does not accept these labels."}};
        throw std::runtime_error(known.contains(code) ? known[code] : "The printer reports error " + std::to_string(code) + ".");
    }
    void send(const Bytes &b) {
        channel.wait(10); // it loses packets that come faster
        channel.send(b);
    }
    void collect(const Bytes &more) {
        input += more;
        for (;;) {
            const qsizetype start = input.indexOf(hex("5555"));
            if (start < 0) {
                input = input.right(1);
                return;
            }
            input.remove(0, start);
            if (input.size() < 4 || input.size() < byte(input, 3) + 7)
                return;
            const int n = byte(input, 3) + 7;
            const Bytes data = input.mid(4, n - 7);
            if (packet(byte(input, 2), data).endsWith(input.left(n))) {
                answers.push_back({byte(input, 2), data});
                input.remove(0, n);
            } else
                input.remove(0, 1);
        }
    }
    static void check(const std::pair<int, Bytes> &a) {
        if (a.first == 0xdb)
            fail(a.second.isEmpty() ? 0 : byte(a.second, 0));
        require(a.first != 0, "The printer does not know this command.");
    }
    Bytes ask(int command, std::initializer_list<int> wanted, const Bytes &data = Bytes(1, 1), int patience = 5000) {
        while (!answers.empty()) {
            const auto a = answers.front();
            answers.pop_front();
            check(a);
        }
        send(packet(command, data));
        QElapsedTimer t;
        t.start();
        for (;;) {
            while (!answers.empty()) {
                const auto a = answers.front();
                answers.pop_front();
                check(a);
                if (std::find(wanted.begin(), wanted.end(), a.first) != wanted.end())
                    return a.second;
            }
            const Bytes more = channel.receive(int(qMax<qint64>(0, patience - t.elapsed())));
            require(!more.isEmpty() || t.elapsed() < patience, "The printer does not answer. Switch it off and on and try again.");
            collect(more);
        }
    }
    void accept(int command, int answer, int tries, const Bytes &data = Bytes(1, 1)) {
        for (int i = 0; i < tries; i++) {
            if (i)
                channel.wait(250);
            if (ask(command, {answer}, data).startsWith(char(1)))
                return;
        }
        throw std::runtime_error("The printer refused the job.");
    }
    // From the chip of the roll: 1 with gaps, 5 transparent
    int paper() {
        const Bytes d = ask(0x1a, {0x1b});
        if (d.size() < 2)
            return 1; // a roll without a chip
        int i = 8;
        for (int k = 0; k < 2; k++) { // two texts of any length
            require(i < d.size(), "Unexpected answer from the printer.");
            i += 1 + byte(d, i);
        }
        require(i + 4 < d.size(), "Unexpected answer from the printer.");
        const int type = byte(d, i + 4);
        require(type == 1 || type == 5, "The printer has labels of a kind that is not supported.");
        return type;
    }
};

#ifdef _WIN32
// label_win.cpp. Blocks for some seconds, so call it in a thread of its own. stop: give up soon.
void printOverBluetooth(const QImage &label, const std::function<void(QString)> &progress, const std::atomic<bool> &stop);
#endif

// Shows the label for a finished battery test and prints it. A window of its own, so that Stop stays within reach.
class LabelDialog : public QDialog {
    std::vector<Tested> all;
    QComboBox *which, *size;
    QLabel *picture, *status;
    QPushButton *print, *save;
    QImage label;
    std::atomic<bool> stop = false, working = false;
    std::unique_ptr<QThread> worker;

    static std::unique_ptr<QSettings> store() {
        return std::make_unique<QSettings>(QSettings::IniFormat, QSettings::UserScope, "Q6Control", "Label");
    }
    void say(QString s, const char *colour = "#627877") {
        status->setText(s);
        status->setStyleSheet("color:" + Theme::color(colour).name());
    }
    void redraw() {
        const int i = which->currentIndex(), mm = size->currentData().toInt();
        label = i >= 0 ? Label::draw(all[size_t(i)], mm) : QImage();
        const int scale = 2;
        QPixmap view(340 * scale, (Label::height + 16) * scale);
        view.fill(Qt::transparent);
        QPainter p(&view);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::color("#dce5e4"));
        p.drawRoundedRect(view.rect(), 10, 10);
        if (!label.isNull()) {
            // The paper of the 30 mm roll is 14 mm high, the head prints 12 mm
            const int high = (mm == 30 ? 112 : 96) * scale, wide = label.width() * scale;
            const QRect paper((view.width() - wide) / 2, (view.height() - high) / 2, wide, high);
            QPainterPath round;
            round.addRoundedRect(paper, 14, 14);
            p.fillPath(round, Qt::white);
            p.setClipPath(round);
            p.drawImage(QRect(paper.x(), (view.height() - Label::height * scale) / 2, wide, Label::height * scale), label);
        }
        p.end();
        picture->setPixmap(view);
        picture->setAccessibleName("Preview of the label");
    }
    void enable() {
        for (QWidget *w : std::initializer_list<QWidget *>{which, size, print, save})
            w->setEnabled(!working && !label.isNull());
    }
    void start() {
#ifdef _WIN32
        if (working || label.isNull())
            return;
        if (worker)
            worker->wait();
        working = true;
        enable();
        say("Looking for the printer…");
        const auto tell = [this](QString s, const char *colour, bool end) {
            QMetaObject::invokeMethod(this, [=, this] {
                if (end)
                    working = false;
                say(s, colour);
                enable();
            });
        };
        worker.reset(QThread::create([this, tell, image = label] {
            try {
                printOverBluetooth(image, [&](QString s) { tell(s, "#627877", false); }, stop);
                tell("Printed.", "#08765a", true);
            } catch (const std::exception &e) {
                tell(QString::fromUtf8(e.what()), "#b93a2b", true);
            }
        }));
        worker->start();
#endif
    }
    void reject() override { // Escape and the close button
        if (!working)
            QDialog::reject();
    }

  public:
    explicit LabelDialog(QWidget *parent, const QString &file) : QDialog(parent), all(Tested::read(file)) {
        setWindowTitle("Battery label");
        setAttribute(Qt::WA_DeleteOnClose);
        auto l = new QVBoxLayout(this);
        l->setContentsMargins(21, 19, 21, 19);
        l->setSpacing(13);
        which = new ProgramField;
        which->setAccessibleName("Battery test");
        for (const Tested &t : all)
            which->addItem(t.title());
        size = new ProgramField;
        size->setAccessibleName("Label size");
        size->addItem("12 × 40 mm", 40);
        size->addItem("14 × 30 mm", 30);
        size->setCurrentIndex(qMax(0, size->findData(store()->value("mm", 40))));
        auto top = new QHBoxLayout;
        top->addWidget(which, 1);
        top->addWidget(size);
        l->addLayout(top);
        l->addWidget(picture = new QLabel, 0, Qt::AlignCenter);
        l->addWidget(status = new QLabel);
        status->setWordWrap(true);
        status->setMinimumHeight(38);
        auto line = new QHBoxLayout;
        line->addStretch();
        line->addWidget(save = new QPushButton("Save image…"));
        line->addWidget(print = new QPushButton("Print"));
        print->setObjectName("primary");
        print->setDefault(true);
        l->addLayout(line);
#ifdef _WIN32
        say("Niimbot D110_M over Bluetooth. Choose the size of the roll that is in it, and close the Niimbot app.");
#else
        print->hide();
        say("Printing works on Windows only. Save the image and print it with the software of your label printer.");
#endif
        connect(which, &QComboBox::currentIndexChanged, this, [this] { redraw(); });
        connect(size, &QComboBox::currentIndexChanged, this, [this] {
            store()->setValue("mm", size->currentData());
            redraw();
        });
        connect(print, &QPushButton::clicked, this, [this] { start(); });
        connect(save, &QPushButton::clicked, this, [this] {
            const QString to = QFileDialog::getSaveFileName(this, "Save label", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/battery-label.png", "PNG (*.png)");
            if (!to.isEmpty())
                label.save(to) ? say("Saved " + QDir::toNativeSeparators(to)) : say("Could not save the image.", "#b93a2b");
        });
        redraw();
        enable();
        if (all.empty())
            say("No finished battery test yet.");
    }
    ~LabelDialog() override {
        stop = true;
        if (worker)
            worker->wait();
    }
    bool ready() const { return !label.isNull() && print->isEnabled(); }
};
} // namespace q6
