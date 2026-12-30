#pragma once
// How the parts of the firmware talk to each other. The charger task in main.cpp owns the logic (core.h) and is the
// only one that talks to the charger. All others hand it their requests through a queue.
#include "ha.h"
#include <cstdint>

struct Request {
    enum Kind { App, AppGone, Home } kind = App;
    int client = 0;
    uint32_t session = 0; // tells apart two programs that use the same place one after the other
    uint8_t report[q6::reportSize]{};
    char name[16]{}, value[16]{}; // Home
};
bool post(const Request &r);  // false if the queue is full
q6::State snapshot();         // the latest state
q6::Bridge self();            // facts about this bridge
uint32_t millis();

// usb_link.cpp
void usbStart();
bool usbPresent();
void usbRestart(const char *why = nullptr); // as if unplugged and plugged in again. Without a reason it names what it sees
struct UsbRestarts {
    int count;
    uint32_t ago; // ms
    const char *why;
};
UsbRestarts usbRestarts();
bool usbExchange(void *, const uint8_t *out, uint8_t *in, int timeoutMs);

// apps.cpp: Q6-Control over TCP
constexpr int appPort = 3628;
void appsStart();
int appCount();
void appReply(int client, uint32_t session, const uint8_t *report);
void appRefuse(int client, uint32_t session);

// mqtt.cpp
void mqttStart();
bool mqttUp();

// net.cpp
struct Config {
    std::string ssid, password, host, user, secret;
    int port = 1883;
};
const Config &config();
void netStart();
bool netUp();
bool netSetup(); // the setup network is open
std::string netAddress();
int netSignal();
const std::string &bridgeId();

// led.cpp
void ledStart();
