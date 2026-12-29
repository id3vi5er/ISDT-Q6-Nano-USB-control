#include "ha.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace q6 {
// Builds JSON in a string that grows as needed, so no message is ever cut off.
class Json {
    std::string t = "{";
    void key(const char *k) {
        if (t.back() != '{')
            t += ',';
        if (k)
            quote(k);
        t += k ? ":" : "";
    }
    void quote(const std::string &v) {
        t += '"';
        for (char c : v) {
            if (c == '"' || c == '\\')
                t += '\\';
            if (uint8_t(c) >= 32)
                t += c;
        }
        t += '"';
    }

  public:
    Json &text(const char *k, const std::string &v) {
        key(k);
        quote(v);
        return *this;
    }
    Json &raw(const char *k, const std::string &v) {
        key(k);
        t += v;
        return *this;
    }
    Json &flag(const char *k, bool on) { return text(k, on ? "ON" : "OFF"); }
    Json &number(const char *k, bool known, double v, int digits) {
        char b[32];
        std::snprintf(b, sizeof b, "%.*f", digits, v);
        return raw(k, known ? b : "null");
    }
    std::string done() const { return t + "}"; }
};

struct Entity {
    const char *component, *key, *name, *unit, *kind; // kind: device class
    const char *more;                                 // further JSON members
    enum Needs { Nothing, Charger, Control } needs;
};
#define MEASURE "\"state_class\":\"measurement\","
#define DIAGNOSTIC "\"entity_category\":\"diagnostic\","
static const Entity entities[] = {
    {"sensor", "status", "Status", "", "", "\"icon\":\"mdi:battery-charging\",", Entity::Nothing},
    {"sensor", "program", "Programm", "", "", "\"icon\":\"mdi:clipboard-text-outline\",", Entity::Charger},
    {"sensor", "message", "Meldung", "", "", "\"icon\":\"mdi:message-text-outline\",", Entity::Nothing},
    {"sensor", "output_v", "Ausgangsspannung", "V", "voltage", MEASURE "\"suggested_display_precision\":2,", Entity::Charger},
    {"sensor", "current_a", "Strom", "A", "current", MEASURE "\"suggested_display_precision\":2,", Entity::Charger},
    {"sensor", "power_w", "Leistung", "W", "power", MEASURE "\"suggested_display_precision\":1,", Entity::Charger},
    {"sensor", "input_v", "Eingangsspannung", "V", "voltage", MEASURE "\"suggested_display_precision\":2,", Entity::Charger},
    {"sensor", "temperature_c", "Temperatur", "°C", "temperature", MEASURE, Entity::Charger},
    {"sensor", "charge_mah", "Ladungsmenge", "mAh", "", "\"state_class\":\"total_increasing\",\"icon\":\"mdi:battery-plus\",", Entity::Charger},
    {"sensor", "energy_wh", "Energie", "Wh", "energy", "\"state_class\":\"total_increasing\",", Entity::Charger},
    {"sensor", "cell_1", "Zelle 1", "V", "voltage", MEASURE "\"suggested_display_precision\":3,", Entity::Charger},
    {"sensor", "cell_2", "Zelle 2", "V", "voltage", MEASURE "\"suggested_display_precision\":3,", Entity::Charger},
    {"sensor", "cell_3", "Zelle 3", "V", "voltage", MEASURE "\"suggested_display_precision\":3,", Entity::Charger},
    {"sensor", "cell_4", "Zelle 4", "V", "voltage", MEASURE "\"suggested_display_precision\":3,", Entity::Charger},
    {"sensor", "cell_5", "Zelle 5", "V", "voltage", MEASURE "\"suggested_display_precision\":3,", Entity::Charger},
    {"sensor", "cell_6", "Zelle 6", "V", "voltage", MEASURE "\"suggested_display_precision\":3,", Entity::Charger},
    {"sensor", "spread_mv", "Zelldifferenz", "mV", "voltage", MEASURE, Entity::Charger},
    {"binary_sensor", "active", "Aktiv", "", "running", "", Entity::Control},
    {"binary_sensor", "lead", "Balancerkabel", "", "plug", "", Entity::Control},
    {"binary_sensor", "app", "Q6-Control verbunden", "", "connectivity", DIAGNOSTIC, Entity::Nothing},
    {"sensor", "rssi", "WLAN-Signal", "dBm", "signal_strength", MEASURE DIAGNOSTIC, Entity::Nothing},
    {"switch", "dc", "DC-Ausgang", "", "", "\"icon\":\"mdi:power-socket\",", Entity::Control},
    {"number", "dc_v", "DC-Spannung", "V", "voltage", "\"min\":2,\"max\":30,\"step\":0.1,\"mode\":\"box\",", Entity::Control},
    {"number", "dc_a", "DC-Strombegrenzung", "A", "current", "\"min\":0.2,\"max\":5,\"step\":0.1,\"mode\":\"box\",", Entity::Control},
    {"button", "stop", "Ausgang aus / Stopp", "", "", "\"icon\":\"mdi:stop-circle\",", Entity::Control},
    {"button", "read_cells", "Zellen lesen", "", "", "\"icon\":\"mdi:battery-sync\",", Entity::Charger},
};

void discovery(const Bridge &b, const State &s,
               const std::function<void(const std::string &, const std::string &)> &publish) {
    const std::string base = baseTopic(b.id), node = "q6bridge_" + b.id;
    Json device;
    device.raw("identifiers", "[\"" + node + "\"]").text("name", "Q6 Nano").text("manufacturer", "ISDT");
    device.text("model", s.model.empty() ? "Q6 Nano" : s.model);
    if (!s.version.empty())
        device.text("sw_version", s.version);
    if (!b.address.empty())
        device.text("configuration_url", "http://" + b.address + "/");
    for (const Entity &e : entities) {
        const std::string component = e.component, key = e.key;
        Json j;
        j.text("name", e.name).text("unique_id", node + "_" + key);
        if (component != "button")
            j.text("state_topic", base + "/state").text("value_template", "{{ value_json." + key + " }}");
        if (component == "switch" || component == "number" || component == "button")
            j.text("command_topic", base + "/set/" + key);
        if (*e.unit)
            j.text("unit_of_measurement", e.unit);
        if (*e.kind)
            j.text("device_class", e.kind);
        if (*e.more)
            j.raw(nullptr, std::string(e.more, std::strlen(e.more) - 1));
        std::string from = "[{\"topic\":\"" + base + "/bridge\"}";
        if (e.needs >= Entity::Charger)
            from += ",{\"topic\":\"" + base + "/charger\"}";
        if (e.needs == Entity::Control)
            from += ",{\"topic\":\"" + base + "/control\"}";
        j.raw("availability", from + "]").text("availability_mode", "all");
        j.raw("device", device.done());
        j.raw("origin", Json().text("name", "Q6 bridge").done());
        publish("homeassistant/" + component + "/" + node + "/" + key + "/config", j.done());
    }
}

std::string stateMessage(const Bridge &b, const State &s) {
    const Status &t = s.status;
    Json j;
    j.text("status", statusText(s)).text("program", programText(s)).text("message", s.message);
    j.number("output_v", s.online, s.output / 1000., 3);
    j.number("current_a", s.hasCurrent, s.current / 1000., 3);
    j.number("power_w", s.hasCurrent, std::abs(double(s.current)) * s.output / 1e6, 2);
    j.number("input_v", s.online, s.input / 1000., 3);
    j.number("temperature_c", s.hasTemperature, s.temperature, 0);
    j.number("charge_mah", s.online, s.mAh, 0).number("energy_wh", s.online, s.Wh, 2);
    int low = 65536, high = 0, count = 0;
    for (int i = 0; i < 6; i++) {
        const int v = s.hasCells ? s.cells[i] : 0;
        const std::string key = "cell_" + std::to_string(i + 1);
        j.number(key.c_str(), v, v / 1000., 3);
        if (v) {
            low = std::min(low, v);
            high = std::max(high, v);
            count++;
        }
    }
    j.number("spread_mv", count > 1, high - low, 0);
    j.flag("active", t.active() && !t.finished()).flag("lead", !t.noLead).flag("app", b.apps > 0);
    j.number("rssi", b.rssi, b.rssi, 0);
    const Plan &dc = t.supply() ? t.task : t.dc;
    j.flag("dc", t.supply()).number("dc_v", dc.validDC(), dc.target / 1000., 1);
    j.number("dc_a", dc.validDC(), dc.current / 1000., 1);
    return j.done();
}

std::string urgentPart(const State &s) {
    const Plan &dc = s.status.supply() ? s.status.task : s.status.dc;
    return statusText(s) + programText(s) + s.message + (s.hasCells ? "c" : "") + (s.status.noLead ? "n" : "") +
           std::to_string(dc.target) + "/" + std::to_string(dc.current);
}

static bool milli(const std::string &v, int low, int high, int &out) {
    char *end = nullptr;
    const double x = std::strtod(v.c_str(), &end);
    if (v.empty() || *end || !(x * 1000 > low - 1 && x * 1000 < high + 1))
        return false;
    out = int(std::lround(x * 10)) * 100;
    return true;
}

bool command(Core &core, const std::string &name, const std::string &value) {
    int v = 0;
    if (name == "stop" && value == "PRESS")
        core.off();
    else if (name == "read_cells" && value == "PRESS")
        core.readCells();
    else if (name == "dc" && (value == "ON" || value == "OFF"))
        core.output(value == "ON");
    else if (name == "dc_v" && milli(value, 2000, 30000, v))
        core.voltage(v);
    else if (name == "dc_a" && milli(value, 200, 5000, v))
        core.current(v);
    else
        return false;
    return true;
}
} // namespace q6
