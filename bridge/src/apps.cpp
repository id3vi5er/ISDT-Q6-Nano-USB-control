// Q6-Control over TCP. After connecting, the bridge sends one notice. From then on the program sends 64-byte USB
// reports and gets 64-byte reports back, as if it were on USB. A notice starts with a zero byte, which no report does,
// followed by "Q6BRIDGE1 " and OK, NOCHARGER, FULL, REFUSED or LOST. After all but OK the bridge hangs up.
#include "bridge.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <errno.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

static const char *TAG = "apps";
struct App {
    int fd = -1, have = 0;
    uint32_t session = 0;
    uint8_t buffer[q6::reportSize];
    bool refused = false;
};
static App apps[q6::maxClients];
static SemaphoreHandle_t guard; // the charger task writes, the server task closes
static std::atomic<int> count{0};
static uint32_t sessions = 0;

static void notice(int fd, const char *what) {
    char t[q6::reportSize]{};
    std::snprintf(t + 1, sizeof t - 1, "Q6BRIDGE1 %s", what);
    send(fd, t, sizeof t, MSG_DONTWAIT);
}
static void drop(int i, const char *why) {
    xSemaphoreTake(guard, portMAX_DELAY);
    if (why)
        notice(apps[i].fd, why);
    close(apps[i].fd);
    apps[i].fd = -1;
    xSemaphoreGive(guard);
    count--;
    Request r;
    r.kind = Request::AppGone;
    r.client = i;
    while (!post(r))
        vTaskDelay(pdMS_TO_TICKS(10));
    ESP_LOGI(TAG, "program %d disconnected%s%s", i, why ? ": " : "", why ? why : "");
}

static void welcome(int listener) {
    int fd = accept(listener, nullptr, nullptr);
    if (fd < 0)
        return;
    int on = 1, idle = 10, interval = 5, probes = 3;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof interval);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &probes, sizeof probes);
    int i = 0;
    while (i < q6::maxClients && apps[i].fd >= 0)
        i++;
    const char *no = !snapshot().online ? "NOCHARGER" : i == q6::maxClients ? "FULL" : nullptr;
    notice(fd, no ? no : "OK");
    if (no) {
        close(fd);
        return;
    }
    xSemaphoreTake(guard, portMAX_DELAY);
    apps[i].fd = fd;
    apps[i].have = 0;
    apps[i].refused = false;
    apps[i].session = ++sessions;
    xSemaphoreGive(guard);
    count++;
    ESP_LOGI(TAG, "program %d connected", i);
}

static void read(int i) {
    App &a = apps[i];
    const int n = recv(a.fd, a.buffer + a.have, sizeof a.buffer - a.have, MSG_DONTWAIT);
    if (n <= 0) {
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
            drop(i, nullptr);
        return;
    }
    a.have += n;
    if (a.buffer[0] != 1) { // not a report, so not our program
        drop(i, "REFUSED");
        return;
    }
    if (a.have < int(sizeof a.buffer))
        return;
    a.have = 0;
    Request r;
    r.client = i;
    r.session = a.session;
    std::memcpy(r.report, a.buffer, sizeof r.report);
    if (!post(r))
        drop(i, "REFUSED"); // sends without waiting for replies
}

static void task(void *) {
    int listener = socket(AF_INET6, SOCK_STREAM, 0), on = 1, off = 0;
    sockaddr_in6 address{}; // any address, IPv4 as well
    address.sin6_family = AF_INET6;
    address.sin6_port = htons(appPort);
    setsockopt(listener, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof off);
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (listener < 0 || bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof address) || listen(listener, 2)) {
        ESP_LOGE(TAG, "port %d is not available", appPort);
        vTaskDelete(nullptr);
        return;
    }
    for (;;) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(listener, &set);
        int top = listener;
        for (const App &a : apps)
            if (a.fd >= 0) {
                FD_SET(a.fd, &set);
                top = std::max(top, a.fd);
            }
        timeval wait{0, 100000};
        const int n = select(top + 1, &set, nullptr, nullptr, &wait);
        const bool online = snapshot().online;
        for (int i = 0; i < q6::maxClients; i++)
            if (apps[i].fd >= 0) {
                if (apps[i].refused)
                    drop(i, "REFUSED");
                else if (!online)
                    drop(i, "LOST");
                else if (n > 0 && FD_ISSET(apps[i].fd, &set))
                    read(i);
            }
        if (n > 0 && FD_ISSET(listener, &set))
            welcome(listener);
        if (n < 0)
            vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void appsStart() {
    guard = xSemaphoreCreateMutex();
    xTaskCreate(task, "apps", 4096, nullptr, 6, nullptr);
}
int appCount() { return count; }

void appReply(int i, uint32_t session, const uint8_t *report) {
    xSemaphoreTake(guard, portMAX_DELAY);
    if (apps[i].fd >= 0 && apps[i].session == session && send(apps[i].fd, report, q6::reportSize, MSG_DONTWAIT) != q6::reportSize)
        apps[i].refused = true; // the program no longer reads
    xSemaphoreGive(guard);
}
void appRefuse(int i, uint32_t session) {
    xSemaphoreTake(guard, portMAX_DELAY);
    if (apps[i].fd >= 0 && apps[i].session == session)
        apps[i].refused = true;
    xSemaphoreGive(guard);
}
