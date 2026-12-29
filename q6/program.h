#pragma once
#include "link.h"
#include "plans.h"
#include "battery_test.h"
#include "history.h"
#include "views.h"
#include "label.h"
#include <QtWidgets>
#include <cstdio>
#ifdef _WIN32
#include <windows.h>
#endif

namespace q6 {
// The folder that holds q6/extension. On Windows the program sits in a subfolder next to its Qt files.
inline QString sourceDir() {
    QDir dir(QCoreApplication::applicationDirPath());
    for (int i = 0; i < 4; ++i) {
        if (dir.exists("q6/extension/emulate.py"))
            return dir.path();
        if (!dir.cdUp())
            break;
    }
    return QCoreApplication::applicationDirPath();
}

// One request at a time. Turning off replaces whatever is in progress.
struct Order {
    Act act = Act::Status;
    Plan plan{0, 0};
    bool on = false, noLead = false; // noLead: the user agreed to start without a balance lead
};

class Program : public QWidget {
    q6::Link usb;
    QProcess lab;
    QTimer poll, timeout, retry;
    const bool offline, testing;
    const QString model; // for the lab
    const int simulated; // with a simulated battery: seconds that pass with every round of readings
    bool busy = false, closed = true, confirming = false, loading = false;
    enum Stage { Link, Model, Catalog, State, Amps, Volts, Supply, Cells } stage = Link;
    Act asked = Act::Status;
    Bytes input;
    std::optional<Status> view;
    Reading reading;
    std::optional<Order> queued, order;
    bool filed = false;  // the charger has this order
    bool reread = false; // read the program tables again
    bool leaving = false; // close the window once the output is off
    int seq = 0, catalogIndex = 0, step = 0;
    QElapsedTimer since, uptime;
    History *history;
    Count count; // charge and energy of the running or last task
    int counted = -1; // its mode
    Remaining untilEmpty; // of a discharge
    int resting = 0;      // last output voltage without a task
    std::optional<qint64> discharging() const {
        return linked() && counting && counted == 1 ? untilEmpty.time(now()) : std::nullopt;
    }
    bool counting = false, seen = false; // seen: there were readings since connecting
    BatteryTest test;
    qint64 cellsAt = 0, curveAt = 0, curveStart = 0, simulatedTime = 0;
    std::unique_ptr<QFile> curve;
    // What outlasts a restart. Only the window that holds the lock reads and writes the files.
    std::unique_ptr<QLockFile> lock;
    qint64 origin = 0, savedAt = 0;
    std::optional<BatteryTest> kept; // not finished when the app was closed
    qint64 keptAt = 0;
    std::optional<qint64> held; // the connection broke off at this time during a battery test
    QString keptCurve;
    std::vector<History::Sample> earlier;
    QByteArray unsaved;
    Plan ran; // the task that count belongs to
    bool away = false, offering = false;
    std::pair<double, qsizetype> before; // for the lab test
    QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/Q6 Control";
    QWidget *editCard, *testCard;
    QLineEdit *testName;
    QSpinBox *testNominal;
    QComboBox *testType, *testCells, *testFull, *testEmpty, *testCharge, *testDischarge, *testAfter;
    QLabel *testIntro, *testNotes, *countText, *route;
    QPushButton *testMode, *testStart, *testFolder, *testLabel;
    QWidget *testFields;
    std::array<std::array<Plan, 3>, 7> catalog{};
    Plan draft, savedDC{3, 0, 0, 0, 0}, lastBattery{0, 1, 4, 0, 0};
    QWidget *batteryPanel, *dcPanel;
    QDoubleSpinBox *dcVoltage, *dcCurrent;
    QLabel *state, *note, *live, *title, *pack, *connection, *measured;
    Meter *meter;
    TestView *testView;
    QComboBox *battery, *cells, *target, *current, *profiles;
    QPushButton *modes[4], *where = nullptr, *reset, *apply, *start, *off, *reload, *save, *remove;
    QWidget *outputCard;
    QVBoxLayout *dcOutput;
    QHBoxLayout *dcSmall, *dcLine, *actions, *cardLine, *cardNow, *cardSmall;
    std::optional<bool> joined;
    bool warned = false, toOverview = false;
    std::function<void()> overview;
    QPushButton *all = nullptr;
    std::unique_ptr<QSettings> settings;
    QTemporaryDir scratch;
    // Milliseconds since 1970, but never jumping while the app runs
    qint64 now() const { return simulated ? simulatedTime : origin + uptime.elapsed(); }
    qint64 gap() const { return qMax(5000, simulated * 2000); }
    bool measures() const { return !offline || simulated; }
    bool linked() const { return !closed && view.has_value(); }
    bool free() const { return linked() && !loading && !confirming && !order && !queued; }
    bool canSet() const {
        // A running DC output takes new values at once. A battery task must stop first.
        return free() && draft.valid() && (!view->active() || (draft.dc() && view->supply()));
    }
    bool canStart(bool tester = false) const {
        return free() && (tester || draft.valid()) && !view->active() && !test.running();
    }
    void refresh() {
        const bool edit = !loading && !confirming; // turning off stays possible
        for (auto w : {batteryPanel, dcPanel, static_cast<QWidget *>(profiles)})
            w->setEnabled(edit);
        for (auto b : modes)
            b->setEnabled(edit && !test.running());
        save->setEnabled(edit && draft.valid());
        remove->setEnabled(edit && profiles->currentIndex() > 0);
        reload->setEnabled(free() && !test.running());
        reset->setEnabled(!confirming && !loading && (!test.running() || held));
        if (where) // changing it would leave a running output behind
            where->setEnabled(!confirming && !loading && (!test.running() || held) && !order && !(linked() && view->active()));
        route->setText(offline ? "LAB   ·   USB OFF" : q6::Link::host().isEmpty() ? QString("USB CONTROL") : q6::Link::name());
        apply->setEnabled(canSet());
        start->setText(draft.dc() ? "Turn on" : "Start…");
        start->setEnabled(canStart());
        off->setEnabled(held || (linked() && !(queued && queued->act == Act::Off)));
        bool hot = linked() && view->active();
        off->setText(test.running() ? "Stop test" : hot && view->running && !view->supply() ? "Stop" : "Turn off");
        off->setStyleSheet(hot ? "background:#b93a2b;color:white;border:1px solid #b93a2b;" : "");
        connection->setText(closed ? "Offline" : loading ? "Reading programs…" : order ? "Sending…" : "Connected");
        state->setText(offline ? "SIMULATED CHARGER" : "ON CHARGER");
        live->setText(closed ? (offline ? "Lab disconnected" : "Disconnected")
                      : view ? view->describe() + (discharging() ? "   ·   " + Remaining::describe(*discharging()) : QString())
                             : "Connecting…");
        live->setStyleSheet(hot || (linked() && !view->error().isEmpty()) ? Theme::css("color:#b93a2b;") : "");
        if (linked() && measures())
            meter->show(reading.pack / 1000., reading.current / 1000.);
        else
            meter->show({}, {});
        measured->setText(!linked() ? ""
                          : !measures() ? "No measurements in the lab"
                                    : QString("Power   %1 W        Input   %2 V")
                                          .arg(qAbs(double(reading.pack) * reading.current) / 1e6, 0, 'f', 1)
                                          .arg(reading.input / 1000., 0, 'f', 2) +
                                          (reading.temperature ? QString("        %1 °C").arg(*reading.temperature) : ""));
        countText->setText(counted < 0 ? "" : QStringList{"Charged", "Discharged", "Storage", "Delivered"}.value(counted) +
                                                  "   " + count.describe());
        showTest();
        for (int i = 0; i < 3; i++) {
            const auto &m = catalog[lastBattery.chemistry][i];
            modes[i]->setText(Plan::task(i) + "\n" +
                              (m.range().first == 0    ? "Unavailable"
                               : m.target && m.current ? m.goal() + "    ·    " + Plan::amps(m.current)
                                                       : "No reading"));
        }
        modes[3]->setText("DC Power\n" + (savedDC.valid() ? Plan::volts(savedDC.target) + "    ·    " +
                                                                Plan::amps(savedDC.current)
                                                          : "No reading"));
        pack->setVisible(!draft.dc() || !draft.valid());
        if (draft.valid() && draft.peak())
            pack->setText(QString("Ends when the voltage drops by %1 mV per cell   ·   %2")
                              .arg(draft.target)
                              .arg(Plan::amps(draft.current)));
        else if (draft.valid())
            pack->setText(QString("%1S pack   ·   %2 target   ·   %3")
                              .arg(draft.cells)
                              .arg(Plan::volts(draft.target * draft.cells), Plan::amps(draft.current)));
        else
            pack->setText("Choose supported settings to continue.");
    }
    void message(QString why, bool warning = false) {
        note->setText(why);
        warned = warning;
        note->setStyleSheet(Theme::css(warning ? "color:#a8491a;" : "color:#436762;"));
    }
    void populate(Plan p) {
        if (!p.dc())
            lastBattery = p;
        draft = p;
        batteryPanel->setVisible(!p.dc());
        dcPanel->setVisible(p.dc());
        arrange();
        if (p.dc()) {
            const QSignalBlocker v(dcVoltage), a(dcCurrent);
            dcVoltage->setValue(p.target / 1000.);
            dcCurrent->setValue(p.current / 1000.);
            for (auto field : {dcVoltage, dcCurrent})
                if (auto line = field->findChild<QLineEdit *>())
                    line->deselect();
        }
        const QSignalBlocker b1(battery), b2(cells), b3(target), b4(current);
        battery->setCurrentIndex(p.chemistry);
        cells->clear();
        if (p.peak())
            cells->addItem("Auto", qBound(1, p.cells, p.maxCells()));
        else
            for (int i = 1; i <= p.maxCells(); i++)
                cells->addItem(QString::number(i) + "S", i);
        cells->setCurrentIndex(p.peak() ? 0 : cells->findData(p.cells));
        auto [lo, hi] = p.range();
        target->clear();
        current->clear();
        if (lo)
            for (int mv = lo; mv <= hi; mv += p.step())
                target->addItem(p.goal(mv), mv);
        for (int ma = 100; ma <= (p.mode == 1 ? 1000 : 8000); ma += 100)
            current->addItem(Plan::amps(ma), ma);
        target->setCurrentIndex(target->findData(p.target));
        current->setCurrentIndex(current->findData(p.current));
        title->setText(Plan::task(p.mode));
        for (int i = 0; i < 4; i++)
            modes[i]->setChecked(i == p.mode);
        if (p.dc())
            message(p.valid() ? "Type a value and press Enter to set it. A running output follows at once."
                              : "Check the DC limits.",
                    !p.valid());
        else if (!lo)
            message(
                "This combination is unavailable in the PC editor. Choose another program or battery type.",
                true);
        else if (!draft.valid())
            message("Check each field. A charger value is outside this editor’s supported range.", true);
        refresh();
    }
    void showPage(bool tester) {
        testCard->setVisible(tester);
        editCard->setVisible(!tester);
        testMode->setChecked(tester);
        if (tester)
            for (auto b : modes)
                b->setChecked(false);
        arrange();
    }
    // DC Power shows the readings right below the values they belong to, with all buttons in one row.
    // The other pages have them in a card of their own.
    void arrange() {
        const bool dc = draft.dc() && !testCard->isVisibleTo(this);
        if (joined == dc)
            return;
        joined = dc;
        auto cardBox = static_cast<QVBoxLayout *>(outputCard->layout());
        for (QLayout *l : std::initializer_list<QLayout *>{dcOutput, dcSmall, dcLine, actions, cardBox, cardLine, cardNow, cardSmall})
            for (QWidget *w : std::initializer_list<QWidget *>{meter, off, measured, countText, live, connection})
                l->removeWidget(w);
        if (dc) {
            dcOutput->insertWidget(0, meter);
            actions->addWidget(off);
        } else {
            cardNow->addWidget(meter, 1);
            cardNow->addWidget(off);
        }
        meter->setLarge(dc);
        off->setFixedHeight(dc ? start->sizeHint().height() : meter->minimumHeight());
        off->setMinimumWidth(dc ? 0 : 130);
        (dc ? dcSmall : cardSmall)->addWidget(measured);
        (dc ? dcSmall : cardSmall)->addWidget(countText, 1);
        if (dc)
            dcLine->addWidget(live, 1);
        else
            cardBox->insertWidget(1, live);
        (dc ? dcLine : cardLine)->addWidget(connection);
        outputCard->setVisible(!dc);
    }
    // Fill the choices that depend on the battery type
    void testChoices() {
        const int chem = testType->currentData().toInt();
        const Plan charge{0, chem}, discharge{1, chem}, storage{2, chem};
        for (auto [box, plan] : {std::pair{testFull, charge}, {testEmpty, discharge}}) {
            box->clear();
            for (int mv = plan.range().first; mv <= plan.range().second; mv += plan.step())
                box->addItem(plan.goal(mv), mv);
        }
        // Full is what the charger has saved for this type
        const int saved = testFull->findData(catalog[chem][0].target);
        testFull->setCurrentIndex(saved >= 0 ? saved : charge.peak() ? testFull->findData(8) : testFull->count() - 1);
        const int had = testCells->currentIndex();
        testCells->clear();
        for (int i = 1; i <= charge.maxCells(); i++)
            testCells->addItem(QString::number(i) + "S", i);
        testCells->setCurrentIndex(qBound(0, had, testCells->count() - 1));
        testEmpty->setCurrentIndex(0);
        testAfter->clear();
        if (storage.range().first)
            testAfter->addItem("Storage voltage", 2);
        testAfter->addItem("Charge fully", 0);
        if (chem != 4) // an empty lead battery takes damage
            testAfter->addItem("Leave it empty", -1);
    }
    BatteryTest::Setup testSetup() const {
        const int chem = testType->currentData().toInt(), cells = testCells->currentData().toInt(),
                  ma = testCharge->currentData().toInt(), after = testAfter->currentData().toInt();
        BatteryTest::Setup s{testName->text().trimmed(), testNominal->value(),
                             {0, chem, cells, testFull->currentData().toInt(), ma},
                             {1, chem, cells, testEmpty->currentData().toInt(), testDischarge->currentData().toInt()},
                             {}};
        if (after == 0)
            s.refill = s.charge;
        else if (after == 2) {
            auto [lo, hi] = Plan{2, chem}.range();
            s.refill = {2, chem, cells, (lo + hi) / 20 * 10, ma};
        }
        return s;
    }
    void showTest() {
        const bool on = test.running();
        testMode->setText(on ? "Battery test\nRunning" : "Battery test\nMeasure the capacity");
        testMode->setEnabled(!on && !loading && !confirming);
        testFields->setEnabled(!on && !loading && !confirming);
        testStart->setEnabled(!on && canStart(true));
        testLabel->setEnabled(QFile::exists(testDir() + "/battery-tests.csv"));
        const bool idle = test.step() == BatteryTest::Idle;
        testIntro->setVisible(idle);
        testView->setVisible(!idle);
        testView->show(test, now(), discharging());
        QStringList notes;
        if (!test.problem.isEmpty())
            notes << test.problem;
        if (held)
            notes << "No connection since " + QDateTime::fromMSecsSinceEpoch(*held).toString("HH:mm") +
                         ". The charger ends its current step by itself, and the test goes on when it is connected again.";
        if (test.measured() && test.discharged.missed)
            notes << QString("%1 s without readings, the real capacity is higher").arg(test.discharged.missed / 1000);
        if (test.measured() && test.discharged.bridged)
            notes << QString("%1 s without readings are estimated from the current before and after").arg(test.discharged.bridged / 1000);
        testNotes->setText(notes.join('\n'));
        testNotes->setVisible(!notes.isEmpty());
        for (auto l : {testIntro, testNotes}) // wrapped labels do not ask for enough height by themselves
            l->setMinimumHeight(qMax(0, l->heightForWidth(520)));
    }
    QString testDir() const {
        return testing ? scratch.path() : documents;
    }
    // A sleeping PC reads nothing, and the test would not go on
    static void keepAwake([[maybe_unused]] bool on) {
#ifdef _WIN32
        SetThreadExecutionState(on ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED : ES_CONTINUOUS);
#endif
    }
    void beginTest() {
        const auto s = testSetup();
        const int cells = s.charge.cells;
        const bool lithium = s.charge.lithium();
        if (!canStart(true))
            return;
        if (!s.charge.valid() || !s.discharge.valid() || (s.refill.mode >= 0 && !s.refill.valid())) {
            message("Check the fields of the battery test.", true);
            return;
        }
        if (view->noLead && lithium && cells > 1) {
            message("Plug in the balance lead. Without it the charger cannot check the single cells.", true);
            return;
        }
        if (view->found && view->found != cells) {
            message(QString("The charger counts %1 cells, not %2.").arg(view->found).arg(cells), true);
            return;
        }
        const double rate = double(s.charge.current) / s.nominal, hours = double(s.nominal) / s.discharge.current;
        if (!agree("Start battery test",
                   s.charge.describe() + "\n" + s.discharge.describe() + "\n" +
                       (s.refill.mode < 0 ? "Then the battery stays empty. Charge it soon." : s.refill.describe()) +
                       QString("\n\nCharging uses %1 C (%2 A for %3 mAh). Check that the battery allows this.\n"
                               "The discharge alone takes about %4 hours for a good battery, or longer if the charger "
                               "lowers the current.\n\nThe first charge starts now. Check all values against the battery "
                               "label. Do not test swollen or damaged batteries, and stay with the charger. Keep this "
                               "window open and the PC on.")
                           .arg(rate, 0, 'f', 1).arg(s.charge.current / 1000., 0, 'f', 1).arg(s.nominal).arg(hours, 0, 'f', 1)))
            return;
        if (!canStart(true)) {
            message("The charger changed in the meantime. Nothing was started.", true);
            return;
        }
        settings->beginGroup("test");
        settings->setValue("name", s.name);
        settings->setValue("nominal", s.nominal);
        settings->setValue("type", testType->currentIndex());
        settings->setValue("cells", testCells->currentIndex());
        settings->setValue("charge", testCharge->currentIndex());
        settings->setValue("discharge", testDischarge->currentIndex());
        settings->endGroup();
        test.begin(s, now());
        reading.cells = {};
        cellsAt = curveAt = -1000000000;
        curveStart = now();
        keepAwake(true);
        QDir().mkpath(testDir());
        curve = std::make_unique<QFile>(testDir() + "/" + QDateTime::currentDateTime().toString("yyyy-MM-dd HH-mm-ss") + ".csv");
        if (curve->open(QIODevice::WriteOnly | QIODevice::Text))
            curve->write("seconds,step,volts,amps,celsius,cell1,cell2,cell3,cell4,cell5,cell6\n");
        else
            message("Could not write the measurements to " + testDir() + ".", true);
        stepTest();
        saveSession();
        if (queued)
            next();
        refresh();
    }
    // Decide what the test needs next and file it as an ordinary request.
    void stepTest() {
        if (!test.running())
            return;
        const auto before = test.step();
        switch (test.tick(now(), *view, reading, !order && !queued, gap())) {
        case BatteryTest::Start:
            queued = Order{Act::Set, test.plan(), true, view->noLead && test.plan().lithium()};
            message("Battery test: " + Plan::task(test.plan().mode) + "…");
            break;
        case BatteryTest::TurnOff:
            queued = Order{Act::Off, {}};
            break;
        case BatteryTest::Nothing:
            break;
        }
        if (curve && curve->isOpen() && now() - curveAt >= 5000) {
            curveAt = now();
            QStringList row{QString::number((now() - curveStart) / 1000), QString::number(test.step()),
                            QString::number(reading.pack / 1000., 'f', 3), QString::number(reading.current / 1000., 'f', 3),
                            reading.temperature ? QString::number(*reading.temperature) : QString()};
            for (int mv : reading.cells)
                row << (mv ? QString::number(mv / 1000., 'f', 3) : QString());
            curve->write((row.join(',') + "\n").toUtf8());
            curve->flush();
        }
        if (!test.running())
            endTest();
        else if (test.step() != before)
            saveSession();
    }
    // Break the test off. The charger ends its current task by itself, so switch off only where that is wanted.
    void stopTest(QString why, bool switchOff) {
        if (!test.running())
            return;
        test.stop(why);
        endTest();
        if (switchOff && linked() && view->active() && !(queued && queued->act == Act::Off))
            queued = Order{Act::Off, {}};
    }
    void endTest() {
        keepAwake(false);
        held.reset();
        retry.stop();
        const QString data = curve ? QFileInfo(*curve).fileName() : QString();
        curve.reset();
        saveSession();
        const bool failed = test.step() == BatteryTest::Failed;
        message(failed ? "Battery test stopped. " + test.problem : "Battery test finished.", failed);
        if (!test.measured())
            return;
        QFile list(testDir() + "/battery-tests.csv");
        const bool fresh = !list.exists();
        if (!list.open(QIODevice::Append | QIODevice::Text)) {
            message("Could not save the result to " + list.fileName() + ".", true);
            return;
        }
        if (fresh)
            list.write("date,name,type,cells,nominal_mAh,measured_mAh,measured_Wh,percent,discharge_mA,end_mV_per_cell,"
                       "resistance_mOhm,cell_spread_mV,missed_s,note,measurements\n");
        auto quoted = [](QString s) { return "\"" + s.replace('"', "\"\"") + "\""; };
        const auto &d = test.discharged;
        const auto w = test.weakest();
        const QStringList row{QDateTime::currentDateTime().toString(Qt::ISODate), quoted(test.setup.name),
                              quoted(Plan::battery(test.setup.charge.chemistry)), QString::number(test.setup.charge.cells),
                              QString::number(test.setup.nominal), QString::number(d.charge, 'f', 0),
                              QString::number(d.energy / 1000, 'f', 2), QString::number(test.percent(), 'f', 1),
                              QString::number(d.time ? d.charge * 3.6e6 / d.time : 0, 'f', 0),
                              QString::number(test.setup.discharge.target),
                              test.resistance ? QString::number(*test.resistance, 'f', 0) : QString(),
                              w ? QString::number(w->second) : QString(), QString::number(d.missed / 1000),
                              quoted(test.problem + (d.bridged ? QString(test.problem.isEmpty() ? "" : " ") + QString("%1 s estimated").arg(d.bridged / 1000) : "")),
                              quoted(data)};
        list.write((row.join(',') + "\n").toUtf8());
    }
    void choose(int mode, int chem) {
        showPage(false);
        if (mode == 3) {
            profiles->setCurrentIndex(0);
            Plan dc = savedDC;
            if (!dc.valid()) {
                populate({3, 0, 0, 2000, 200});
                message("No valid DC reading. The draft uses the lowest limits. Verify both values.", true);
                return;
            }
            populate(dc);
            return;
        }
        if (draft.dc())
            chem = lastBattery.chemistry;
        if (chem < 0 || chem >= 7 || mode < 0 || mode >= 3)
            return;
        auto p = catalog[chem][mode];
        if (p.mode < 0)
            p = Plan{mode, chem, 0, 0, 0};
        if (lastBattery.cells > 0)
            p.cells = qMin(lastBattery.cells, p.maxCells());
        profiles->setCurrentIndex(0);
        message(closed ? "Offline. You can edit and save a PC preset."
                       : "These are the charger’s saved values. Set stores your changes. Start also begins the task.");
        populate(p);
    }
    void profileNames() {
        profiles->clear();
        profiles->addItem("PC presets");
        profiles->addItems(settings->childKeys());
        profiles->setCurrentIndex(0);
    }
    void storePreset(QString name) {
        name = name.trimmed();
        if (name.isEmpty() || name == "PC presets" || name.size() > 48 || name.contains('/') ||
            name.contains('\\') || name.contains('\n')) {
            message("Use 1–48 characters without slashes.", true);
            return;
        }
        if (!testing && settings->contains(name) &&
            QMessageBox::question(this, "Replace preset", "Replace “" + name + "”?",
                                  QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel) != QMessageBox::Yes)
            return;
        settings->setValue(
            name, QVariantList{draft.mode, draft.chemistry, draft.cells, draft.target, draft.current});
        settings->sync();
        if (settings->status() != QSettings::NoError) {
            message("Could not save this preset.", true);
            return;
        }
        profileNames();
        profiles->setCurrentIndex(profiles->findText(name));
        message("Saved to this PC. Charger settings are unchanged.");
        refresh();
    }
    void loadPreset(int index) {
        if (index < 1) {
            refresh();
            return;
        }
        auto a = settings->value(profiles->itemText(index)).toList();
        if (a.size() != 5) {
            message("Invalid preset.", true);
            return;
        }
        Plan p{a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt(), a[4].toInt()};
        if (!p.valid()) {
            message("Unsupported preset.", true);
            return;
        }
        message("PC preset loaded. Review it before you set or start it.");
        populate(p);
    }
    void layoutUi() {
        setWindowTitle("Q6 Control  /  Programs");
        const QString sheet = R"(
        QWidget {background:#f1f5f4;color:#193638;font:14px "Roboto";}
        #fields {background:white;}
        QDoubleSpinBox {font-size:23px;font-weight:600;background:white;border:1px solid #c8d8d5;padding:12px;border-radius:8px;}
        QDoubleSpinBox:focus {border:1px solid #148776;}
        QPushButton#adjust {font-size:23px;padding:4px;color:#148776;}
        QPushButton#adjust:pressed {background:#d9f5e9;}
        #head {background:#122e31;border-radius:12px;}
        QLabel {background:transparent;}
        #logo {font-size:21px;font-weight:700;color:white;}
        #tag {color:#b6eddd;font-weight:600;}
        #card {background:white;border:1px solid #dce5e4;border-radius:12px;}
        #section {font-size:23px;font-weight:600;}
        #caption {font-size:12px;font-weight:600;color:#527370;}
        #summary {font-size:17px;font-weight:500;}
        QPushButton,QComboBox {border-radius:8px;background:white;border:1px solid #c8d8d5;padding:10px 13px;font-weight:500;}
        QComboBox::drop-down {width:20px;border:none;}
        QComboBox QAbstractItemView {background:white;color:#193638;selection-background-color:#d6eee7;selection-color:#193638;}
        QPushButton:hover {background:#e5f4ee;}
        QPushButton#mode {text-align:left;padding:16px;font-size:16px;min-width:172px;}
        QPushButton#mode:checked {background:#d9f5e9;border:2px solid #148776;color:#005947;padding:15px;}
        QPushButton#primary:enabled {background:#087667;color:white;}
        QPushButton#reset, QPushButton#where, QPushButton#look {color:#b6eddd;background:#244347;border:1px solid #496566;padding:7px 12px;}
        QPushButton:disabled,QComboBox:disabled {background:#e8eded;color:#829191;}
        QDialog,QLineEdit {background:white;color:#193638;}
        QLineEdit#field,QSpinBox#field {border:1px solid #c8d8d5;border-radius:8px;padding:10px 12px;font-weight:500;background:white;}
        QLineEdit#field:disabled,QSpinBox#field:disabled {background:#e8eded;color:#829191;}
        QPushButton#channel {padding:7px 11px;color:#829191;}
        QPushButton#channel:checked {color:#193638;border:1px solid #6f8f8a;background:#f3f8f6;}
        )";
        auto text = [](QString s, QString role = "") {
            auto l = new QLabel(s);
            l->setObjectName(role);
            l->setTextFormat(Qt::PlainText);
            return l;
        };
        auto btn = [](QString s, QString role = "") {
            auto b = new QPushButton(s);
            b->setObjectName(role);
            b->setCursor(Qt::PointingHandCursor);
            return b;
        };
        auto card = [](QBoxLayout *row, int stretch) {
            auto f = new QFrame;
            f->setObjectName("card");
            row->addWidget(f, stretch);
            auto l = new QVBoxLayout(f);
            l->setContentsMargins(21, 19, 21, 19);
            l->setSpacing(13);
            return l;
        };
        auto root = new QVBoxLayout(this);
        root->setContentsMargins(20, 18, 20, 16);
        root->setSpacing(15);
        auto h = new QFrame;
        h->setObjectName("head");
        auto bar = new QHBoxLayout(h);
        bar->setContentsMargins(19, 15, 19, 15);
        bar->addWidget(text("Q6 Control   /   Programs", "logo"));
        bar->addStretch();
        bar->addWidget(route = text("", "tag"));
        bar->addSpacing(12);
        if (!offline) {
            bar->addWidget(all = btn("Overview", "look"));
            all->setToolTip("Close this window and show live readings and cell voltages");
            all->hide();
            connect(all, &QPushButton::clicked, this, [this] {
                toOverview = true;
                close();
            });
            bar->addWidget(where = btn("Connection…", "where"));
            where->setToolTip("USB cable or Wi-Fi bridge");
        }
        auto look = btn("", "look");
        bar->addWidget(look);
        connect(look, &QPushButton::clicked, this, [] { Theme::toggle(); });
        bar->addWidget(reset = btn(offline ? "Reset lab" : "Reconnect", "reset"));
        root->addWidget(h);
        auto body = new QHBoxLayout;
        body->setSpacing(16);
        root->addLayout(body, 1);
        auto column = new QWidget; // a fixed width, or changing texts would push the history around
        column->setFixedWidth(785);
        body->addWidget(column);
        auto main = new QVBoxLayout(column);
        main->setContentsMargins(0, 0, 0, 0);
        main->setSpacing(15);
        auto editor = new QWidget;
        main->addWidget(editor);
        auto row = new QHBoxLayout(editor);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(16);
        auto left = new QVBoxLayout;
        left->setSpacing(10);
        row->addLayout(left);
        left->addWidget(text(offline ? "LAB PROGRAMS" : "CHARGER PROGRAMS", "caption"));
        for (int i = 0; i < 4; i++) {
            modes[i] = btn(Plan::task(i), "mode");
            modes[i]->setCheckable(true);
            left->addWidget(modes[i]);
            connect(modes[i], &QPushButton::clicked, this, [this, i] { choose(i, draft.chemistry); });
        }
        left->addWidget(testMode = btn("Battery test", "mode"));
        testMode->setCheckable(true);
        connect(testMode, &QPushButton::clicked, this, [this] {
            showPage(true);
            message("The battery test sends ordinary charge and discharge programs, one after the other.");
        });
        left->addStretch();
        left->addWidget(reload = btn("Read programs"));
        auto right = card(row, 1);
        editCard = right->parentWidget();
        auto top = new QHBoxLayout;
        top->addWidget(title = text("", "section"));
        top->addStretch();
        top->addWidget(profiles = new ProgramField);
        profiles->setFixedWidth(170);
        top->addWidget(remove = btn("Delete"));
        right->addLayout(top);
        batteryPanel = new QWidget;
        batteryPanel->setObjectName("fields");
        right->addWidget(batteryPanel);
        auto grid = new QGridLayout(batteryPanel);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(10);
        auto field = [&](QString label, int r, int c) {
            auto w = new ProgramField;
            w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            grid->addWidget(text(label, "caption"), r, c);
            grid->addWidget(w, r + 1, c);
            return w;
        };
        battery = field("BATTERY TYPE", 0, 0);
        cells = field("CELL COUNT", 0, 1);
        target = field("TARGET PER CELL", 2, 0);
        current = field("CURRENT", 2, 1);
        for (int i = 0; i < 7; i++)
            battery->addItem(Plan::battery(i));
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);
        dcPanel = new QWidget;
        dcPanel->setObjectName("fields");
        auto dg = new QGridLayout(dcPanel);
        dg->setContentsMargins(0, 0, 0, 0);
        dg->setSpacing(10);
        auto supplyField = [&](int col, QString label, QString unit, double minimum, double maximum) {
            auto w = new QDoubleSpinBox;
            w->setDecimals(1);
            w->setSingleStep(0.1);
            w->setRange(minimum, maximum);
            w->setSuffix(" " + unit);
            w->setKeyboardTracking(false);
            w->setButtonSymbols(QAbstractSpinBox::NoButtons);
            w->setAlignment(Qt::AlignCenter);
            w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            w->setAccessibleName(label);
            dg->addWidget(text(QString("%1    %2 – %3 %4").arg(label).arg(minimum, 0, 'f', 1).arg(maximum, 0, 'f', 1).arg(unit), "caption"), 0, col);
            auto controls = new QHBoxLayout;
            controls->setSpacing(5);
            auto adjust = [&](QString symbol, int delta) {
                auto b = btn(symbol, "adjust");
                b->setFixedSize(40, 58);
                b->setAutoRepeat(true);
                b->setAccessibleName((delta > 0 ? "Increase " : "Decrease ") + label);
                b->setToolTip(QString("%1 0.1 %2").arg(symbol, unit));
                connect(b, &QPushButton::clicked, w, [w, delta] { w->stepBy(delta); });
                controls->addWidget(b);
            };
            adjust("−", -1);
            controls->addWidget(w, 1);
            adjust("+", 1);
            dg->addLayout(controls, 1, col);
            dg->setColumnStretch(col, 1);
            return w;
        };
        dcVoltage = supplyField(0, "SET VOLTAGE", "V", 2., 30.);
        dcCurrent = supplyField(1, "CURRENT LIMIT", "A", .2, 5.);
        for (auto w : {dcVoltage, dcCurrent})
            connect(w, &QDoubleSpinBox::valueChanged, this, [this] {
                if (!draft.dc())
                    return;
                draft.target = qRound(dcVoltage->value() * 1000.);
                draft.current = qRound(dcCurrent->value() * 1000.);
                profiles->setCurrentIndex(0);
                refresh();
            });
        for (auto w : {dcVoltage, dcCurrent})
            if (auto line = w->findChild<QLineEdit *>())
                connect(line, &QLineEdit::returnPressed, this,
                        [this] { QTimer::singleShot(0, this, [this] { set(); }); });
        right->addWidget(dcPanel);
        right->addLayout(dcOutput = new QVBoxLayout);
        dcOutput->setSpacing(13);
        dcOutput->addLayout(dcSmall = new QHBoxLayout);
        dcOutput->addLayout(dcLine = new QHBoxLayout);
        right->addWidget(pack = text("", "summary"));
        actions = new QHBoxLayout;
        actions->addWidget(save = btn("Save preset…"));
        actions->addStretch();
        actions->addWidget(apply = btn("Set", "primary"));
        actions->addWidget(start = btn("Start…", "primary"));
        right->addLayout(actions);
        right->addStretch();
        auto tests = card(row, 1);
        testCard = tests->parentWidget();
        testCard->hide();
        auto testTop = new QHBoxLayout;
        testTop->addWidget(text("Battery test", "section"));
        testTop->addStretch();
        testTop->addWidget(testFolder = btn("Results…"));
        testTop->addWidget(testLabel = btn("Print label…"));
        testLabel->setToolTip("A label for the battery of a finished test");
        testTop->addWidget(testStart = btn("Start test…", "primary"));
        tests->addLayout(testTop);
        testFields = new QWidget;
        testFields->setObjectName("fields");
        tests->addWidget(testFields);
        auto tg = new QGridLayout(testFields);
        tg->setContentsMargins(0, 0, 0, 0);
        tg->setSpacing(8);
        auto place = [&](QString label, QWidget *w, int n) {
            w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            w->setAccessibleName(label);
            tg->addWidget(text(label, "caption"), n / 3 * 2, n % 3);
            tg->addWidget(w, n / 3 * 2 + 1, n % 3);
            tg->setColumnStretch(n % 3, 1);
        };
        testName = new QLineEdit;
        testName->setObjectName("field");
        testName->setMaxLength(48);
        testName->setPlaceholderText("Any name");
        testNominal = new QSpinBox;
        testNominal->setObjectName("field");
        testNominal->setRange(100, 30000);
        testNominal->setSingleStep(100);
        testNominal->setSuffix(" mAh");
        testNominal->setButtonSymbols(QAbstractSpinBox::NoButtons);
        QWidget *boxes[7];
        QComboBox **fields[] = {&testType, &testCells, &testFull, &testEmpty, &testCharge, &testDischarge, &testAfter};
        for (int i = 0; i < 7; i++)
            boxes[i] = *fields[i] = new ProgramField;
        place("NAME", testName, 0);
        place("CAPACITY ON THE LABEL", testNominal, 1);
        const char *labels[] = {"BATTERY TYPE", "CELL COUNT", "FULL AT, PER CELL", "EMPTY AT, PER CELL", "CHARGE WITH", "DISCHARGE WITH", "AFTERWARDS"};
        for (int i = 0; i < 7; i++)
            place(labels[i], boxes[i], i + 2);
        for (int i = 0; i < 7; i++)
            testType->addItem(Plan::battery(i), i);
        for (int ma = 100; ma <= 8000; ma += 100)
            testCharge->addItem(Plan::amps(ma), ma);
        for (int ma = 100; ma <= 1000; ma += 100)
            testDischarge->addItem(Plan::amps(ma), ma);
        connect(testType, &QComboBox::currentIndexChanged, this, [this] { testChoices(); });
        connect(testNominal, &QSpinBox::valueChanged, this, [this](int mah) { // half the capacity per hour is gentle
            testCharge->setCurrentIndex(testCharge->findData(qBound(1, mah / 200, 80) * 100));
            testDischarge->setCurrentIndex(testDischarge->findData(qBound(1, mah / 200, 10) * 100));
        });
        settings->beginGroup("test");
        testType->setCurrentIndex(qBound(0, settings->value("type", 1).toInt(), 6));
        testChoices();
        testCells->setCurrentIndex(qBound(0, settings->value("cells", 2).toInt(), testCells->count() - 1));
        testNominal->setValue(settings->value("nominal", 2200).toInt());
        testCharge->setCurrentIndex(qBound(0, settings->value("charge", testCharge->currentIndex()).toInt(), 79));
        testDischarge->setCurrentIndex(qBound(0, settings->value("discharge", testDischarge->currentIndex()).toInt(), 9));
        testName->setText(settings->value("name").toString());
        settings->endGroup();
        tests->addWidget(testIntro = text("Charges the battery, discharges it and charges it again. The discharge from full "
                                          "to empty is the capacity. This takes hours. Stay with the battery."));
        testIntro->setWordWrap(true);
        tests->addWidget(testView = new TestView);
        tests->addWidget(testNotes = text(""));
        testNotes->setWordWrap(true);
        tests->addStretch();
        connect(testStart, &QPushButton::clicked, this, [this] { beginTest(); });
        connect(testLabel, &QPushButton::clicked, this, [this] { (new LabelDialog(this, testDir() + "/battery-tests.csv"))->show(); });
        connect(testFolder, &QPushButton::clicked, this, [this] {
            QDir().mkpath(testDir());
            QDesktopServices::openUrl(QUrl::fromLocalFile(testDir()));
        });
        auto foot = new QHBoxLayout;
        main->addLayout(foot);
        auto bottom = card(foot, 1);
        outputCard = bottom->parentWidget();
        auto line = cardLine = new QHBoxLayout;
        line->addWidget(state = text("", "caption"));
        line->addStretch();
        line->addWidget(connection = text("", "caption"));
        bottom->addLayout(line);
        bottom->addWidget(live = text("", "summary"));
        auto now = cardNow = new QHBoxLayout;
        now->setSpacing(12);
        now->addWidget(meter = new Meter, 1);
        now->addWidget(off = btn("Turn off", "off"));
        off->setToolTip("Switches the output off or stops the running task");
        bottom->addLayout(now);
        auto small = cardSmall = new QHBoxLayout;
        small->addWidget(measured = text(""));
        small->addWidget(countText = text(""), 1);
        countText->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        countText->setWordWrap(true);
        bottom->addLayout(small);
        main->addWidget(note = text(""));
        note->setWordWrap(true);
        note->setMinimumHeight(36);
        auto side = card(body, 1);
        auto choice = new QHBoxLayout;
        choice->addWidget(text("History", "section"));
        choice->addStretch();
        auto span = new ProgramField;
        span->setAccessibleName("Time span");
        for (const auto &s : History::spans)
            span->addItem(s.name);
        choice->addWidget(span);
        side->addLayout(choice);
        history = new History;
        history->gap = int(gap());
        auto which = new QHBoxLayout;
        which->setSpacing(7);
        const int visible = settings->value("history/shown", 0b1111).toInt();
        for (int c = 0; c < History::Channels; c++) {
            auto b = btn(History::name(c), "channel");
            b->setCheckable(true);
            b->setChecked(visible >> c & 1);
            history->show(c, b->isChecked());
            connect(b, &QPushButton::toggled, this, [this, c](bool on) {
                history->show(c, on);
                int all = 0;
                for (int i = 0; i < History::Channels; i++)
                    all |= history->shows(i) << i;
                settings->setValue("history/shown", all);
            });
            which->addWidget(b);
        }
        which->addStretch();
        side->addLayout(which);
        side->addWidget(history, 1);
        if (!measures())
            history->empty = "No measurements in the lab";
        history->zoomed = [span](int i) { span->setCurrentIndex(i); };
        connect(span, &QComboBox::currentIndexChanged, this, [this](int i) {
            history->setSpan(i);
            settings->setValue("history/span", i); // in a group of its own, away from the presets
        });
        span->setCurrentIndex(qBound(0, settings->value("history/span", 1).toInt(), span->count() - 1));
        history->setSpan(span->currentIndex());
        origin = QDateTime::currentMSecsSinceEpoch();
        uptime.start();
        if (!offline || (testing && simulated))
            loadSession();
        connect(battery, &QComboBox::currentIndexChanged, this, [this](int c) { choose(draft.mode, c); });
        auto change = [this] {
            draft.cells = cells->currentData().toInt();
            draft.target = target->currentData().toInt();
            draft.current = current->currentData().toInt();
            profiles->setCurrentIndex(0);
            message("Not on the charger yet. Choose Set or Start.");
            refresh();
        };
        for (auto combo : {cells, target, current})
            connect(combo, &QComboBox::currentIndexChanged, this, change);
        connect(profiles, &QComboBox::activated, this, [this](int i) { loadPreset(i); });
        connect(save, &QPushButton::clicked, this, [this] {
            bool ok = false;
            auto s =
                QInputDialog::getText(this, "Save preset", "Name on this PC", QLineEdit::Normal, {}, &ok);
            if (ok)
                storePreset(s);
        });
        connect(remove, &QPushButton::clicked, this, [this] {
            auto name = profiles->currentText();
            if (profiles->currentIndex() > 0 &&
                QMessageBox::question(this, "Delete preset", "Delete “" + name + "” from this PC?",
                                      QMessageBox::Yes | QMessageBox::Cancel,
                                      QMessageBox::Cancel) == QMessageBox::Yes) {
                settings->remove(name);
                settings->sync();
                profileNames();
                refresh();
            }
        });
        connect(reload, &QPushButton::clicked, this, [this] {
            if (free())
                reread = true;
        });
        connect(reset, &QPushButton::clicked, this, [this] { open(); });
        if (where)
            connect(where, &QPushButton::clicked, this, [this] {
                confirming = true; // sends nothing new while the question is open
                refresh();
                const bool changed = q6::Link::choose(this);
                confirming = false;
                if (changed)
                    open();
                else
                    refresh();
            });
        connect(apply, &QPushButton::clicked, this, [this] { set(); });
        connect(start, &QPushButton::clicked, this, [this] { turnOn(); });
        connect(off, &QPushButton::clicked, this, [this] {
            stopTest("Stopped here.", false);
            request({Act::Off, {}});
        });
        profileNames();
        Theme::follow(this, [this, look, sheet] {
            setStyleSheet(Theme::css(sheet));
            look->setText(Theme::other());
            testNotes->setStyleSheet(Theme::css("color:#a8491a;font-weight:600;"));
            message(note->text(), warned);
            refresh();
        });
    }
    void stopLab() {
        if (lab.state() != QProcess::NotRunning) {
            lab.closeWriteChannel();
            if (!lab.waitForFinished(400)) {
                lab.kill();
                lab.waitForFinished();
            }
        }
        if (lab.isOpen())
            lab.readAllStandardOutput();
        input.clear();
    }
    void clear() {
        busy = loading = confirming = filed = reread = leaving = toOverview = false;
        order.reset();
        queued.reset();
        view.reset();
        reading = {};
        seen = false;
    }
    void fail(QString why) {
        if (closed)
            return;
        bool unsure = linked() && (view->active() || order);
        if (test.running() && (!offline || testing) && !held)
            held = now();
        away |= counting;
        closed = true;
        poll.stop();
        timeout.stop();
        usb.close();
        clear();
        refresh();
        message(why + (unsure && !offline ? " The output may still be on. Check the charger." : "") +
                    (held ? " Trying again every few seconds." : ""),
                true);
        if (held)
            retry.start(5000);
        if (testing) {
            std::fprintf(stderr, "Lab test step %d: %s\n", step, qUtf8Printable(why));
            QCoreApplication::exit(1);
        }
    }
    void open() {
        closed = true;
        poll.stop();
        timeout.stop();
        retry.stop();
        usb.close();
        stopLab();
        closed = false;
        clear();
        loading = true;
        refresh();
        catalogIndex = 0;
        try {
            if (offline) {
                QString python = qEnvironmentVariable("Q6_PYTHON");
#ifdef _WIN32
                auto local = sourceDir() + "/.venv/Scripts/python.exe", common = QString("python");
#else
                auto local = QDir::homePath() + "/.local/share/rea-tools/pwntools-venv/bin/python",
                     common = QString("python3");
#endif
                if (python.isEmpty())
                    python = QFileInfo::exists(local) ? local : common;
                lab.setProcessChannelMode(QProcess::ForwardedErrorChannel);
                QStringList options{"-B", sourceDir() + "/q6/extension/emulate.py", model, "--stdio"};
                if (simulated)
                    options << "--battery" << QString::number(simulated);
                lab.start(python, options);
            } else
                usb.open();
            message("Checking the charger…");
            send(Link, q6::request(Op::Link));
        } catch (const std::exception &e) {
            fail(e.what());
        }
    }
    void send(Stage next, Bytes data) {
        if (closed || busy)
            return;
        stage = next;
        busy = true;
        try {
            auto msg = frame(data);
            if (offline) {
                if (lab.write(msg) != 64)
                    throw std::runtime_error("Emulator input unavailable.");
                timeout.start(3000);
            } else
                usb.send(msg);
        } catch (const std::exception &e) {
            fail(e.what());
        }
    }
    void ask(Act act, const Order &o = {}) {
        asked = act;
        send(State, command(act, act == Act::Status ? 0 : seq, o.plan, o.on));
    }
    // Choose the next message whenever the line is free.
    void next() {
        if (closed || busy)
            return;
        if (loading) {
            send(Catalog, programTable(catalogIndex));
            return;
        }
        if (queued && (!order || queued->act == Act::Off)) {
            order = std::exchange(queued, std::nullopt);
            filed = false;
            since.start();
        }
        if (order && !filed) {
            seq = (view->seq + 1) & 255;
            ask(order->act, *order);
        } else if (reread && !order) {
            reread = false;
            loading = true;
            catalogIndex = 0;
            next();
        } else
            ask(Act::Status);
        refresh();
    }
    void request(Order o) {
        if (!linked() || (queued && queued->act == Act::Off))
            return;
        queued = o;
        message(o.act == Act::Off ? "Turning off…" : o.on ? "Starting…" : "Setting…");
        poll.stop();
        next();
        refresh();
    }
    void set() {
        dcVoltage->interpretText();
        dcCurrent->interpretText();
        if (canSet())
            request({Act::Set, draft, draft.dc() && view->supply()});
    }
    bool agree(QString heading, QString text) {
        if (testing)
            return true;
        confirming = true;
        refresh();
        bool ok = QMessageBox::warning(this, heading, text, QMessageBox::Ok | QMessageBox::Cancel,
                                       QMessageBox::Cancel) == QMessageBox::Ok;
        confirming = false;
        refresh();
        return ok;
    }
    void turnOn() {
        dcVoltage->interpretText();
        dcCurrent->interpretText();
        if (!canStart())
            return;
        const Plan p = draft;
        const bool noLead = view->noLead && p.lithium();
        if (p.dc()) {
            if (reading.pack >= 1000 &&
                !agree("Voltage at the output",
                       QString("The charger already measures %1 at its output. Disconnect any battery "
                               "before you turn on DC Power.\n\nTurn on %2, %3 limit?")
                           .arg(Plan::volts(reading.pack), Plan::volts(p.target), Plan::amps(p.current))))
                return;
        } else if (!agree("Start " + Plan::task(p.mode),
                          p.describe() +
                              (noLead ? "\n\nNo balance lead is connected. The charger can then not balance "
                                        "or check the single cells, and it cannot count them. Make sure that "
                                        "the cell count is right."
                                      : "") +
                              "\n\nCheck these values against the battery label. Stay with the charger."))
            return;
        if (!canStart()) {
            message("The charger changed in the meantime. Nothing was started.", true);
            return;
        }
        request({Act::Set, p, true, noLead});
    }
    void finish(QString why, bool warning = false) {
        order.reset();
        message(why, warning);
        if (warning)
            stopTest(why, true);
        if (std::exchange(leaving, false) && !warning)
            QTimer::singleShot(0, this, &QWidget::close);
        if (testing && warning)
            fail(why);
    }
    // Follow the current order until the charger shows its effect.
    void track() {
        const auto s = *view;
        const auto o = *order;
        const auto ms = since.elapsed();
        if (!filed && s.seq != seq) { // an earlier request is still waiting
            if (ms > 4000)
                finish("The charger did not take the request.", true);
            return;
        }
        filed = true;
        if (s.seq != seq) {
            finish("Another program controls the charger.", true);
            return;
        }
        switch (s.result) {
        case Status::Waiting:
            if (ms > 6000)
                finish("The charger does not respond to the request. Use its keys.", true);
            return;
        case Status::Done:
            break;
        case Status::Invalid:
            finish(o.plan.recent() ? "The charger refused these values. Its firmware package is older than this app. Li-ion above "
                                     "4.10 V, NiMH/Cd and ULiHV need the current one."
                                   : "The charger refused these values.",
                   true);
            return;
        case Status::Busy:
            finish("The charger is busy. Turn it off first.", true);
            return;
        case Status::Screen:
            finish(o.act == Act::Confirm
                       ? "The charger no longer asks for confirmation. Nothing was started."
                   : !s.error().isEmpty() ? s.error()
                       : "The charger shows a start-up, test or calibration screen. Leave it on the charger first.",
                   true);
            return;
        case Status::Changed:
            finish(s.found && s.found != o.plan.cells
                       ? QString("The charger counts %1 cells, not %2. Nothing was started.").arg(s.found).arg(o.plan.cells)
                       : "The charger changed these settings. Nothing was started. It now has: " + s.task.describe(),
                   true);
            return;
        default:
            finish(s.error().isEmpty() ? "The charger did not carry out the request in time. Nothing was started."
                                       : "Nothing was started. " + s.error(),
                   true);
            return;
        }
        if (o.act == Act::Off) {
            if (!s.active())
                finish("Output is off.");
            else if (ms > 5000)
                finish("The charger still reports an active task. Stop it on the charger.", true);
            return;
        }
        if (!o.on) {
            store(o.plan);
            finish(o.plan.dc() ? "Set to " + Plan::volts(o.plan.target) + ", " + Plan::amps(o.plan.current) + " limit. Output is off."
                               : "Set on the charger. Nothing was started.");
            return;
        }
        if (s.question()) {
            if (o.act == Act::Confirm)
                return; // answered, wait for the start
            order = Order{Act::Confirm, o.plan, true, o.noLead};
            filed = false;
            since.start();
            if (!o.noLead && test.running()) {
                order.reset();
                stopTest("The charger finds no balance lead.", true);
            } else if (!o.noLead) {
                order.reset();
                QTimer::singleShot(0, this, [this, p = o.plan] {
                    bool ok = agree("No balance lead",
                                    p.describe() + "\n\nThe charger finds no balance lead. It cannot check the "
                                                   "single cells. Start anyway?");
                    request(ok ? Order{Act::Confirm, p, true, true} : Order{Act::Off, {}});
                });
            }
            return;
        }
        if (!s.error().isEmpty())
            finish("Not started. " + s.error(), true);
        else if (s.running && !s.wanted) {
            store(o.plan);
            finish(o.plan.dc() ? "Output is on at " + Plan::volts(o.plan.target) + ", " + Plan::amps(o.plan.current) + " limit."
                               : Plan::task(o.plan.mode) + " started.");
        } else if (ms > 8000)
            finish("The charger did not start. Check its display.", true);
    }
    // Keep the list on the left in step without reading every table again.
    void store(const Plan &p) {
        if (p.dc()) {
            savedDC = p;
            return;
        }
        catalog[p.chemistry][p.mode] = p;
        for (auto &row : catalog)
            for (int m = 0; m < 3; m++)
                if ((m == 1) == (p.mode == 1)) // charge and storage share one current
                    row[m].current = p.current;
    }
    void receive(Bytes report) {
        if (closed)
            return;
        try {
            require(busy, "Unexpected USB traffic.");
            busy = false;
            timeout.stop();
            auto p = decode(report);
            switch (stage) {
            case Link:
                parse(Op::Link, p, reading);
                send(Model, q6::request(Op::Model));
                return;
            case Model:
                parse(Op::Model, p, reading);
                next();
                return;
            case Catalog:
                table(p);
                return;
            case State:
            {
                bool first = !view;
                view = Status::parse(p, asked);
                if (first && (view->supply() || (view->page == 12 && view->sub == 5)))
                    populate(view->supply() ? view->task : view->dc);
            }
                if (order)
                    track();
                else if (view->supply() || view->dc.valid())
                    savedDC = view->supply() ? view->task : view->dc;
                if (closed)
                    return;
                refresh();
                if (order || queued)
                    poll.start(offline ? 2 : 40);
                else if (reading.older)
                    send(Supply, command(Act::Meter));
                else
                    send(Amps, q6::request(Op::Task));
                return;
            case Amps:
                parse(Op::Task, p, reading);
                send(Volts, q6::request(Op::Pack));
                return;
            case Volts:
                parse(Op::Pack, p, reading);
                send(Supply, q6::request(Op::Input));
                return;
            case Supply:
                if (reading.older)
                    parseMeter(p, reading);
                else
                    parse(Op::Input, p, reading);
                simulatedTime += simulated * 1000;
                if (measures())
                    record();
                // The cells tell which one is empty first. On the Q6nano this query cuts off a playing tone.
                if (test.running() && view->running && !view->finished() && now() - cellsAt >= 5000) {
                    cellsAt = now();
                    send(Cells, q6::request(Op::Cells));
                    return;
                }
                settle();
                return;
            case Cells: {
                Reading r = reading;
                parse(Op::Cells, p, r);
                reading.cells = r.cells; // the current in this reply has no direction
                settle();
                return;
            }
            }
        } catch (const std::exception &e) {
            fail(e.what());
        }
    }
    void record() {
        const bool on = (view->running && !view->finished()) || view->dcOn;
        const int mode = view->dcOn ? 3 : view->task.mode;
        const Plan &running = view->dcOn ? view->dc : view->task;
        const History::Sample sample{now(), reading.pack, reading.current, reading.temperature, on ? mode : -1};
        if (!earlier.empty())
            history->restore(std::exchange(earlier, {}));
        history->add(sample);
        if (lock)
            History::pack(unsaved, sample);
        if (std::exchange(away, false) && counting) {
            if (on && mode == counted && running == ran)
                count.resume(mode == 1);
            else { // it ended while the app was closed
                count.lose(now());
                counting = false;
            }
        }
        if (on)
            ran = running;
        if (on && (!counting || mode != counted)) {
            count = {};
            count.partial = !seen;
            counted = mode;
            untilEmpty.begin(view->task, seen ? resting : 0, test.running() ? test.setup.nominal : 0);
        }
        if (on) {
            count.add(now(), reading.current, reading.pack, gap());
            if (mode == 1 && !count.missed)
                untilEmpty.add(now(), count.charge, reading.current, reading.pack);
            else
                untilEmpty = {}; // charge is missing in the sum
        } else
            resting = reading.pack;
        counting = on;
        seen = true;
        if (lock && !testing && now() - savedAt >= 10000)
            saveSession();
    }
    QString sessionFile(const char *name) const { return QFileInfo(settings->fileName()).absolutePath() + "/" + name; }
    // Readings go to the end of one file, the state of the test and the counters replace a small second one.
    void saveSession() {
        if (!lock)
            return;
        savedAt = now();
        QFile readings(sessionFile("history.bin"));
        if (!unsaved.isEmpty()) {
            const bool large = readings.size() > 8000000;
            if (large && earlier.empty())
                unsaved = history->packed();
            if (readings.open(large ? QIODevice::WriteOnly : QIODevice::WriteOnly | QIODevice::Append) && readings.write(unsaved) == unsaved.size())
                unsaved.clear();
            if (unsaved.size() > 1000000) // the disk refuses them
                unsaved.clear();
        }
        const BatteryTest &t = kept ? *kept : test;
        QJsonObject o{{"version", 1}, {"at", double(kept ? keptAt : savedAt)}, {"count", count.save()}, {"counting", counting},
                      {"counted", counted}, {"ran", ran.save()}, {"resting", resting}, {"remaining", untilEmpty.save()},
                      {"curveStart", double(curveStart)}};
        if (t.running()) {
            o["test"] = t.save();
            o["curve"] = kept ? keptCurve : curve ? QFileInfo(*curve).fileName() : QString();
        }
        QSaveFile file(sessionFile("session.json"));
        if (file.open(QIODevice::WriteOnly)) {
            file.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
            file.commit();
        }
    }
    void loadSession() {
        QDir().mkpath(sessionFile(""));
        lock = std::make_unique<QLockFile>(sessionFile("session.lock"));
        lock->setStaleLockTime(0); // only a program that is gone loses it
        if (!lock->tryLock(0)) {
            lock.reset();
            return;
        }
        QFile file(sessionFile("session.json"));
        QJsonObject o;
        if (file.open(QIODevice::ReadOnly))
            o = QJsonDocument::fromJson(file.readAll()).object();
        if (o["version"].toInt() == 1) {
            const qint64 at = qint64(o["at"].toDouble());
            if (!simulated && at >= origin) // the clock was set back
                origin = at + 1;
            count = Count::load(o["count"]);
            counting = o["counting"].toBool();
            counted = o["counted"].toInt(-1);
            ran = Plan::load(o["ran"]);
            resting = o["resting"].toInt();
            untilEmpty = Remaining::load(o["remaining"].toObject());
            curveStart = qint64(o["curveStart"].toDouble());
            away = true;
            if (const auto t = BatteryTest::load(o["test"].toObject()); t.running()) {
                kept = t;
                keptAt = at;
                keptCurve = QFileInfo(o["curve"].toString()).fileName();
            }
        }
        QFile readings(sessionFile("history.bin"));
        if (readings.open(QIODevice::ReadOnly)) {
            earlier = History::unpack(readings.readAll(), now() + 1);
            readings.close();
            QByteArray all; // without what is too old, and without a torn end
            for (const auto &s : earlier)
                History::pack(all, s);
            QSaveFile clean(readings.fileName());
            if (clean.open(QIODevice::WriteOnly)) {
                clean.write(all);
                clean.commit();
            }
        }
    }
    // The app was closed during a battery test. Go on only if the user says that it is the same battery.
    void offerTest() {
        const auto end = qScopeGuard([this] { offering = false; }); // readings go on while the question is open
        if (!kept || !linked())
            return;
        bool yes = true;
        if (kept->fits(*view) && !testing) {
            confirming = true;
            refresh();
            const qint64 minutes = qMax<qint64>(0, now() - keptAt) / 60000;
            const auto name = kept->setup.name;
            yes = QMessageBox::question(
                      this, "Battery test",
                      QString("The battery test%1 (%2 %3S) was interrupted %4 ago.\n\n%5\n\n"
                              "Go on only if the same battery is still connected. Continue the test?")
                          .arg(name.isEmpty() ? "" : " of " + name, Plan::battery(kept->setup.charge.chemistry))
                          .arg(kept->setup.charge.cells)
                          .arg(minutes < 1     ? QString("less than a minute")
                               : minutes < 120 ? QString("%1 min").arg(minutes)
                                               : QString("%1 h").arg(minutes / 60),
                               view->running && !view->finished() ? "The charger is still at it: " + view->task.describe()
                                                                  : "The next step starts right after that."),
                      QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
            confirming = false;
            if (!linked()) { // ask again after the next connection
                refresh();
                return;
            }
        }
        const bool fits = kept->fits(*view);
        test = *kept;
        kept.reset();
        if (!keptCurve.isEmpty()) {
            curve = std::make_unique<QFile>(testDir() + "/" + keptCurve);
            if (!curve->open(QIODevice::Append | QIODevice::Text))
                curve.reset();
        }
        showPage(true);
        test.resume(now(), *view);
        if (yes && fits) {
            cellsAt = curveAt = -1000000000;
            keepAwake(true);
            message("The battery test goes on.");
            stepTest();
            saveSession();
            if (queued)
                next();
        } else {
            test.stop(yes ? "Something else happened on the charger in the meantime."
                          : "Not continued after an interruption.");
            endTest();
        }
        refresh();
    }
    // Connected again during a battery test. A short pause is no different from a slow reply. After a longer one, or
    // if the charger does something else, it is treated like a restart of the app.
    void goOn() {
        const qint64 at = *held;
        held.reset();
        if (now() - at < 300000 && test.fits(*view)) {
            test.resume(now(), *view);
            message("Connected again. The battery test goes on.");
            return;
        }
        kept = std::exchange(test, {});
        keptAt = at;
        keptCurve = curve ? QFileInfo(*curve).fileName() : QString();
        curve.reset();
    }
    // One round of readings is complete.
    void settle() {
        if (held)
            goOn();
        if (kept && !std::exchange(offering, true))
            QTimer::singleShot(0, this, [this] { offerTest(); });
        stepTest();
        refresh();
        if (queued)
            next();
        else if (testing)
            simulated ? batteryLabTest() : labTest();
        else
            poll.start(simulated ? 20 : view->moving ? 150 : 400);
    }
    void table(const Bytes &p) {
        require(p.size() == 23 && p.startsWith(hex("b7513602")) && byte(p, 4) == 0x40 + catalogIndex,
                "Unexpected program table.");
        for (int m = 0; m < 3; m++)
            catalog[catalogIndex][m] =
                Plan{m, catalogIndex, byte(p, 6), word(p, 7 + 4 * m), word(p, 9 + 4 * m)}.rounded();
        savedDC = {3, 0, 0, word(p, 19), word(p, 21)};
        if (++catalogIndex < 7) {
            next();
            return;
        }
        loading = false;
        bool first = !view;
        lastBattery = catalog[byte(p, 5) < 7 ? byte(p, 5) : 1][0];
        message(offline ? "This lab runs the real charger software without a charger. PC presets are separate."
                        : "Connected. You do not need to press anything on the charger.");
        profiles->setCurrentIndex(0);
        if (!test.running())
            testChoices();
        populate(!first && draft.dc() ? savedDC : lastBattery);
        next();
    }
    // The charger keeps going when this window closes, so ask first.
    void closeEvent(QCloseEvent *event) override {
        askToClose(event);
        if (event->isAccepted()) {
            saveSession();
            lock.reset(); // the next window takes over
        }
        if (!event->isAccepted())
            toOverview &= leaving; // it closes as soon as the output is off
        else if (toOverview) {     // both windows need the connection for themselves
            toOverview = false;
            retry.stop();
            poll.stop();
            timeout.stop();
            usb.close();
            closed = true;
            overview();
        }
    }
    void askToClose(QCloseEvent *event) {
        if (test.running() && !confirming && linked() && lock) {
            confirming = true;
            QMessageBox box(QMessageBox::Question, "Battery test",
                            (view->running && !view->finished() ? "The charger goes on with this step and ends it by itself:\n" + view->task.describe()
                                                                : QString("The next step waits until then.")) +
                                "\n\nThe test goes on when you open this window again. Until then no new step starts, so "
                                "an empty battery stays empty. Time without readings can make the result less accurate.",
                            QMessageBox::Cancel, this);
            const auto later = box.addButton("Close, continue later", QMessageBox::AcceptRole);
            const auto stop = box.addButton("Stop test", QMessageBox::DestructiveRole);
            box.setDefaultButton(QMessageBox::Cancel);
            box.exec();
            confirming = false;
            if (box.clickedButton() == later)
                return;
            if (box.clickedButton() == stop) {
                stopTest("The window was closed.", false);
                if (!linked() || !view->active())
                    return;
                request({Act::Off, {}});
                leaving = true;
            }
            event->ignore();
            refresh();
            return;
        }
        if (test.running() && !confirming && linked() && !view->active()) { // resting, nothing is on
            confirming = true;
            const bool stay = QMessageBox::question(this, "Battery test", "The battery test is not finished. Close anyway?",
                                                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes;
            confirming = false;
            if (stay) {
                event->ignore();
                refresh();
                return;
            }
            stopTest("The window was closed.", false);
        }
        if (offline || !linked() || !view->active() || view->finished())
            return;
        event->ignore();
        if (confirming || leaving)
            return;
        confirming = true;
        auto choice = QMessageBox::warning(
            this, "Output is on", view->describe() + "\n\nTurn it off before closing? Choose No to leave it on.",
            QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
        confirming = false;
        if (choice == QMessageBox::No)
            event->accept();
        else if (choice == QMessageBox::Yes) {
            stopTest("The window was closed.", false);
            request({Act::Off, {}});
            leaving = true;
        }
        refresh();
    }
    // The whole battery test on the emulated charger with a simulated battery: 3 cells, the weakest has 400 mAh.
    void batteryLabTest() {
        auto expect = [](bool ok, const char *why) { require(ok, why); };
        if (step == 0) {
            step++;
            expect(lock && !kept && earlier.empty(), "The files for a restart are not new.");
            testMode->click();
            testName->setText("Lab");
            testNominal->setValue(500);
            testAfter->setCurrentIndex(testAfter->findData(0));
            testCharge->setCurrentIndex(testCharge->findData(1000));
            testDischarge->setCurrentIndex(testDischarge->findData(500));
            expect(testStart->isEnabled() && testSetup().discharge == Plan{1, 1, 3, 3300, 500}, "Test setup failed.");
            testStart->click();
            expect(test.running() && !modes[0]->isEnabled(), "Test did not begin.");
            return;
        }
        if (step == 1 && test.charged.charge > 5) { // break it off while the battery charges
            step++;
            expect(view->running && off->text() == "Stop test", "The first charge did not start.");
            off->click();
            expect(!test.running(), "The test went on after Stop.");
            return;
        }
        if (step == 2) {
            if (!order && !queued && !view->active()) {
                step++;
                expect(test.step() == BatteryTest::Failed && !QFile::exists(testDir() + "/battery-tests.csv"), "Stop failed.");
                testStart->click();
                expect(test.running(), "The second test did not begin.");
            } else if (!busy)
                poll.start(1);
            return;
        }
        if (step == 3 && test.discharged.charge > 150) { // as if the app was closed for a minute
            step++;
            before = {test.discharged.charge, qsizetype(history->size())};
            expect(test.step() == BatteryTest::Discharge && counting, "No discharge to interrupt.");
            saveSession();
            lock.reset();
            curve.reset();
            history->clear();
            test = {}, count = {}, untilEmpty = {};
            counting = seen = false;
            simulatedTime += 60000;
            loadSession();
            expect(lock && kept && counting && qsizetype(earlier.size()) == before.second, "The interrupted test was not found.");
            expect(kept->discharged.charge == before.first && untilEmpty.possible(), "The interrupted test has changed.");
        }
        if (step == 4 && test.running()) {
            step++;
            expect(!kept && curve && curve->isOpen() && qsizetype(history->size()) > before.second, "The test does not go on.");
        }
        if (step == 5 && test.step() == BatteryTest::Discharge && test.discharged.charge > 250) { // a short loss of the connection
            step++;
            held = now(), away = true;
            simulatedTime += 20000;
        }
        if (step == 6 && !held && test.running()) {
            step++;
            expect(test.step() == BatteryTest::Discharge && test.discharged.bridged >= 80000, "The test did not outlast a lost connection.");
        }
        if (test.running() || kept) {
            if (!order && !queued && !busy)
                poll.start(1);
            return;
        }
        expect(step == 7 && test.discharged.bridged >= 80000 && !test.discharged.missed, "The pause was not filled in.");
        expect(test.step() == BatteryTest::Done && !view->active(), qUtf8Printable("Test broke off: " + test.problem));
        grab().save("q6-battery-test-preview.png");
        const auto w = test.weakest();
        std::printf("Measured %.0f of 400 mAh, %.0f mOhm, lowest cell %d, %d mV spread, %.0f %% recovered\n",
                    test.discharged.charge, test.resistance.value_or(0), w ? w->first + 1 : 0, w ? w->second : 0,
                    test.efficiency().value_or(0));
        expect(test.discharged.charge > 370 && test.discharged.charge < 400 && test.verdict() == "Worn", "Wrong capacity.");
        expect(test.resistance && *test.resistance > 130 && *test.resistance < 250, "Wrong resistance.");
        expect(w && w->first == 2 && test.efficiency() && qAbs(*test.efficiency() - 100) < 5, "Wrong evaluation.");
        QFile list(testDir() + "/battery-tests.csv");
        expect(list.open(QIODevice::ReadOnly) && list.readAll().count('\n') == 2, "Result was not saved.");
        testLabel->click();
        auto labels = static_cast<LabelDialog *>(findChild<QDialog *>());
        expect(labels && labels->ready(), "No label for the result.");
        labels->grab().save("q6-label-preview.png");
        std::puts("Battery test on the simulated battery passed");
        QCoreApplication::exit(0);
    }
    void labTest() {
        auto expect = [](bool ok, const char *why) { require(ok, why); };
        const auto s = *view;
        switch (step++) {
        case 0:
            expect(s.page == 11 && !s.active() && draft == Plan{0, 1, 6, 4200, 5000}, "Initial state mismatch.");
            modes[1]->click();
            expect(draft == Plan{1, 1, 6, 3300, 500} && start->isEnabled(), "Discharge lookup failed.");
            modes[2]->click();
            battery->setCurrentIndex(2);
            cells->setCurrentIndex(2);
            target->setCurrentIndex(target->findData(3690));
            current->setCurrentIndex(current->findData(1000));
            storePreset("My storage");
            modes[0]->click();
            profiles->setCurrentIndex(1);
            loadPreset(1);
            expect(draft == Plan{2, 2, 3, 3690, 1000}, "Preset mismatch.");
            apply->click(); // from the home screen, without any key
            break;
        case 1:
            expect(s.task == Plan{2, 2, 3, 3690, 1000} && !s.active() && catalog[2][2] == s.task, "Set failed.");
            grab().save("q6-program-preview.png");
            start->click();
            break;
        case 2:
            expect(s.running && s.task == Plan{2, 2, 3, 3690, 1000} && !apply->isEnabled() && !start->isEnabled() &&
                       off->isEnabled() && off->text() == "Stop",
                   "Start failed.");
            off->click();
            break;
        case 3:
            expect(!s.active() && start->isEnabled(), "Stop failed.");
            modes[3]->click();
            expect(draft == Plan{3, 0, 0, 24000, 5000} && !batteryPanel->isVisible(), "DC lookup failed.");
            dcVoltage->setValue(31);
            dcCurrent->setValue(6);
            expect(draft == Plan{3, 0, 0, 30000, 5000}, "DC upper limits failed.");
            dcVoltage->setValue(0);
            dcCurrent->setValue(0);
            expect(draft == Plan{3, 0, 0, 2000, 200}, "DC lower limits failed.");
            dcVoltage->setValue(5.1);
            dcCurrent->setValue(1);
            storePreset("Bench supply");
            apply->click();
            break;
        case 4:
            expect(s.dc == Plan{3, 0, 0, 5100, 1000} && !s.active(), "DC set failed.");
            start->click();
            break;
        case 5: {
            expect(s.supply() && s.dcOn && s.task == Plan{3, 0, 0, 5100, 1000} && apply->isEnabled(), "DC on failed.");
            // Type 12 and press Enter, as a user would
            auto line = dcVoltage->findChild<QLineEdit *>();
            line->selectAll();
            for (auto [key, text] : {std::pair{Qt::Key_1, "1"}, {Qt::Key_2, "2"}, {Qt::Key_Return, "\r"}})
                for (auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
                    QKeyEvent event(type, key, Qt::NoModifier, text);
                    QCoreApplication::sendEvent(dcVoltage, &event);
                }
            break;
        }
        case 6:
            if (s.moving) {
                --step;
                break;
            }
            expect(s.supply() && s.task == Plan{3, 0, 0, 12000, 1000}, "Live change failed.");
            grab().save("q6-dc-preview.png");
            off->click();
            break;
        case 7:
            expect(!s.active() && start->isEnabled() && live->text() == "Output off", "Turning off failed.");
            start->click();
            off->click(); // an immediate second thought wins
            break;
        case 8:
            expect(!s.active(), "Off did not replace the start request.");
            reread = true;
            break;
        case 9:
            expect(draft == Plan{3, 0, 0, 12000, 1000} && catalog[2][2] == Plan{2, 2, 3, 3690, 1000}, "Reading back failed.");
            std::puts("Direct set, start, stop, DC on, live change, off, presets and tables passed");
            QCoreApplication::exit(0);
            return;
        }
        if (!order && !queued)
            poll.start(5);
    }

  public:
    void offerOverview(std::function<void()> show) {
        overview = show;
        all->show();
    }
    Program(bool inLab, bool automatic, QString model = "Q6nanoB", int simulated = 0)
        : offline(inLab), testing(automatic), model(model), simulated(simulated) {
        if (testing && (!offline || !scratch.isValid()))
            qFatal("Lab tests require isolated offline settings");
        if (testing)
            settings = std::make_unique<QSettings>(scratch.filePath("test.ini"), QSettings::IniFormat);
        else
            settings = std::make_unique<QSettings>(QSettings::IniFormat, QSettings::UserScope, "Q6Control",
                                                   offline ? "LabPresets" : "DevicePresets");
        layoutUi();
        populate({0, 1, 0, 0, 0}); // the output card is part of the usual height
        resize(1290, sizeHint().height());
        populate({0, 1, 0, 0, 0});
        poll.setSingleShot(true);
        retry.setSingleShot(true);
        connect(&retry, &QTimer::timeout, this, [this] {
            if (closed && held && confirming)
                retry.start(5000);
            else if (closed && held)
                open();
        });
        timeout.setSingleShot(true);
        connect(&poll, &QTimer::timeout, this, [this] { next(); });
        connect(&timeout, &QTimer::timeout, this, [this] { fail("Emulator timed out."); });
        usb.reply = [this](Bytes p) { receive(p); };
        usb.fail = [this](QString s) {
            fail(stage == Catalog && catalogIndex == 0
                     ? QString("This charger’s firmware has no direct USB control. ") +
                           (reading.older ? "For the Q6nano see q6/extension/README.md."
                                          : "Install Q6nanoB-v1.2.0.11-usb2.fwd first.")
                     : s);
        };
        connect(&lab, &QProcess::readyReadStandardOutput, this, [this] {
            input += lab.readAllStandardOutput();
            while (input.size() >= 64) {
                auto p = input.left(64);
                input.remove(0, 64);
                receive(p);
            }
        });
        connect(&lab, &QProcess::errorOccurred, this, [this] { fail(lab.errorString()); });
        connect(&lab, &QProcess::finished, this,
                [this] { fail("Emulator stopped. Check Python and Unicorn 2.1.2."); });
        QTimer::singleShot(0, this, [this] { open(); });
        if (testing)
            QTimer::singleShot(simulated ? 100000 : 20000, this, [this] { fail(QString("Lab test timed out at step %1.").arg(step)); });
    }
    ~Program() override {
        saveSession();
        keepAwake(false);
        closed = true;
        lab.disconnect(this);
        stopLab();
    }
};
} // namespace q6
