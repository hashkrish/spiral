cmake_minimum_required(VERSION 3.16)
project(spiral C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_library(spiral_core STATIC
    src/spiral_layout.c
    src/spiral_config.c
    src/spiral_widgets.c
    src/spiral_settings.c
    src/spiral_apps.c
)

target_include_directories(spiral_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(spiral_core PUBLIC
    m
)

target_compile_options(spiral_core PRIVATE
    -Wall -Wextra -Wno-unused-parameter -D_DEFAULT_SOURCE
)
