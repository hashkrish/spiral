cmake_minimum_required(VERSION 3.16)
project(spiral C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(CAIRO REQUIRED cairo)
pkg_check_modules(PANGOCAIRO REQUIRED pangocairo)
pkg_check_modules(CURL REQUIRED libcurl)
pkg_check_modules(JSONC REQUIRED json-c)
pkg_check_modules(SQLITE3 REQUIRED sqlite3)
pkg_check_modules(GDK_PIXBUF gdk-pixbuf-2.0)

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

add_library(spiral_ui STATIC
    src/spiral_ui.c
)

target_include_directories(spiral_ui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CAIRO_INCLUDE_DIRS}
    ${PANGOCAIRO_INCLUDE_DIRS}
    ${GDK_PIXBUF_INCLUDE_DIRS}
)

target_link_libraries(spiral_ui PUBLIC
    spiral_core
    ${CAIRO_LIBRARIES}
    ${PANGOCAIRO_LIBRARIES}
    ${GDK_PIXBUF_LIBRARIES}
    m
)

if(GDK_PIXBUF_FOUND)
    target_compile_definitions(spiral_ui PRIVATE SPIRAL_HAVE_GDK_PIXBUF=1)
endif()

target_compile_options(spiral_ui PRIVATE
    -Wall -Wextra -Wno-unused-parameter -D_DEFAULT_SOURCE
)
