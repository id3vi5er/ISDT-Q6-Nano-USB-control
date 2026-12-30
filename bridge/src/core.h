#pragma once
// The bridge's own logic: SmartLink frames, polling, orders and sharing the charger between Home Assistant and
// Q6-Control. No ESP-IDF in here, so test/test_core.py can run it on a PC against the emulated charger.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>

namespace q6 {
constexpr int reportSize = 64;
constexpr int maxClients = 3;

struct Payload {
    uint8_t d[60]{};
    int n = 0;
    uint16_t word(int i) const { return uint16_t(d[i] | d[i + 1] << 8); }
    uint32_t dword(int i) const { return word(i) | uint32_t(word(i + 2)) << 16; }
    bool starts(std::initializer_list<uint8_t> p) const {
        return n >= int(p.size()) && std::equal(p.begin(), p.end(), d);
    }
};
Payload payload(std::initializer_list<uint8_t> bytes);
// One 64-byte HID report including its ID, as in q6/protocol.h.
bool encode(const Payload &p, bool reply, uint8_t *report);
bool decode(const uint8_t *report, bool reply, Payload &p);

struct Plan {
    int mode = 0, chemistry = 0, cells = 0, target = 0, current = 0; // mV and mA
    bool dc() const { return mode == 3; }
    bool validDC() const {
        return dc() && target >= 2000 && target <= 30000 && current >= 200 && current <= 5000 && target % 100 == 0 &&
               current % 100 == 0;
    }
};

// Reply of the USB extension, see q6/extension/README.md
struct Status {
    enum Result { None, Waiting, Done, Invalid, Busy, Screen, Changed, Expired };
    int seq = 0, result = 0, page = 0, sub = 0, running = 0, wanted = 0;
    bool dcOn = false, noLead = true;
    Plan task, dc;
    bool question() const { return wanted == 2 && page == 17 && sub == 0; }
    bool supply() const { return running && task.dc(); }
    bool active() const { return running || dcOn || wanted; }
    bool finished() const { return running == 6 || running == 11 || running == 13 || running == 17; }
    const char *error() const; // nullptr if none
};

struct State {
    bool online = false;  // the charger answers
    bool control = false; // it runs the modified firmware
    bool older = false;   // Q6nano, otherwise Q6nanoB
    std::string model, version, message = "Lader nicht verbunden";
    Status status;
    bool hasCurrent = false, hasTemperature = false, hasCells = false;
    int output = 0, current = 0, input = 0, temperature = 0;
    std::array<int, 6> cells{};
    double mAh = 0, Wh = 0; // computed here since the last start
};

// Decides when a charger that is plugged in but does not answer needs a new USB start.
class Patience {
    int silent = 0, tries = 0;
    uint32_t last = 0;

  public:
    void answered() { silent = tries = 0; }
    // After every failed attempt to connect. True: restart the port now.
    bool unanswered(uint32_t now) {
        if (++silent < 2 || (tries && now - last < std::min(5000u << std::min(tries - 1, 4), 60000u)))
            return false;
        silent = 0;
        tries++;
        last = now;
        return true;
    }
};

class Core {
  public:
    // Sends one report and waits for the reply. False if there was none.
    using Exchange = bool (*)(void *context, const uint8_t *out, uint8_t *in, int timeoutMs);
    Core(Exchange exchange, void *context) : exchange(exchange), context(context) {}

    bool attach(uint32_t now); // after the charger appeared on USB
    void detach(const char *why);
    void step(uint32_t now); // call often, does something only when it is due

    // Requests from Home Assistant. They take effect in step().
    void off();
    void output(bool on);
    void voltage(int mV);
    void current(int mA);
    void readCells();

    // A report from Q6-Control.
    enum class Answer { Reply, Silent, Refused };
    Answer client(int id, const uint8_t *report, uint8_t *reply, uint32_t now);
    void clientGone(int id) { clients[id] = {}; }

    const State &state() const { return s; }

  private:
    enum Act { Ask, Set, Confirm, Off, Meter };
    struct Order {
        bool open = false, filed = false, on = false;
        Act act = Ask;
        Plan plan;
        uint8_t seq = 0;
        uint32_t since = 0;
    };
    // Every client counts its commands on its own. The charger sees one common count.
    struct Client {
        bool known = false, accepted = false;
        uint8_t last = 0, real = 0, offset = 0;
    };
    Exchange exchange;
    void *context;
    State s;
    Order order;
    Client clients[maxClients];
    bool wantOff = false, wantOn = false, wantCells = false;
    int wantVoltage = 0, wantCurrent = 0;
    uint32_t nextAt = 0, cellsAt = 0, readAt = 0, countedAt = 0;
    int missed = 0;
    bool counting = false, fresh = false, due = false;

    bool talk(const Payload &request, Payload &reply, int timeoutMs, uint32_t now);
    void absorb(const Payload &request, const Payload &reply, uint32_t now);
    void measured(uint32_t now);
    Payload command(Act act, uint8_t seq = 0, const Plan &plan = {}, bool on = false) const;
    void pick(uint32_t now);
    void track(uint32_t now);
    void finish(std::string why);
    bool reachable();
};

std::string volts(int mV, int digits = 1);
std::string amps(int mA);
std::string statusText(const State &s);
std::string programText(const State &s);
} // namespace q6
