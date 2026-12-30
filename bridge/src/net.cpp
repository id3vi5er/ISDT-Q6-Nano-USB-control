// Wi-Fi, the stored settings and the settings page. Without settings the bridge opens a network of its own.
#include "bridge.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_netif_net_stack.h"
#include "freertos/FreeRTOS.h"
#include "lwip/netif.h"
#include "mdns.h"
#include "nvs_flash.h"

static const char *TAG = "net";
static const char *setupName = "Q6-Bruecke", *setupPassword = "q6-einrichten";
static Config settings;
static std::string id;
static std::atomic<uint32_t> ip{0};
static bool setup = false;
static esp_netif_t *net;

const Config &config() { return settings; }
const std::string &bridgeId() { return id; }
bool netUp() { return ip != 0; }
bool netSetup() { return setup; }
std::string netAddress() {
    esp_ip4_addr_t a{ip};
    char t[16];
    esp_ip4addr_ntoa(&a, t, sizeof t);
    return ip ? t : "";
}
int netSignal() {
    wifi_ap_record_t a;
    return ip && esp_wifi_sta_get_ap_info(&a) == ESP_OK ? a.rssi : 0;
}

static std::string load(nvs_handle_t h, const char *key) {
    size_t n = 0;
    if (nvs_get_str(h, key, nullptr, &n) != ESP_OK || n < 2)
        return {};
    std::string t(n, 0);
    nvs_get_str(h, key, t.data(), &n);
    t.resize(n - 1);
    return t;
}
static void read() {
    nvs_handle_t h;
    if (nvs_open("q6bridge", NVS_READWRITE, &h) != ESP_OK)
        return;
    settings = {load(h, "ssid"), load(h, "password"), load(h, "host"), load(h, "user"), load(h, "secret")};
    int32_t port = 1883;
    nvs_get_i32(h, "port", &port);
    settings.port = int(port);
    uint8_t asked = 0;
    nvs_get_u8(h, "setup", &asked);
    setup = settings.ssid.empty() || asked;
    if (asked) { // once
        nvs_set_u8(h, "setup", 0);
        nvs_commit(h);
    }
    nvs_close(h);
}
static bool store(const Config &c) {
    nvs_handle_t h;
    if (nvs_open("q6bridge", NVS_READWRITE, &h) != ESP_OK)
        return false;
    bool ok = true;
    for (auto [key, v] : {std::pair{"ssid", &c.ssid}, {"password", &c.password}, {"host", &c.host}, {"user", &c.user}, {"secret", &c.secret}})
        ok = nvs_set_str(h, key, v->c_str()) == ESP_OK && ok;
    ok = nvs_set_i32(h, "port", c.port) == ESP_OK && ok;
    ok = nvs_commit(h) == ESP_OK && ok;
    nvs_close(h);
    return ok;
}
void netSetupNextTime() {
    nvs_handle_t h;
    if (nvs_open("q6bridge", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "setup", 1);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void event(void *, esp_event_base_t base, int32_t what, void *data) {
    if (base == WIFI_EVENT && what == WIFI_EVENT_STA_START)
        esp_wifi_connect();
    else if (base == WIFI_EVENT && what == WIFI_EVENT_STA_CONNECTED) {
        // Windows asks for both kinds of address and waits 7 seconds for q6-bridge.local if there is no IPv6 one.
        // The local one is enough. A public one would only invite visitors, and the bridge has no login.
        netif_set_ip6_autoconfig_enabled(static_cast<netif *>(esp_netif_get_netif_impl(net)), 0);
        esp_netif_create_ip6_linklocal(net);
    } else if (base == WIFI_EVENT && what == WIFI_EVENT_STA_DISCONNECTED) {
        ip = 0;
        ESP_LOGW(TAG, "no Wi-Fi, reason %d", static_cast<wifi_event_sta_disconnected_t *>(data)->reason);
        static esp_timer_handle_t retry;
        if (!retry) {
            esp_timer_create_args_t a{};
            a.callback = [](void *) { esp_wifi_connect(); };
            a.name = "wifi_retry";
            esp_timer_create(&a, &retry);
        }
        esp_timer_start_once(retry, 2000000);
    } else if (base == IP_EVENT && what == IP_EVENT_STA_GOT_IP) {
        ip = static_cast<ip_event_got_ip_t *>(data)->ip_info.ip.addr;
        ESP_LOGI(TAG, "http://%s/ or http://q6-bridge.local/", netAddress().c_str());
    }
}

// --- settings page ---
static std::string escape(const std::string &v) {
    std::string t;
    for (char c : v)
        t += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '"' ? "&quot;" : std::string(1, c);
    return t;
}
static std::string field(const std::string &body, const std::string &key) {
    std::string t;
    const std::string all = "&" + body, start = "&" + key + "=";
    size_t i = all.find(start);
    if (i == std::string::npos)
        return t;
    for (i += start.size(); i < all.size() && all[i] != '&'; i++)
        if (all[i] == '%' && i + 2 < all.size()) {
            t += char(std::strtol(all.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else
            t += all[i] == '+' ? ' ' : all[i];
    return t;
}
static const char *const style =
    "<!doctype html><html lang=de><meta charset=utf-8><meta name=viewport content='width=device-width'><title>Q6-Brücke"
    "</title><style>body{font:16px system-ui,sans-serif;background:#f1f5f4;color:#193638;max-width:30em;margin:2em auto;"
    "padding:0 1em}label{display:block;margin:.9em 0 .2em}input{font:inherit;width:100%;box-sizing:border-box;padding:.5em;"
    "border:1px solid #c8d8d5;border-radius:8px}button{font:inherit;margin-top:1.2em;padding:.6em 1.4em;border:0;"
    "border-radius:8px;background:#087667;color:#fff}td{padding:.2em 1em .2em 0}h2{margin-top:1.6em}</style>";

static esp_err_t page(httpd_req_t *r) {
    const q6::State s = snapshot();
    std::string t = style;
    auto row = [&](const char *name, const std::string &v) {
        t += "<tr><td>" + std::string(name) + "<td>" + escape(v);
    };
    auto input = [&](const char *key, const char *name, const std::string &v, const char *more) {
        t += "<label for=" + std::string(key) + ">" + name + "</label><input id=" + key + " name=" + key + " value=\"" + escape(v) + "\" " + more + ">";
    };
    t += "<h1>Q6-Brücke</h1><table>";
    row("Lader", s.online ? s.model + " " + s.version : "nicht verbunden");
    row("Status", q6::statusText(s));
    row("Meldung", s.message);
    if (s.online) {
        row("Eingang", q6::volts(s.input, 2));
        row("Ausgang", q6::volts(s.output, 2));
    }
    if (const UsbRestarts u = usbRestarts(); u.count)
        row("USB-Neustarts", std::to_string(u.count) + ", zuletzt vor " + std::to_string(u.ago / 60000) + " min: " + u.why);
    row("MQTT", settings.host.empty() ? "nicht eingerichtet" : mqttUp() ? "verbunden" : "nicht verbunden");
    row("Q6-Control", appCount() ? "verbunden" : "nicht verbunden");
    t += "</table>";
    if (usbPresent())
        t += "<form method=post action=/usb><button>USB neu starten</button></form>";
    t += "<h2>Einstellungen</h2><form method=post action=/save>";
    input("ssid", "WLAN-Name", settings.ssid, "maxlength=32 required");
    // Stored passwords never leave the bridge.
    input("password", "WLAN-Passwort", "", settings.password.empty() ? "type=password maxlength=63" : "type=password maxlength=63 placeholder='unverändert'");
    input("host", "MQTT-Broker (IP-Adresse)", settings.host, "maxlength=63");
    input("port", "MQTT-Port", std::to_string(settings.port), "type=number min=1 max=65535");
    input("user", "MQTT-Benutzer", settings.user, "maxlength=63");
    input("secret", "MQTT-Passwort", "", settings.secret.empty() ? "type=password maxlength=127" : "type=password maxlength=127 placeholder='unverändert'");
    t += "<button>Speichern und neu starten</button></form>";
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    return httpd_resp_send(r, t.data(), t.size());
}

static esp_err_t status(httpd_req_t *r) {
    const std::string t = q6::stateMessage(self(), snapshot());
    httpd_resp_set_type(r, "application/json");
    return httpd_resp_send(r, t.data(), t.size());
}

// Other web pages must not change anything through the visitor's browser.
static bool foreign(httpd_req_t *r) {
    char origin[96] = "", host[80] = "";
    httpd_req_get_hdr_value_str(r, "Host", host, sizeof host);
    return httpd_req_get_hdr_value_len(r, "Origin") &&
           (httpd_req_get_hdr_value_str(r, "Origin", origin, sizeof origin) != ESP_OK || std::string("http://") + host != origin);
}

static esp_err_t usb(httpd_req_t *r) {
    if (foreign(r))
        return httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, "Falsche Herkunft");
    if (usbPresent())
        usbRestart("von Hand");
    httpd_resp_set_status(r, "303 See Other");
    httpd_resp_set_hdr(r, "Location", "/");
    return httpd_resp_send(r, nullptr, 0);
}

static esp_err_t save(httpd_req_t *r) {
    if (foreign(r))
        return httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, "Falsche Herkunft");
    if (r->content_len < 1 || r->content_len > 2000)
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Ungültig");
    std::string body(r->content_len, 0);
    for (size_t n = 0; n < body.size();) {
        const int k = httpd_req_recv(r, body.data() + n, body.size() - n);
        if (k <= 0)
            return ESP_FAIL;
        n += k;
    }
    Config c = settings;
    const std::string password = field(body, "password"), secret = field(body, "secret");
    const std::string ssid = field(body, "ssid"), user = field(body, "user");
    if (!password.empty() || ssid != c.ssid) // another network, so the old password is of no use
        c.password = password;
    if (!secret.empty() || user != c.user)
        c.secret = secret;
    c.ssid = ssid;
    c.user = user;
    c.host = field(body, "host");
    c.port = std::atoi(field(body, "port").c_str());
    if (c.ssid.empty() || c.ssid.size() > 32 || c.password.size() > 63 || (!c.password.empty() && c.password.size() < 8) ||
        c.port < 1 || c.port > 65535)
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "WLAN-Name, Passwort (mindestens 8 Zeichen) oder Port ungültig");
    if (!store(c))
        return httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "Speichern fehlgeschlagen");
    const std::string t = std::string(style) + "<h1>Gespeichert</h1><p>Die Brücke startet neu und ist gleich unter "
                                               "<a href=http://q6-bridge.local/>q6-bridge.local</a> im WLAN erreichbar.";
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_send(r, t.data(), t.size());
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
    return ESP_OK;
}

void netStart() {
    uint8_t mac[6];
    char t[8];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    std::snprintf(t, sizeof t, "%02x%02x%02x", mac[3], mac[4], mac[5]);
    id = t;
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
    read();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    net = setup ? esp_netif_create_default_wifi_ap() : esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(net, "q6-bridge");
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event, nullptr);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event, nullptr);
    wifi_config_t w{};
    if (setup) {
        std::strcpy(reinterpret_cast<char *>(w.ap.ssid), setupName);
        std::strcpy(reinterpret_cast<char *>(w.ap.password), setupPassword);
        w.ap.authmode = WIFI_AUTH_WPA2_PSK;
        w.ap.max_connection = 2;
        w.ap.channel = 1;
    } else {
        std::memcpy(w.sta.ssid, settings.ssid.data(), std::min(settings.ssid.size(), sizeof w.sta.ssid));
        std::memcpy(w.sta.password, settings.password.data(), std::min(settings.password.size(), sizeof w.sta.password));
        w.sta.scan_method = WIFI_ALL_CHANNEL_SCAN; // take the strongest access point
        w.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    }
    ESP_ERROR_CHECK(esp_wifi_set_mode(setup ? WIFI_MODE_AP : WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(setup ? WIFI_IF_AP : WIFI_IF_STA, &w));
    ESP_ERROR_CHECK(esp_wifi_start());
    // At full power the first beacon pulls down the supply of some boards until they restart. 11 dBm are plenty indoors.
    esp_wifi_set_max_tx_power(44); // in 0.25 dBm
    esp_wifi_set_ps(WIFI_PS_NONE); // quick replies for Q6-Control
    if (setup) {
        ESP_LOGW(TAG, "setup: join \"%s\", password \"%s\", open http://192.168.4.1/", setupName, setupPassword);
        if (!settings.ssid.empty()) { // asked for with the button. Do not stay like this forever.
            esp_timer_handle_t back;
            esp_timer_create_args_t a{};
            a.callback = [](void *) { esp_restart(); };
            a.name = "setup_end";
            esp_timer_create(&a, &back);
            esp_timer_start_once(back, 600 * 1000000ULL);
        }
    }
    if (mdns_init() == ESP_OK) {
        mdns_hostname_set("q6-bridge");
        mdns_instance_name_set("Q6 Nano bridge");
        mdns_service_add(nullptr, "_q6bridge", "_tcp", appPort, nullptr, 0);
        mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
    }
    httpd_handle_t server;
    httpd_config_t h = HTTPD_DEFAULT_CONFIG();
    h.stack_size = 8192;
    h.lru_purge_enable = true;
    h.max_open_sockets = 4;
    if (httpd_start(&server, &h) == ESP_OK)
        for (const httpd_uri_t &u : {httpd_uri_t{"/", HTTP_GET, page, nullptr}, httpd_uri_t{"/status", HTTP_GET, status, nullptr},
                                     httpd_uri_t{"/save", HTTP_POST, save, nullptr}, httpd_uri_t{"/usb", HTTP_POST, usb, nullptr}})
            httpd_register_uri_handler(server, &u);
}
