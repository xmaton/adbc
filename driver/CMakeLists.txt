add_library(driver_nostromo SHARED main.cpp)

target_include_directories(driver_nostromo PRIVATE
    "${arrow_adbc_SOURCE_DIR}/c/include"
    "${arrow_adbc_SOURCE_DIR}/c"
)
target_link_libraries(driver_nostromo
        PRIVATE ${NOSTROMODB_LIB}
        PRIVATE nlohmann_json::nlohmann_json
        PRIVATE adbc_driver_common
        PRIVATE adbc_driver_framework
)
