idf_component_register(SRCS adb_wifi.cpp tls_transport.cpp INCLUDE_DIRS include REQUIRES adb_core esp_wifi esp_netif esp_event lwip mdns PRIV_REQUIRES mbedtls)
