#pragma once
// The connection to the charger: USB on this computer, or a Wi-Fi bridge (see ../bridge) that holds the USB link.
// Both carry the same 64-byte reports, so the windows do not need to know which one it is.
#include "usb.h"
#include <QtNetwork>
#include <QtWidgets>

namespace q6 {
class Link : public QObject {
    friend void testTransport();
    Usb usb;
    QTcpSocket socket;
    QTimer timeout;
    Bytes input, first; // first: waits until the bridge has said hello
    bool remote = false, ready = false, pending = false;
    static inline QString chosen; // for this run only, from the command line
    static constexpr quint16 defaultPort = 3628;

    static std::unique_ptr<QSettings> settings() {
        return std::make_unique<QSettings>(QSettings::IniFormat, QSettings::UserScope, "Q6Control", "Connection");
    }
    void failed(const QString &why) {
        if (!remote)
            return;
        close();
        fail(why);
    }
    static QString explain(const Bytes &code) {
        if (code == "NOCHARGER")
            return "The bridge works, but no charger is connected to it. Check its USB cable and the charger.";
        if (code == "FULL")
            return "Too many programs use this bridge. Close one of them.";
        if (code == "LOST")
            return "The bridge lost the charger. Check its USB cable and reconnect.";
        if (code == "REFUSED")
            return "The bridge refused a message.";
        return "This is not a Q6 bridge, or it has another version.";
    }
    void received() {
        if (!remote)
            return;
        input += socket.readAll();
        while (remote && input.size() >= 64) {
            const Bytes report = input.left(64);
            input.remove(0, 64);
            if (!ready || !report[0]) {
                Bytes text = report[0] ? Bytes() : report.mid(1);
                text.truncate(qMax(0, int(text.indexOf('\0'))));
                if (ready || text != "Q6BRIDGE1 OK") {
                    failed(explain(text.startsWith("Q6BRIDGE1 ") ? text.mid(10) : Bytes()));
                    return;
                }
                ready = true;
                timeout.stop();
                if (!first.isEmpty())
                    transmit(std::exchange(first, {}));
                continue;
            }
            if (!pending) {
                failed("Unexpected data from the bridge. Reconnect.");
                return;
            }
            timeout.stop();
            pending = false;
            reply(report); // may close the link
        }
    }
    void transmit(const Bytes &report) {
        socket.write(report);
        // Longer than on USB: the bridge may be busy with a question of its own.
        timeout.start(4000);
    }

  public:
    std::function<void(QString)> fail;
    std::function<void(Bytes)> reply;
    Link() {
        usb.fail = [this](QString why) { fail(why); };
        usb.reply = [this](Bytes p) { reply(p); };
        timeout.setSingleShot(true);
        connect(&timeout, &QTimer::timeout, this, [this] {
            failed(ready ? "No reply within 4 seconds. Check the charger and reconnect."
                         : "No connection to the bridge " + host() + ". Check its power and the network.");
        });
        connect(&socket, &QTcpSocket::readyRead, this, [this] { received(); });
        connect(&socket, &QTcpSocket::disconnected, this, [this] {
            received(); // the reason may still be waiting
            failed("The bridge closed the connection. Reconnect.");
        });
        connect(&socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError e) {
            if (e != QAbstractSocket::RemoteHostClosedError) // disconnected() follows
                failed("No connection to the bridge " + host() + ". " + socket.errorString() + ".");
        });
    }
    ~Link() override { close(); }

    // Name or address of the bridge, empty for USB
    static QString host() { return chosen.isNull() ? settings()->value("bridge").toString() : chosen; }
    static void useOnce(const QString &h) { chosen = h.isNull() ? QString("") : h; }
    static QString name() { return host().isEmpty() ? QString("USB HID") : "Wi-Fi " + host(); }
    static bool validHost(const QString &h) {
        static const QRegularExpression form("^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?(:[0-9]{1,5})?$");
        return h.isEmpty() || form.match(h).hasMatch();
    }
    // Lets the user choose. True if the choice changed.
    static bool choose(QWidget *parent) {
        QDialog d(parent);
        d.setWindowTitle("Connection");
        auto l = new QVBoxLayout(&d);
        auto viaUsb = new QRadioButton("USB cable on this computer"), viaBridge = new QRadioButton("Wi-Fi bridge");
        auto where = new QLineEdit(host().isEmpty() ? settings()->value("last", "q6-bridge.local").toString() : host());
        auto hint = new QLabel("Name or IP address of the bridge");
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        for (QWidget *w : std::initializer_list<QWidget *>{viaUsb, viaBridge, hint, where, buttons})
            l->addWidget(w);
        d.setMinimumWidth(360);
        (host().isEmpty() ? viaUsb : viaBridge)->setChecked(true);
        auto update = [=] {
            where->setEnabled(viaBridge->isChecked());
            const QString h = where->text().trimmed();
            buttons->button(QDialogButtonBox::Ok)->setEnabled(viaUsb->isChecked() || (!h.isEmpty() && validHost(h)));
        };
        connect(viaBridge, &QRadioButton::toggled, &d, update);
        connect(where, &QLineEdit::textChanged, &d, update);
        connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
        update();
        if (d.exec() != QDialog::Accepted)
            return false;
        const QString before = host(), now = viaBridge->isChecked() ? where->text().trimmed() : QString("");
        chosen = QString();
        auto s = settings();
        s->setValue("bridge", now);
        if (!now.isEmpty())
            s->setValue("last", now);
        return now != before;
    }

    void close() {
        usb.close();
        timeout.stop();
        remote = ready = pending = false;
        input.clear();
        first.clear();
        socket.abort();
    }
    QString open() {
        close();
        const QString h = host();
        if (h.isEmpty())
            return usb.open();
        require(validHost(h), "The address of the bridge is not valid.");
        remote = true;
        const QStringList part = h.split(':');
        socket.connectToHost(part[0], part.size() > 1 ? part[1].toUShort() : defaultPort);
        if (remote) // not failed already
            timeout.start(8000);
        return name();
    }
    void send(const Bytes &report) {
        if (!remote && host().isEmpty()) {
            usb.send(report);
            return;
        }
        require(remote && !pending && report.size() == 64, "Bridge not ready");
        pending = true;
        if (ready)
            transmit(report);
        else
            first = report;
    }
};
} // namespace q6
