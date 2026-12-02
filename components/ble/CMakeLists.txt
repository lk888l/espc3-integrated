idf_component_register(SRCS "src/ble_transport.cpp" INCLUDE_DIRS "include"
                       PRIV_REQUIRES bt esp_hw_support esp_timer ble_ota nvs_flash)
