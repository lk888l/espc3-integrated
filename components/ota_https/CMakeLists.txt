idf_component_register(SRCS "src/https.cpp" INCLUDE_DIRS "include"
    REQUIRES ota PRIV_REQUIRES network esp_http_client mbedtls json esp_timer)
