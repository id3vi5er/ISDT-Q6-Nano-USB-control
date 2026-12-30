#include "bridge.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

void netSetupNextTime();
static const char *TAG = "bridge";
static QueueHandle_t requests;
static SemaphoreHandle_t guard;
static q6::State shown;

uint32_t millis() { return uint32_t(esp_timer_get_time() / 1000); }
bool post(const Request &r) { return xQueueSend(requests, &r, 0) == pdTRUE; }
q6::State snapshot() {
    xSemaphoreTake(guard, portMAX_DELAY);
    q6::State s = shown;
    xSemaphoreGive(guard);
    return s;
}
q6::Bridge self() { return {bridgeId(), netAddress(), netSignal(), appCount()}; }

static void show(const q6::State &s) {
    static std::string last;
    if (s.message != last)
        ESP_LOGI(TAG, "%s", (last = s.message).c_str());
    xSemaphoreTake(guard, portMAX_DELAY);
    shown = s;
    xSemaphoreGive(guard);
}

static void chargerTask(void *) {
    static q6::Core core(usbExchange, nullptr);
    static q6::Patience patience;
    uint32_t retry = millis(), shownAt = 0;
    for (;;) {
        const uint32_t now = millis();
        const bool was = core.state().online;
        if (was && !usbPresent())
            core.detach("USB-Verbindung zum Lader getrennt");
        else if (!was && usbPresent() && int32_t(now - retry) >= 0) {
            // The model is known as soon as anything answers, also the boot loader or an unsupported firmware.
            if (core.attach(now) || !core.state().model.empty())
                patience.answered();
            else if (patience.unanswered(millis())) {
                usbRestart();
                core.detach((std::string("USB neu gestartet: ") + usbRestarts().why + ". Der Ausgang kann noch an sein").c_str());
            }
            retry = millis() + 2000;
        }
        Request r;
        if (xQueueReceive(requests, &r, pdMS_TO_TICKS(5)) == pdTRUE) {
            if (r.kind == Request::Home) {
                ESP_LOGI(TAG, "Home Assistant: %s = %s", r.name, r.value);
                if (!q6::command(core, r.name, r.value))
                    ESP_LOGW(TAG, "not understood");
            } else if (r.kind == Request::AppGone)
                core.clientGone(r.client);
            else {
                uint8_t reply[q6::reportSize];
                const auto a = core.client(r.client, r.report, reply, millis());
                if (a == q6::Core::Answer::Reply)
                    appReply(r.client, r.session, reply);
                else if (a == q6::Core::Answer::Refused)
                    appRefuse(r.client, r.session);
                // No reply: the program notices that itself, as it does on USB.
            }
        }
        core.step(millis());
        if (core.state().online != was || millis() - shownAt >= 100) {
            show(core.state());
            shownAt = millis();
        }
    }
}

extern "C" void app_main() {
    requests = xQueueCreate(16, sizeof(Request));
    guard = xSemaphoreCreateMutex();
    usbStart();
    xTaskCreate(chargerTask, "charger", 8192, nullptr, 8, nullptr);
    netStart();
    appsStart();
    mqttStart();
    ledStart();
    // Holding BOOT for three seconds opens the setup network.
    gpio_config_t g{};
    g.pin_bit_mask = 1ULL << GPIO_NUM_0;
    g.mode = GPIO_MODE_INPUT;
    g.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&g);
    for (int held = 0;; vTaskDelay(pdMS_TO_TICKS(100))) {
        held = gpio_get_level(GPIO_NUM_0) ? 0 : held + 1;
        if (held == 30) {
            netSetupNextTime();
            ESP_LOGW(TAG, "restarting into setup");
            while (!gpio_get_level(GPIO_NUM_0)) // or the chip starts its boot loader
                vTaskDelay(pdMS_TO_TICKS(50));
            esp_restart();
        }
    }
}
