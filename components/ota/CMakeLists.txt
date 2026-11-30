idf_component_register(SRCS "src/ota.cpp" "src/https.cpp" "src/writer.cpp" INCLUDE_DIRS "include"
    PRIV_REQUIRES app_update nvs_flash esp_timer esp_hw_support esp_http_client mbedtls json network)

idf_build_get_property(ota_python PYTHON)
idf_build_get_property(ota_build BUILD_DIR)
set(stamp_script "${CMAKE_CURRENT_LIST_DIR}/../../tools/ota_provenance.py")
add_custom_target(ota_build_provenance ALL
    COMMAND "${ota_python}" "${stamp_script}" "${ota_build}"
    BYPRODUCTS "${ota_build}/ota_provenance.json"
    COMMENT "Recording GameBox firmware build provenance" VERBATIM)
add_dependencies(ota_build_provenance gen_project_binary bootloader partition_table_bin blank_ota_data)
