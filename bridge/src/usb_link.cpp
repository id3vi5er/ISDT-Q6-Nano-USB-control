// USB host for the charger: HID device 28e9:028a with one 64-byte interrupt endpoint in each direction.
#include "bridge.h"
#include <atomic>
#include <cstring>
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/usb_host.h"

static const char *TAG = "usb";
static usb_host_client_handle_t client;
static usb_device_handle_t device;
static usb_transfer_t *in, *out;
static uint8_t interfaceNumber;
static QueueHandle_t replies;
static SemaphoreHandle_t guard; // protects device and the transfers between the two tasks
static std::atomic<bool> present, inBusy, outBusy, broken, gone;
static std::atomic<int> arrived{0};
static std::atomic<bool> again; // restart the port
static std::atomic<int> failure{-1}; // status of the last failed transfer since the last reply
static std::atomic<int> restarts{0};
static std::atomic<uint32_t> restartedAt{0};
static std::atomic<const char *> reason{""};

static void received(usb_transfer_t *t) {
    inBusy = false;
    if (t->status == USB_TRANSFER_STATUS_COMPLETED) {
        if (t->actual_num_bytes == q6::reportSize)
            xQueueSend(replies, t->data_buffer, 0);
        inBusy = true;
        if (usb_host_transfer_submit(t) != ESP_OK) {
            inBusy = false;
            broken = true;
        }
    } else if (t->status != USB_TRANSFER_STATUS_NO_DEVICE && t->status != USB_TRANSFER_STATUS_CANCELED) {
        failure = t->status;
        broken = true;
    }
}
static void sent(usb_transfer_t *t) {
    outBusy = false;
    if (t->status != USB_TRANSFER_STATUS_COMPLETED && t->status != USB_TRANSFER_STATUS_NO_DEVICE &&
        t->status != USB_TRANSFER_STATUS_CANCELED) {
        failure = t->status;
        broken = true;
    }
}

static void event(const usb_host_client_event_msg_t *m, void *) {
    if (m->event == USB_HOST_CLIENT_EVENT_NEW_DEV)
        arrived = m->new_dev.address;
    else if (m->event == USB_HOST_CLIENT_EVENT_DEV_GONE)
        gone = true;
}

// The HID interface and its two endpoints
static bool find(const usb_config_desc_t *config, uint8_t &toCharger, uint8_t &fromCharger) {
    int at = 0;
    const usb_standard_desc_t *d = reinterpret_cast<const usb_standard_desc_t *>(config);
    bool hid = false;
    toCharger = fromCharger = 0;
    while ((d = usb_parse_next_descriptor(d, config->wTotalLength, &at))) {
        if (d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            auto i = reinterpret_cast<const usb_intf_desc_t *>(d);
            if (hid)
                break;
            hid = i->bInterfaceClass == USB_CLASS_HID && i->bAlternateSetting == 0;
            interfaceNumber = i->bInterfaceNumber;
        } else if (hid && d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT) {
            auto e = reinterpret_cast<const usb_ep_desc_t *>(d);
            if (USB_EP_DESC_GET_XFERTYPE(e) == USB_TRANSFER_TYPE_INTR && USB_EP_DESC_GET_MPS(e) == q6::reportSize)
                (USB_EP_DESC_GET_EP_DIR(e) ? fromCharger : toCharger) = e->bEndpointAddress;
        }
    }
    return toCharger && fromCharger;
}

static void open(int address) {
    usb_device_handle_t d;
    if (usb_host_device_open(client, address, &d) != ESP_OK)
        return;
    const usb_device_desc_t *desc = nullptr;
    const usb_config_desc_t *config = nullptr;
    uint8_t toCharger = 0, fromCharger = 0;
    if (usb_host_get_device_descriptor(d, &desc) != ESP_OK || desc->idVendor != 0x28e9 || desc->idProduct != 0x028a ||
        usb_host_get_active_config_descriptor(d, &config) != ESP_OK || !find(config, toCharger, fromCharger)) {
        ESP_LOGW(TAG, "not a Q6 Nano: %04x:%04x", desc ? desc->idVendor : 0, desc ? desc->idProduct : 0);
        usb_host_device_close(client, d);
        return;
    }
    if (esp_err_t e = usb_host_interface_claim(client, d, interfaceNumber, 0); e != ESP_OK) {
        ESP_LOGE(TAG, "claim: %s", esp_err_to_name(e));
        usb_host_device_close(client, d);
        return;
    }
    xSemaphoreTake(guard, portMAX_DELAY);
    device = in->device_handle = out->device_handle = d;
    in->bEndpointAddress = fromCharger;
    out->bEndpointAddress = toCharger;
    in->num_bytes = out->num_bytes = q6::reportSize;
    broken = outBusy = false;
    inBusy = true;
    if (usb_host_transfer_submit(in) != ESP_OK) {
        inBusy = false;
        broken = true;
    }
    present = true;
    xSemaphoreGive(guard);
    ESP_LOGI(TAG, "charger found");
}

static void close() {
    present = false;
    if (!device)
        return;
    xSemaphoreTake(guard, portMAX_DELAY);
    while (inBusy || outBusy) // their callbacks run in here
        usb_host_client_handle_events(client, pdMS_TO_TICKS(20));
    usb_host_interface_release(client, device, interfaceNumber);
    usb_host_device_close(client, device);
    device = nullptr;
    xSemaphoreGive(guard);
    ESP_LOGW(TAG, "charger unplugged");
}

// After a transfer error an endpoint stays halted until it is cleared.
static void repair() {
    xSemaphoreTake(guard, portMAX_DELAY);
    if (device) {
        ESP_LOGW(TAG, "transfer error, clearing the endpoints");
        for (auto t : {in, out}) {
            usb_host_endpoint_halt(device, t->bEndpointAddress);
            usb_host_endpoint_flush(device, t->bEndpointAddress);
        }
        for (int i = 0; i < 50 && (inBusy || outBusy); i++)
            usb_host_client_handle_events(client, pdMS_TO_TICKS(10));
        for (auto t : {in, out})
            usb_host_endpoint_clear(device, t->bEndpointAddress);
        broken = false;
        if (!inBusy && !gone) {
            inBusy = true;
            if (usb_host_transfer_submit(in) != ESP_OK) {
                inBusy = false;
                broken = true;
            }
        }
    }
    xSemaphoreGive(guard);
    vTaskDelay(pdMS_TO_TICKS(100));
}

// Does what unplugging and plugging in again does. The charger can stop answering while it still looks connected, and
// only a new USB start brings it back. Its output and a running program are not affected.
static void restart() {
    ESP_LOGW(TAG, "restarting the port: %s", reason.load());
    present = false;
    if (usb_host_lib_set_root_port_power(false) != ESP_OK)
        return;
    for (int i = 0; i < 150 && (device || i < 25); i++) { // the driver reports the charger as unplugged
        usb_host_client_handle_events(client, pdMS_TO_TICKS(20));
        if (gone.exchange(false))
            close();
    }
    if (!device)
        for (int i = 0; i < 30; i++) { // refused until the driver has cleaned up
            if (usb_host_lib_set_root_port_power(true) == ESP_OK)
                return;
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    ESP_LOGE(TAG, "the port does not come back, restarting the bridge");
    esp_restart();
}

static void clientTask(void *) {
    usb_host_client_config_t c{};
    c.max_num_event_msg = 5;
    c.async.client_event_callback = event;
    ESP_ERROR_CHECK(usb_host_client_register(&c, &client));
    for (;;) {
        usb_host_client_handle_events(client, pdMS_TO_TICKS(200));
        if (gone.exchange(false))
            close();
        if (again.exchange(false) && present)
            restart();
        if (int address = arrived.exchange(0); address && !device)
            open(address);
        if (broken && !gone)
            repair();
    }
}
static void hostTask(void *) {
    for (;;) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

void usbStart() {
    replies = xQueueCreate(4, q6::reportSize);
    guard = xSemaphoreCreateMutex();
    usb_host_config_t c{};
    c.intr_flags = ESP_INTR_FLAG_LEVEL1;
    ESP_ERROR_CHECK(usb_host_install(&c));
    ESP_ERROR_CHECK(usb_host_transfer_alloc(q6::reportSize, 0, &in));
    ESP_ERROR_CHECK(usb_host_transfer_alloc(q6::reportSize, 0, &out));
    in->callback = received;
    out->callback = sent;
    xTaskCreate(hostTask, "usb_host", 4096, nullptr, 12, nullptr);
    xTaskCreate(clientTask, "usb_client", 4096, nullptr, 11, nullptr);
}

bool usbPresent() { return present; }

void usbRestart(const char *why) {
    reason = why ? why : outBusy ? "Lader nimmt nichts mehr an" : failure >= 0 ? "Übertragungsfehler" : "keine Antwort";
    restartedAt = millis();
    restarts++;
    again = true;
}
UsbRestarts usbRestarts() { return {restarts, millis() - restartedAt, reason}; }

bool usbExchange(void *, const uint8_t *report, uint8_t *reply, int timeoutMs) {
    xQueueReset(replies); // a late reply to an earlier question
    xSemaphoreTake(guard, portMAX_DELAY);
    bool ok = present && !outBusy && !broken;
    if (ok) {
        std::memcpy(out->data_buffer, report, q6::reportSize);
        outBusy = true;
        ok = usb_host_transfer_submit(out) == ESP_OK;
        if (!ok)
            outBusy = false;
    }
    xSemaphoreGive(guard);
    if (!ok) {
        vTaskDelay(pdMS_TO_TICKS(50));
        return false;
    }
    ok = xQueueReceive(replies, reply, pdMS_TO_TICKS(timeoutMs)) == pdTRUE;
    if (ok)
        failure = -1;
    return ok;
}
