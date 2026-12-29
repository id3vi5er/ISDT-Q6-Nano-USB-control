#pragma once
// Everything Home Assistant gets to see: MQTT topics, discovery messages and the state message.
#include "core.h"
#include <functional>

namespace q6 {
struct Bridge { // facts about the bridge itself
    std::string id, address;
    int rssi = 0, apps = 0;
};
inline std::string baseTopic(const std::string &id) { return "q6bridge/" + id; }

// Calls publish(topic, message) for every entity.
void discovery(const Bridge &b, const State &s,
               const std::function<void(const std::string &, const std::string &)> &publish);
std::string stateMessage(const Bridge &b, const State &s);
// What should reach Home Assistant at once, without waiting for the next interval.
std::string urgentPart(const State &s);
// A command message. False if topic or value make no sense.
bool command(Core &core, const std::string &name, const std::string &value);
} // namespace q6
