cmake_minimum_required(VERSION 3.16)
project(spiral VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(WLR REQUIRED wlroots-0.20)
pkg_check_modules(WAYLAND_SERVER REQUIRED wayland-server)
pkg_check_modules(LIBINPUT REQUIRED libinput)
pkg_check_modules(XKBCOMMON REQUIRED xkbcommon)
pkg_check_modules(CAIRO REQUIRED cairo)
pkg_check_modules(PANGOCAIRO REQUIRED pangocairo)
pkg_check_modules(CURL REQUIRED libcurl>=7.85.0)
pkg_check_modules(JSONC REQUIRED json-c)
pkg_check_modules(SQLITE3 REQUIRED sqlite3)
pkg_check_modules(PIXMAN REQUIRED pixman-1)
pkg_check_modules(PAM REQUIRED pam)
pkg_check_modules(SYSTEMD REQUIRED libsystemd)
pkg_check_modules(XCB REQUIRED xcb xcb-icccm)
pkg_check_modules(GDK_PIXBUF gdk-pixbuf-2.0)

find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
set(XDG_SHELL_XML "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml")
set(XDG_SHELL_PROTOCOL_H "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.h")

add_custom_command(
    OUTPUT "${XDG_SHELL_PROTOCOL_H}"
    COMMAND ${WAYLAND_SCANNER} server-header "${XDG_SHELL_XML}" "${XDG_SHELL_PROTOCOL_H}"
    DEPENDS "${XDG_SHELL_XML}"
    COMMENT "Generating xdg-shell-protocol.h"
)

# Layer-shell is not in wayland-protocols, so its XML is vendored here.
set(LAYER_SHELL_XML "${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-layer-shell-unstable-v1.xml")
set(LAYER_SHELL_PROTOCOL_H "${CMAKE_CURRENT_BINARY_DIR}/wlr-layer-shell-unstable-v1-protocol.h")

add_custom_command(
    OUTPUT "${LAYER_SHELL_PROTOCOL_H}"
    COMMAND ${WAYLAND_SCANNER} server-header "${LAYER_SHELL_XML}" "${LAYER_SHELL_PROTOCOL_H}"
    DEPENDS "${LAYER_SHELL_XML}"
    COMMENT "Generating wlr-layer-shell-unstable-v1-protocol.h"
)

# wlroots' output power header includes this generated one; the XML is vendored.
set(OUTPUT_POWER_XML "${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-output-power-management-unstable-v1.xml")
set(OUTPUT_POWER_PROTOCOL_H "${CMAKE_CURRENT_BINARY_DIR}/wlr-output-power-management-unstable-v1-protocol.h")

add_custom_command(
    OUTPUT "${OUTPUT_POWER_PROTOCOL_H}"
    COMMAND ${WAYLAND_SCANNER} server-header "${OUTPUT_POWER_XML}" "${OUTPUT_POWER_PROTOCOL_H}"
    DEPENDS "${OUTPUT_POWER_XML}"
    COMMENT "Generating wlr-output-power-management-unstable-v1-protocol.h"
)

add_library(spiral_core STATIC
    src/spiral_layout.c
    src/spiral_config.c
    src/spiral_widgets.c
    src/spiral_learner.c
    src/spiral_actions.c
    src/spiral_db.c
    src/spiral_llm.c
    src/spiral_settings.c
    src/spiral_apps.c
    src/spiral_search.c
    src/spiral_notify.c
    src/spiral_weather.c
    src/spiral_osd.c
    src/spiral_shot_path.c
    src/spiral_switcher.c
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
    src/spiral_media.c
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

# Everything but main() and PAM, so the compositor test can link the same objects.
add_library(spiral_server OBJECT
    src/spiral_render.c
    src/spiral_compositor.c
    src/spiral_seat.c
    src/spiral_pointer.c
    src/spiral_ime.c
    src/spiral_keys.c
    src/spiral_sub.c
    src/spiral_window.c
    src/spiral_switcher_view.c
    src/spiral_output.c
    src/spiral_capture.c
    src/spiral_gpu.c
    src/spiral_input.c
    src/spiral_layer.c
    src/spiral_xwayland.c
    src/spiral_lock.c
    src/spiral_toast.c
    src/spiral_bus.c
    src/spiral_session.c
    src/spiral_mediakeys.c
    src/spiral_power.c
    "${XDG_SHELL_PROTOCOL_H}"
    "${LAYER_SHELL_PROTOCOL_H}"
    "${OUTPUT_POWER_PROTOCOL_H}"
)

target_include_directories(spiral_server PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}
    ${WLR_INCLUDE_DIRS}
    ${WAYLAND_SERVER_INCLUDE_DIRS}
    ${LIBINPUT_INCLUDE_DIRS}
    ${XKBCOMMON_INCLUDE_DIRS}
    ${CAIRO_INCLUDE_DIRS}
    ${PANGOCAIRO_INCLUDE_DIRS}
    ${PIXMAN_INCLUDE_DIRS}
    ${PAM_INCLUDE_DIRS}
    ${SYSTEMD_INCLUDE_DIRS}
    ${XCB_INCLUDE_DIRS}
)

target_compile_definitions(spiral_server PUBLIC
    WLR_USE_UNSTABLE
    _POSIX_C_SOURCE=200809L
)

target_compile_options(spiral_server PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

target_link_libraries(spiral_server PUBLIC
    spiral_ui
    spiral_core
    ${WLR_LIBRARIES}
    ${WAYLAND_SERVER_LIBRARIES}
    ${LIBINPUT_LIBRARIES}
    ${XKBCOMMON_LIBRARIES}
    ${CAIRO_LIBRARIES}
    ${PANGOCAIRO_LIBRARIES}
    ${PIXMAN_LIBRARIES}
    ${SYSTEMD_LIBRARIES}
    ${XCB_LIBRARIES}
    Threads::Threads
    m
)

add_executable(spiral src/main.c src/spiral_auth.c)
target_link_libraries(spiral PRIVATE spiral_server ${PAM_LIBRARIES})
target_compile_definitions(spiral PRIVATE
    _POSIX_C_SOURCE=200809L
    SPIRAL_VERSION="${PROJECT_VERSION}"
)
target_compile_options(spiral PRIVATE -Wall -Wextra -Wno-unused-parameter)

enable_testing()
add_executable(test_spiral tests/test_spiral.c src/spiral_input.c src/spiral_session.c)
target_include_directories(test_spiral PRIVATE ${XKBCOMMON_INCLUDE_DIRS})
target_link_libraries(test_spiral PRIVATE spiral_core ${XKBCOMMON_LIBRARIES})
target_compile_options(test_spiral PRIVATE -UNDEBUG -Wall -Wextra -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L)
add_test(NAME spiral_unit_tests COMMAND test_spiral)

add_executable(test_media tests/test_media.c)
target_link_libraries(test_media PRIVATE spiral_ui)
target_compile_options(test_media PRIVATE -UNDEBUG -Wall -Wextra)
add_test(NAME spiral_media_tests COMMAND test_media "${CMAKE_CURRENT_SOURCE_DIR}/docs/preview.png")
set_tests_properties(spiral_media_tests PROPERTIES TIMEOUT 10)

# Headless compositor test: a real server and real Wayland clients in one process.
pkg_check_modules(WAYLAND_CLIENT REQUIRED wayland-client)
set(TEST_PROTOCOLS)
foreach(xml "${XDG_SHELL_XML}" "${LAYER_SHELL_XML}" "${OUTPUT_POWER_XML}"
        "${WAYLAND_PROTOCOLS_DIR}/staging/xdg-activation/xdg-activation-v1.xml"
        "${WAYLAND_PROTOCOLS_DIR}/staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml"
        "${WAYLAND_PROTOCOLS_DIR}/staging/ext-image-capture-source/ext-image-capture-source-v1.xml"
        "${WAYLAND_PROTOCOLS_DIR}/staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml"
        "${WAYLAND_PROTOCOLS_DIR}/unstable/pointer-constraints/pointer-constraints-unstable-v1.xml"
        "${WAYLAND_PROTOCOLS_DIR}/unstable/relative-pointer/relative-pointer-unstable-v1.xml"
        "${WAYLAND_PROTOCOLS_DIR}/unstable/text-input/text-input-unstable-v3.xml"
        "${CMAKE_CURRENT_SOURCE_DIR}/protocols/input-method-unstable-v2.xml"
        "${CMAKE_CURRENT_SOURCE_DIR}/protocols/virtual-keyboard-unstable-v1.xml")
    get_filename_component(name "${xml}" NAME_WE)
    set(header "${CMAKE_CURRENT_BINARY_DIR}/${name}-client-protocol.h")
    set(code "${CMAKE_CURRENT_BINARY_DIR}/${name}-protocol.c")
    add_custom_command(
        OUTPUT "${header}" "${code}"
        COMMAND ${WAYLAND_SCANNER} client-header "${xml}" "${header}"
        COMMAND ${WAYLAND_SCANNER} private-code "${xml}" "${code}"
        DEPENDS "${xml}")
    list(APPEND TEST_PROTOCOLS "${header}" "${code}")
endforeach()
add_executable(test_compositor tests/test_compositor.c tests/client.c ${TEST_PROTOCOLS})
target_link_libraries(test_compositor PRIVATE spiral_server ${WAYLAND_CLIENT_LIBRARIES})
target_include_directories(test_compositor PRIVATE ${WAYLAND_CLIENT_INCLUDE_DIRS})
target_compile_definitions(test_compositor PRIVATE _GNU_SOURCE)
target_compile_options(test_compositor PRIVATE -UNDEBUG -Wall -Wextra -Wno-unused-parameter)
foreach(group windows popups dnd layer lock switcher pointer ime power capture sub notify gpu)
    add_test(NAME spiral_compositor_${group} COMMAND test_compositor ${group})
    set_tests_properties(spiral_compositor_${group} PROPERTIES TIMEOUT 60)
endforeach()

install(TARGETS spiral RUNTIME DESTINATION bin)
install(FILES data/spiral.desktop DESTINATION share/wayland-sessions)
install(FILES data/spiral-portals.conf DESTINATION share/xdg-desktop-portal)
# Installs the lock screen's PAM service only when the prefix is /usr.
if(CMAKE_INSTALL_PREFIX STREQUAL "/usr")
    install(FILES data/spiral.pam DESTINATION /etc/pam.d RENAME spiral)
endif()
