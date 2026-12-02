idf_component_register(SRCS "src/service.cpp" "src/default_backend.cpp" INCLUDE_DIRS "include"
    REQUIRES ota PRIV_REQUIRES bt freertos)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_20)
