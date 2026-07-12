cmake_minimum_required(VERSION 4.2)
project(adbc_nostromo)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# The nostromodb shared library package needs to be installed.
find_library(NOSTROMODB_LIB NAMES nostromodb_shared)

include(FetchContent)
FetchContent_Declare(
        json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG "v3.12.0"
        GIT_SHALLOW TRUE
        GIT_PROGRESS ON
        SYSTEM
)
FetchContent_MakeAvailable(json)

FetchContent_Declare(
    nanoarrow
    GIT_REPOSITORY https://github.com/apache/arrow-nanoarrow.git
    GIT_TAG        apache-arrow-nanoarrow-0.8.0
    GIT_SHALLOW    TRUE
    GIT_PROGRESS   ON
    OVERRIDE_FIND_PACKAGE
    SYSTEM
)

FetchContent_MakeAvailable(nanoarrow)

FetchContent_Declare(
        arrow_adbc
        GIT_REPOSITORY https://github.com/apache/arrow-adbc.git
        GIT_TAG apache-arrow-adbc-23
        GIT_SHALLOW TRUE
        GIT_PROGRESS ON
        SOURCE_SUBDIR c
        SYSTEM
)
set(ADBC_WITH_VENDORED_FMT ON CACHE BOOL "" FORCE)
set(ADBC_WITH_VENDORED_NANOARROW OFF CACHE BOOL "" FORCE)

set(ADBC_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ADBC_BUILD_SHARED ON CACHE BOOL "" FORCE)
set(ADBC_DRIVER_MANAGER ON CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(arrow_adbc)

add_subdirectory(driver)

