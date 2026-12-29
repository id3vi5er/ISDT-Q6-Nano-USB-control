idf_component_register(
    SRCS "main.cpp" "usb_link.cpp" "apps.cpp" "mqtt.cpp" "net.cpp" "led.cpp" "core.cpp" "ha.cpp"
    INCLUDE_DIRS "."
    REQUIRES usb mqtt esp_wifi esp_netif esp_event esp_http_server nvs_flash esp_driver_gpio esp_driver_rmt esp_timer lwip)
