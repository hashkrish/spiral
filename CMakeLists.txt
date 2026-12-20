cmake_minimum_required(VERSION 3.16)
project(spiral C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(CURL REQUIRED libcurl)
pkg_check_modules(JSONC REQUIRED json-c)
pkg_check_modules(SQLITE3 REQUIRED sqlite3)

add_library(spiral_core STATIC
    src/spiral_layout.c
    src/spiral_config.c
    src/spiral_widgets.c
    src/spiral_learner.c
    src/spiral_db.c
    src/spiral_llm.c
    src/spiral_settings.c
    src/spiral_apps.c
    src/spiral_search.c
)

target_include_directories(spiral_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${JSONC_INCLUDE_DIRS}
    ${CURL_INCLUDE_DIRS}
    ${SQLITE3_INCLUDE_DIRS}
)

target_link_libraries(spiral_core PUBLIC
    ${JSONC_LIBRARIES}
    ${CURL_LIBRARIES}
    ${SQLITE3_LIBRARIES}
    Threads::Threads
    m
)

target_compile_options(spiral_core PRIVATE
    -Wall -Wextra -Wno-unused-parameter -D_DEFAULT_SOURCE
)
