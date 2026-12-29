// The WS2812 LED on the board shows the state. Its pin depends on the board's version, so both usual ones get the signal.
#include "bridge.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

struct Look {
    uint8_t r, g, b; // kept dim, these LEDs are very bright
    bool blink;
};
static Look look() {
    if (netSetup())
        return {0, 0, 24, true}; // blue, blinking: setup network
    if (!netUp())
        return {20, 12, 0, true}; // yellow, blinking: no Wi-Fi
    const q6::State s = snapshot();
    if (!s.online)
        return {24, 0, 0, true}; // red, blinking: no charger
    if (s.status.error())
        return {24, 0, 0, false}; // red: the charger reports an error
    if (!config().host.empty() && !mqttUp())
        return {14, 0, 16, true}; // violet, blinking: no connection to the broker
    if (s.status.active() && !s.status.finished())
        return {24, 9, 0, false}; // orange: output on or a program runs
    if (s.status.finished())
        return {0, 20, 0, true}; // green, blinking: finished
    return {0, 10, 0, false}; // green: ready
}

static void task(void *) {
    rmt_channel_handle_t channels[2]{};
    const gpio_num_t pins[2] = {GPIO_NUM_48, GPIO_NUM_38};
    rmt_encoder_handle_t encoders[2]{};
    for (int i = 0; i < 2; i++) {
        rmt_tx_channel_config_t c{};
        c.gpio_num = pins[i];
        c.clk_src = RMT_CLK_SRC_DEFAULT;
        c.resolution_hz = 10000000; // 0.1 us
        c.mem_block_symbols = 48;
        c.trans_queue_depth = 1;
        rmt_bytes_encoder_config_t e{};
        e.bit0.duration0 = 3;
        e.bit0.level0 = 1;
        e.bit0.duration1 = 9;
        e.bit1.duration0 = 9;
        e.bit1.level0 = 1;
        e.bit1.duration1 = 3;
        e.flags.msb_first = 1;
        if (rmt_new_tx_channel(&c, &channels[i]) != ESP_OK || rmt_new_bytes_encoder(&e, &encoders[i]) != ESP_OK ||
            rmt_enable(channels[i]) != ESP_OK) {
            ESP_LOGE("led", "GPIO %d is not available", pins[i]);
            vTaskDelete(nullptr);
        }
    }
    for (bool lit = true;; lit = !lit) {
        const Look l = look();
        const bool on = lit || !l.blink;
        static uint8_t color[3];
        color[0] = on ? l.g : 0;
        color[1] = on ? l.r : 0;
        color[2] = on ? l.b : 0;
        const rmt_transmit_config_t once{};
        for (int i = 0; i < 2; i++)
            rmt_transmit(channels[i], encoders[i], color, sizeof color, &once);
        for (auto c : channels)
            rmt_tx_wait_all_done(c, 100);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
void ledStart() { xTaskCreate(task, "led", 3072, nullptr, 2, nullptr); }
