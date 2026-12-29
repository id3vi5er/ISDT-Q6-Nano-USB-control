#include "core.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace q6 {
Payload payload(std::initializer_list<uint8_t> bytes) {
    Payload p;
    std::copy(bytes.begin(), bytes.end(), p.d);
    p.n = int(bytes.size());
    return p;
}

bool encode(const Payload &p, bool reply, uint8_t *report) {
    std::memset(report, 0, reportSize);
    uint8_t raw[64];
    int n = 0;
    if (p.n < 1 || p.n > 58)
        return false;
    raw[n++] = reply ? 0x21 : 0x12;
    raw[n++] = uint8_t(p.n);
    std::memcpy(raw + n, p.d, p.n);
    n += p.n;
    uint8_t sum = 0;
    for (int i = 0; i < n; i++)
        sum += raw[i];
    raw[n++] = sum;
    int k = 3;
    for (int i = 0; i < n; i++) {
        if (k + (raw[i] == 0xaa) >= reportSize)
            return false;
        report[k++] = raw[i];
        if (raw[i] == 0xaa)
            report[k++] = 0xaa;
    }
    report[0] = reply ? 2 : 1;
    report[1] = uint8_t(reply ? k : k - 2); // only replies count the two header bytes
    report[2] = 0xaa;
    return true;
}

bool decode(const uint8_t *report, bool reply, Payload &p) {
    const int end = report[1] + (reply ? 0 : 2);
    if (report[0] != (reply ? 2 : 1) || report[2] != 0xaa || end < 7 || end > reportSize)
        return false;
    uint8_t raw[64];
    int n = 0;
    for (int i = 3; i < end; i++) {
        raw[n++] = report[i];
        if (report[i] == 0xaa && (++i >= end || report[i] != 0xaa))
            return false;
    }
    if (n < 4 || raw[0] != (reply ? 0x21 : 0x12) || raw[1] != n - 3 || n - 3 > int(sizeof p.d))
        return false;
    uint8_t sum = 0;
    for (int i = 0; i < n - 1; i++)
        sum += raw[i];
    if (sum != raw[n - 1])
        return false;
    p = {};
    p.n = n - 3;
    std::memcpy(p.d, raw + 2, p.n);
    return true;
}

const char *Status::error() const {
    if (page == 3)
        return sub == 3 ? "Eingangsspannung zu hoch" : "Akku verpolt";
    if (page != 18)
        return nullptr;
    switch (sub) {
    case 1: return "Balanceranschluss fehlerhaft";
    case 2: return "Falscher Akkutyp";
    case 3:
    case 23: return "Akkuspannung zu niedrig";
    case 4: return "Akku verpolt";
    case 5:
    case 6:
    case 25: return "Vom Lader nicht unterstützt. Für DC-Betrieb das Balancerkabel abziehen";
    case 7: return "Zellenspannung fehlerhaft";
    case 8: return "Eingangsspannung zu niedrig";
    case 9: return "Eingangsspannung zu hoch";
    case 10: return "Überstrom am Ausgang";
    case 11: return "Überspannung am Ausgang";
    case 12: return "Eingangsspannung fehlerhaft";
    case 13:
    case 21:
    case 22: return "Übertemperatur";
    case 14: return "Zeitlimit erreicht";
    case 15: return "Unbekannter Fehler";
    case 27: return "Balancerkabel anstecken";
    default: return "Akkuanschluss fehlerhaft";
    }
}

static Status parseStatus(const Payload &p) {
    Status s;
    s.seq = p.d[5];
    s.result = p.d[6];
    s.page = p.d[7];
    s.sub = p.d[8];
    s.running = p.d[9];
    s.wanted = p.d[10];
    s.task = {p.d[11], p.d[12], p.d[13], p.word(16), p.word(14)};
    if (s.task.dc()) // the last battery type and cell count stay behind here
        s.task.chemistry = s.task.cells = 0;
    s.dcOn = p.d[18];
    s.dc = {3, 0, 0, p.word(21), p.word(19)};
    s.noLead = p.d[25];
    return s;
}

static bool extension(const Payload &p) { return p.starts({0xb6, 0x51, 0x36, 2}) && p.n == 14; }

// A late reply to an earlier question must not pass for this one.
static bool belongs(const Payload &q, const Payload &a) {
    if (a.n < 1 || a.d[0] != uint8_t(q.d[0] + 1))
        return false;
    if (extension(q))
        return a.starts({0xb7, 0x51, 0x36, 2}) && a.d[4] == q.d[4] &&
               a.n == (q.d[4] >= 0x40 ? 23 : q.d[4] == 4 ? 14 : 29);
    if (q.d[0] == 0xde)
        return a.n == 26 && a.d[1] == q.d[1];
    return true;
}

// What Q6-Control uses. Everything else stays out: factory tests, calibration, firmware updates.
static bool allowed(const Payload &p) {
    switch (p.d[0]) {
    case 0x00:
    case 0xe0:
    case 0xe4: return p.n == 1;
    case 0xde: return p.n == 2 && p.d[1] <= 1;
    case 0x06: return p.n == 2 && p.d[1] == 0;
    case 0xfc: return p.n == 2 && p.d[1] == 0xca;
    case 0xb6: return extension(p) && (p.d[4] <= 4 || (p.d[4] >= 0x40 && p.d[4] < 0x47));
    case 0xc0: {
        // Some names are factory commands, see validName() in q6/protocol.h.
        if (p.n != 9 || !p.d[1])
            return false;
        bool ended = false;
        char head[4]{};
        for (int i = 1; i < 9; i++) {
            char c = char(p.d[i]);
            bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
            ended |= !c;
            if (ended ? c != 0 : !(letter || (c >= '0' && c <= '9') || c == '-'))
                return false;
            if (i < 4)
                head[i - 1] = letter ? char(c & ~0x20) : c;
        }
        return std::strcmp(head, "RST") && std::strcmp(head, "CUR");
    }
    }
    return false;
}

bool Core::talk(const Payload &request, Payload &reply, int timeoutMs, uint32_t now) {
    uint8_t out[reportSize], in[reportSize];
    if (!encode(request, false, out) || !exchange(context, out, in, timeoutMs) || !decode(in, true, reply) ||
        !belongs(request, reply))
        return false;
    absorb(request, reply, now);
    return true;
}

void Core::measured(uint32_t now) {
    readAt = now;
    fresh = true;
    const bool run = s.control ? s.status.running && !s.status.finished() : std::abs(s.current) >= 50;
    if (run && !counting)
        s.mAh = s.Wh = 0;
    else if (run && s.hasCurrent) {
        const double h = std::min<uint32_t>(now - countedAt, 60000) / 3600000.;
        s.mAh += std::abs(s.current) * h;
        s.Wh += std::abs(double(s.current)) * s.output / 1e6 * h;
    }
    counting = run;
    countedAt = now;
}

// Learn from every reply, also from those Q6-Control asked for.
void Core::absorb(const Payload &q, const Payload &a, uint32_t now) {
    switch (q.d[0]) {
    case 0x06:
        if (a.n != 12)
            return;
        s.input = a.word(6);
        if (s.older) {
            s.output = a.word(8);
            if (!s.control)
                measured(now);
        }
        return;
    case 0xde:
        if (q.d[1]) {
            s.output = a.word(8);
            measured(now);
        } else {
            s.current = int16_t(a.word(10));
            s.hasCurrent = true;
        }
        return;
    case 0xe4:
        if (a.n != (s.older ? 26 : 28))
            return;
        s.input = a.word(2);
        for (int i = 0; i < 6; i++)
            s.cells[i] = a.word(14 + 2 * i);
        s.hasCells = true;
        if (s.older) {
            s.output = a.word(8);
            if (!s.control) { // has no direction, the extension's own reading does
                s.current = int(a.dword(4));
                s.hasCurrent = true;
            }
        }
        return;
    case 0xb6:
        if (q.d[4] < 4) {
            const bool lead = !s.status.noLead;
            s.status = parseStatus(a);
            if (s.status.noLead)
                s.hasCells = false;
            else if (!lead)
                cellsAt = now + 3000; // just plugged in
        } else if (q.d[4] == 4) {
            s.input = a.word(5);
            s.output = a.word(7);
            s.current = int32_t(a.dword(9));
            s.temperature = int8_t(a.d[13]);
            s.hasCurrent = s.hasTemperature = true;
            measured(now);
        }
        return;
    }
}

Payload Core::command(Act act, uint8_t seq, const Plan &p, bool on) const {
    return payload({0xb6, 0x51, 0x36, 2, uint8_t(act), seq, uint8_t(p.mode), uint8_t(p.chemistry), uint8_t(p.cells),
                    uint8_t(on), uint8_t(p.current), uint8_t(p.current >> 8), uint8_t(p.target),
                    uint8_t(p.target >> 8)});
}

static std::string text(const uint8_t *d, int n) {
    std::string t;
    for (int i = 0; i < n && d[i] > 32 && d[i] < 127; i++)
        t += char(d[i]);
    return t;
}

bool Core::attach(uint32_t now) {
    const std::string message = std::move(s.message);
    s = {};
    s.message = message;
    Payload a;
    if (!talk(payload({0}), a, 500, now) || a.n != 4 || a.d[0] != 1 || (a.d[1] != 0x90 && a.d[1] != 0x91))
        return false;
    s.older = a.d[1] == 0x90;
    if (!talk(payload({0xe0}), a, 500, now) || a.n != 31)
        return false;
    s.model = text(a.d + 1, 8);
    char version[24];
    std::snprintf(version, sizeof version, "%d.%d.%d.%d", a.d[17], a.d[18], a.d[19], a.d[20]);
    s.version = version;
    if (s.older ? s.model != "Q6nano" || s.version != "1.1.0.12" : s.model != "Q6nanoB" || s.version != "1.2.0.11") {
        s.message = "Nicht unterstützt: " + s.model + " " + s.version;
        return false;
    }
    // The bootloader answers the first two questions as well, but not this one.
    if (!talk(payload({6, 0}), a, 500, now)) {
        s.message = "Lader ist im Update-Modus";
        return false;
    }
    s.control = talk(command(Ask), a, 500, now);
    s.online = true;
    order = {};
    wantOff = wantOn = false;
    wantVoltage = wantCurrent = 0;
    counting = fresh = false;
    missed = 0;
    nextAt = now;
    cellsAt = now + 3000;
    s.message = s.control ? "Verbunden" : "Verbunden, nur Messwerte (Lader ohne geänderte Firmware)";
    return true;
}

void Core::detach(const char *why) {
    const bool unsure = s.online && (s.status.active() || order.open || wantOn);
    s = {};
    s.message = std::string(why) + (unsure ? ". Der Ausgang kann noch an sein" : "");
    order = {};
    wantOff = wantOn = wantCells = false;
    wantVoltage = wantCurrent = 0;
    counting = fresh = false;
}

bool Core::reachable() {
    if (s.online && s.control)
        return true;
    s.message = s.online ? "Steuern geht nur mit der geänderten Lader-Firmware" : "Lader nicht verbunden, Befehl verworfen";
    return false;
}
void Core::off() {
    if (reachable())
        wantOff = true;
    due = true;
}
void Core::output(bool on) {
    if (!reachable())
        return;
    if (on)
        wantOn = true;
    else if (s.status.supply() || s.status.dcOn || wantOn || (order.open && order.on))
        wantOff = true;
    else if (s.status.active()) // a battery task has its own button
        s.message = "Es läuft ein Akkuprogramm, kein DC-Betrieb";
    due = true;
}
void Core::voltage(int mV) {
    if (reachable())
        wantVoltage = mV;
    due = true;
}
void Core::current(int mA) {
    if (reachable())
        wantCurrent = mA;
    due = true;
}
void Core::readCells() { wantCells = s.online; }

void Core::finish(std::string why) {
    order.open = false;
    s.message = std::move(why);
}

// Turn what Home Assistant wants into the next order. Off replaces everything.
void Core::pick(uint32_t now) {
    if (wantOff) {
        wantOff = wantOn = false;
        wantVoltage = wantCurrent = 0;
        order = {true, false, false, Off, {}, 0, now};
        return;
    }
    if (order.open || !(wantOn || wantVoltage || wantCurrent))
        return;
    const bool on = std::exchange(wantOn, false);
    const int v = std::exchange(wantVoltage, 0), a = std::exchange(wantCurrent, 0);
    const Status &t = s.status;
    if (t.active() && !t.supply()) {
        s.message = "Lader ist beschäftigt. Erst das laufende Programm stoppen";
        return;
    }
    Plan p = t.supply() ? t.task : t.dc;
    if (!p.validDC())
        p = {3, 0, 0, 2000, 200};
    if (v)
        p.target = v;
    if (a)
        p.current = a;
    if (!p.validDC()) {
        s.message = "Ungültige Werte: " + volts(p.target) + ", " + amps(p.current);
        return;
    }
    // Nobody can be asked here, so be stricter than Q6-Control.
    if (on && !t.supply()) {
        if (!fresh || now - readAt > 3000) {
            s.message = "Keine aktuelle Messung, nicht eingeschaltet";
            return;
        }
        if (s.output >= 1000) {
            s.message = "Nicht eingeschaltet: Am Ausgang liegen schon " + volts(s.output) + " an. Akku abklemmen";
            return;
        }
    }
    order = {true, false, on || t.supply(), Set, p, 0, now};
}

void Core::track(uint32_t now) {
    const Status &t = s.status;
    const uint32_t ms = now - order.since;
    if (!order.filed) {
        if (t.seq != order.seq) { // an earlier request is still waiting
            if (ms > 4000)
                finish("Der Lader hat den Befehl nicht angenommen");
            return;
        }
        order.filed = true;
    }
    if (t.seq != order.seq) {
        finish("Q6-Control hat übernommen");
        return;
    }
    const std::string why = t.error() ? std::string(": ") + t.error() : "";
    switch (t.result) {
    case Status::Waiting:
        if (ms > 6000)
            finish("Der Lader reagiert nicht. Bitte am Gerät bedienen");
        return;
    case Status::Done: break;
    case Status::Invalid: finish("Der Lader lehnt diese Werte ab"); return;
    case Status::Busy: finish("Lader ist beschäftigt. Erst ausschalten"); return;
    case Status::Screen:
        finish(t.error() ? "Nicht ausgeführt" + why : "Nicht ausgeführt: Lader zeigt Start-, Test- oder Kalibrierseite");
        return;
    default: finish("Nicht ausgeführt" + why); return;
    }
    if (order.act == Off) {
        if (!t.active())
            finish("Ausgang ist aus");
        else if (ms > 5000)
            finish("Lader meldet weiter ein laufendes Programm. Am Gerät stoppen");
        return;
    }
    const std::string values = volts(order.plan.target) + ", höchstens " + amps(order.plan.current);
    if (!order.on)
        finish("Gespeichert: " + values + ". Ausgang ist aus");
    else if (t.error())
        finish("Nicht eingeschaltet" + why);
    else if (t.supply() && !t.wanted)
        finish("Ausgang an: " + values);
    else if (ms > 8000)
        finish("Der Lader hat nicht eingeschaltet. Anzeige prüfen");
}

void Core::step(uint32_t now) {
    if (!s.online || (!due && int32_t(now - nextAt) < 0))
        return;
    due = false;
    Payload a;
    bool ok = true;
    if (s.control) {
        // Decide and count from what the charger says right now, not from the last poll.
        if (wantOff || wantOn || wantVoltage || wantCurrent || (order.open && !order.filed))
            ok = talk(command(Ask), a, 500, now);
        if (ok)
            pick(now);
        if (!ok)
            ; // try again at the next step
        else if (order.open && !order.filed) {
            order.seq = uint8_t(s.status.seq + 1);
            ok = talk(command(order.act, order.seq, order.plan, order.on), a, 500, now);
        } else
            ok = talk(command(Ask), a, 500, now);
        if (ok && order.open)
            track(now);
    }
    // While an order is under way only its progress matters.
    if (ok && !order.open) {
        if (s.control && s.older)
            ok = talk(command(Meter), a, 500, now);
        else {
            if (!s.older)
                ok = talk(payload({0xde, 0}), a, 500, now) && talk(payload({0xde, 1}), a, 500, now);
            ok = ok && talk(payload({6, 0}), a, 500, now);
        }
        // This query also cuts off a tone, such as the one at the end of a charge. So on a charger that reports its
        // state only ask while a battery task runs, and once after the balance lead was plugged in.
        const Status &t = s.status;
        const bool useful = !s.control || (!t.noLead && !t.finished() && !t.error() && !t.dcOn);
        if (ok && (wantCells || (useful && cellsAt && int32_t(now - cellsAt) >= 0))) {
            wantCells = false;
            ok = talk(payload({0xe4}), a, 500, now);
            cellsAt = !s.control || t.running ? now + 30000 : 0;
        }
        if (s.control && t.running && !cellsAt)
            cellsAt = now + 3000;
    }
    missed = ok ? 0 : missed + 1;
    if (missed >= 3) {
        detach("Lader antwortet nicht mehr");
        return;
    }
    nextAt = now + (order.open || wantOff ? 50 : s.status.active() ? 500 : 1000);
}

Core::Answer Core::client(int id, const uint8_t *report, uint8_t *reply, uint32_t now) {
    Payload q, a;
    if (id < 0 || id >= maxClients || !decode(report, false, q) || !allowed(q))
        return Answer::Refused;
    Client &c = clients[id];
    const bool status = extension(q) && q.d[4] < 4;
    const uint8_t action = q.d[4], count = q.d[5];
    bool filing = false;
    if (status && action && !s.control)
        return Answer::Silent; // the charger's count is not known yet
    if (status && action) {
        if (c.known && c.accepted && count == c.last) {
            q.d[5] = c.real;
            if (c.real != s.status.seq) // somebody else sent a newer command, do not repeat this one
                q = command(Ask);
        } else {
            c.known = filing = true;
            c.accepted = false;
            c.last = count;
            c.real = q.d[5] = uint8_t(s.status.seq + 1);
            c.offset = uint8_t(count - c.real);
        }
    }
    if (!talk(q, a, 1000, now))
        return Answer::Silent;
    if (status) {
        if (filing)
            c.accepted = a.d[5] == c.real;
        // This client may only see the number of its last command if the charger really holds that command, and not
        // somebody else's which got the same number after this one was turned away.
        const bool own = c.accepted && a.d[5] == c.real;
        if (c.known && !own && uint8_t(a.d[5] + c.offset) == c.last)
            c.offset--;
        a.d[4] = action;
        a.d[5] = uint8_t(a.d[5] + c.offset);
    }
    return encode(a, true, reply) ? Answer::Reply : Answer::Silent;
}

std::string volts(int mV, int digits) {
    char t[24];
    std::snprintf(t, sizeof t, "%.*f V", digits, mV / 1000.);
    for (char &c : t)
        c = c == '.' ? ',' : c;
    return t;
}
std::string amps(int mA) {
    std::string t = volts(mA);
    t.back() = 'A';
    return t;
}

static const char *const modes[] = {"Laden", "Entladen", "Lagern", "DC-Betrieb"};
static const char *const chemistries[] = {"LiHV", "LiPo", "Li-Ion", "LiFe", "Pb", "NiMH/Cd", "ULiHV"};

std::string statusText(const State &s) {
    const Status &t = s.status;
    if (!s.online)
        return "Getrennt";
    if (!s.control)
        return "Nur Messwerte";
    if (t.error())
        return "Fehler";
    if (t.question())
        return "Rückfrage am Lader";
    if (t.supply())
        return "DC an";
    if (t.running && t.finished())
        return "Fertig";
    if (t.running)
        return t.task.mode >= 0 && t.task.mode < 3 ? std::array{"Lädt", "Entlädt", "Lagert"}[t.task.mode] : "Läuft";
    return "Bereit";
}

std::string programText(const State &s) {
    const Plan &p = s.status.task;
    if (!s.control || !s.status.running)
        return "–";
    if (p.dc())
        return volts(p.target) + ", höchstens " + amps(p.current);
    return std::string(p.mode >= 0 && p.mode < 4 ? modes[p.mode] : "?") + " " +
           (p.chemistry >= 0 && p.chemistry < 7 ? chemistries[p.chemistry] : "?") + " " + std::to_string(p.cells) +
           "S, " + volts(p.target, 2) + "/Zelle, " + amps(p.current);
}
} // namespace q6
