idf_component_register(SRCS "main.cpp" INCLUDE_DIRS "." REQUIRES app device_app
    PRIV_REQUIRES ota network esp_timer nvs_flash esp_system)
