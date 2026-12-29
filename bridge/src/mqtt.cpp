// Home Assistant over MQTT. The messages themselves come from ha.cpp.
#include "bridge.h"
#include <atomic>
#include <cstring>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_client.h"

static const char *TAG = "mqtt";
static esp_mqtt_client_handle_t client;
static std::atomic<bool> up{false}, greet{false};
static std::string base, will;

static bool publish(const std::string &topic, const std::string &message, int qos) {
    // The client sends messages longer than its buffer in several pieces, so their length does not matter.
    if (esp_mqtt_client_publish(client, topic.c_str(), message.data(), int(message.size()), qos, true) >= 0)
        return true;
    ESP_LOGE(TAG, "not sent: %s, %u bytes", topic.c_str(), unsigned(message.size()));
    return false;
}

static void received(const esp_mqtt_event_t &e) {
    // A stored command would switch the output again at every reconnect.
    if (e.retain) {
        ESP_LOGW(TAG, "stored command ignored");
        return;
    }
    const std::string topic(e.topic, e.topic_len), prefix = base + "/set/";
    Request r;
    r.kind = Request::Home;
    if (e.data_len != e.total_data_len || e.data_len >= int(sizeof r.value) || topic.rfind(prefix, 0) ||
        topic.size() - prefix.size() >= sizeof r.name)
        return;
    std::memcpy(r.name, topic.data() + prefix.size(), topic.size() - prefix.size());
    std::memcpy(r.value, e.data, e.data_len);
    if (!post(r))
        ESP_LOGE(TAG, "busy, command dropped: %s", r.name);
}

static void event(void *, esp_event_base_t, int32_t id, void *data) {
    auto e = static_cast<esp_mqtt_event_handle_t>(data);
    switch (id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "connected");
        esp_mqtt_client_subscribe(client, (base + "/set/#").c_str(), 1);
        greet = up = true;
        break;
    case MQTT_EVENT_DISCONNECTED:
        if (up)
            ESP_LOGW(TAG, "disconnected");
        up = false;
        break;
    case MQTT_EVENT_DATA: received(*e); break;
    case MQTT_EVENT_ERROR:
        if (e->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED)
            ESP_LOGE(TAG, "the broker refused the login, code %d", e->error_handle->connect_return_code);
        break;
    }
}

static void task(void *) {
    std::string model, urgent, charger, control;
    uint32_t at = 0;
    for (;; vTaskDelay(pdMS_TO_TICKS(200))) {
        if (!up)
            continue;
        const q6::State s = snapshot();
        const bool hello = greet.exchange(false);
        bool ok = true;
        if (hello || (!s.model.empty() && s.model != model)) {
            q6::discovery(self(), s, [&](const std::string &t, const std::string &m) { ok = ok && publish(t, m, 1); });
            model = s.model;
        }
        const std::string c = s.online ? "online" : "offline", k = s.control ? "online" : "offline";
        // Readings often jitter, so an idle charger reports less often. What people wait for goes out at once.
        const std::string now = q6::urgentPart(s) + (appCount() ? "a" : "");
        const uint32_t every = s.status.active() ? 2000 : 10000;
        if (ok && (hello || now != urgent || millis() - at >= every)) {
            ok = publish(base + "/state", q6::stateMessage(self(), s), 0);
            urgent = now;
            at = millis();
        }
        if (ok && (hello || c != charger || k != control)) {
            ok = publish(base + "/charger", c, 1) && publish(base + "/control", k, 1);
            charger = c;
            control = k;
        }
        if (ok && hello)
            ok = publish(base + "/bridge", "online", 1);
        if (!ok)
            greet = true; // all of it again
    }
}

void mqttStart() {
    const Config &c = config();
    if (c.host.empty())
        return;
    base = q6::baseTopic(bridgeId());
    will = base + "/bridge";
    static const std::string name = "q6bridge_" + bridgeId();
    esp_mqtt_client_config_t m{};
    m.broker.address.hostname = c.host.c_str();
    m.broker.address.port = c.port;
    m.broker.address.transport = MQTT_TRANSPORT_OVER_TCP;
    m.credentials.client_id = name.c_str();
    if (!c.user.empty()) {
        m.credentials.username = c.user.c_str();
        m.credentials.authentication.password = c.secret.c_str();
    }
    m.session.last_will = {will.c_str(), "offline", 7, 1, 1};
    m.session.keepalive = 30;
    m.buffer.size = 1024;
    m.buffer.out_size = 2048;
    client = esp_mqtt_client_init(&m);
    esp_mqtt_client_register_event(client, MQTT_EVENT_ANY, event, nullptr);
    esp_mqtt_client_start(client);
    xTaskCreate(task, "mqtt_out", 6144, nullptr, 4, nullptr);
}
bool mqttUp() { return up; }
