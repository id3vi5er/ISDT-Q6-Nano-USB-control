// Plain C functions around the bridge's logic, for ctypes
#include "ha.h"
using namespace q6;

static std::string held;
static const char *hold(std::string t) { return (held = std::move(t)).c_str(); }
static const Bridge bridge{"a1b2c3", "192.168.1.50", -61, 1};

extern "C" {
Patience *patience_new() { return new Patience; }
void patience_free(Patience *p) { delete p; }
void patience_answered(Patience *p) { p->answered(); }
int patience_unanswered(Patience *p, uint32_t now) { return p->unanswered(now); }
Core *core_new(Core::Exchange f) { return new Core(f, nullptr); }
void core_free(Core *c) { delete c; }
int core_attach(Core *c, uint32_t now) { return c->attach(now); }
void core_detach(Core *c) { c->detach("USB getrennt"); }
void core_step(Core *c, uint32_t now) { c->step(now); }
int core_client(Core *c, int id, const uint8_t *report, uint8_t *reply, uint32_t now) {
    return int(c->client(id, report, reply, now));
}
void core_client_gone(Core *c, int id) { c->clientGone(id); }
int core_command(Core *c, const char *name, const char *value) { return command(*c, name, value); }
const char *core_state(Core *c) { return hold(stateMessage(bridge, c->state())); }
void core_discovery(Core *c, void (*f)(const char *, const char *)) {
    discovery(bridge, c->state(), [f](const std::string &t, const std::string &m) { f(t.c_str(), m.c_str()); });
}
}
