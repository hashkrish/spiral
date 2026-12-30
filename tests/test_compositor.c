/* Integration tests: the real compositor on the headless backend, driven through
 * fake input devices, with real Wayland clients on the same thread.
 *
 *   test_compositor [windows|popups|dnd|layer|lock|switcher|pointer|ime|power|
 *                    capture|sub|notify|gpu]...   (default: all)
 */
#include "client.h"
#include "spiral_auth.h"
#include "spiral_capture.h"
#include "spiral_internal.h"

#include <fcntl.h>
#include <ftw.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/interfaces/wlr_pointer.h>
#include <wlr/backend/headless.h>
#include <wlr/backend/multi.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>

#define PASSWORD "sesame"
#define OUT_W 1280
#define OUT_H 720

/* Replaces src/spiral_auth.c: PAM must never run from a test, since failed
 * attempts can lock the user's account. The lock screen runs
 * /proc/self/exe --auth-helper, which is this binary. */
int spiral_auth_helper(void) {
    char buf[512];
    size_t len = 0;
    ssize_t n;
    while (len < sizeof(buf) - 1 &&
           (n = read(STDIN_FILENO, buf + len, sizeof(buf) - 1 - len)) > 0)
        len += (size_t)n;
    buf[len] = '\0';
    if (strcmp(buf, PASSWORD) != 0) return 1;
    return write(STDOUT_FILENO, "1", 1) == 1 ? 0 : 1;
}

/* Harness */

static struct spiral_server server;
static struct wlr_keyboard keyboard;
static struct wlr_pointer pointer;
static const struct wlr_keyboard_impl keyboard_impl = { .name = "test-keyboard" };
static const struct wlr_pointer_impl pointer_impl = { .name = "test-pointer" };
static struct client *clients[8];
static int nclients;
static const char *group = "setup";
static int checks;
static uint32_t now_msec;

#define FAIL(...) do { \
    fprintf(stderr, "FAIL [%s] %s:%d: ", group, __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); \
    fputc('\n', stderr); \
    exit(1); \
} while (0)

#define CHECK(cond) do { checks++; if (!(cond)) FAIL("%s", #cond); } while (0)

static long monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* One turn of both event loops. Blocks at most timeout_ms, on the server. */
static void pump(int timeout_ms) {
    for (int i = 0; i < nclients; i++) wl_display_flush(clients[i]->display);
    wl_event_loop_dispatch(server.event_loop, timeout_ms);
    wl_display_flush_clients(server.wl_display);
    for (int i = 0; i < nclients; i++) {
        struct wl_display *d = clients[i]->display;
        while (wl_display_prepare_read(d) != 0) wl_display_dispatch_pending(d);
        struct pollfd pfd = { .fd = wl_display_get_fd(d), .events = POLLIN };
        if (poll(&pfd, 1, 0) > 0) wl_display_read_events(d);
        else wl_display_cancel_read(d);
        wl_display_dispatch_pending(d);
        if (wl_display_get_error(d)) {
            const struct wl_interface *iface = NULL;
            uint32_t id = 0, code = wl_display_get_protocol_error(d, &iface, &id);
            FAIL("client %d disconnected: error %d, %s code %u", i,
                 wl_display_get_error(d), iface ? iface->name : "-", code);
        }
    }
}

/* Pump until cond holds. The deadline only bounds a failing run. */
#define UNTIL(cond) do { \
    long deadline_ = monotonic_ms() + 20000; \
    checks++; \
    while (!(cond)) { \
        if (monotonic_ms() > deadline_) FAIL("timed out waiting for: %s", #cond); \
        pump(5); \
    } \
} while (0)

static void sync_done(void *data, struct wl_callback *cb, uint32_t serial) {
    wl_callback_destroy(cb);
    --*(int *)data;
}
static const struct wl_callback_listener sync_listener = { .done = sync_done };

/* Round trip every client, twice: what one client's requests cause for another
 * is only delivered on the second round. Afterwards "nothing arrived" means
 * something. */
static void settle(void) {
    for (int round = 0; round < 2; round++) {
        int pending = nclients;
        for (int i = 0; i < nclients; i++)
            wl_callback_add_listener(wl_display_sync(clients[i]->display),
                                     &sync_listener, &pending);
        if (!nclients) pump(0);
        UNTIL(pending == 0);
    }
}

static struct client *connect_client(void) {
    struct client *c = client_connect(server.socket_name);
    CHECK(c != NULL);
    CHECK(nclients < 8);
    clients[nclients++] = c;
    UNTIL(client_ready(c));
    settle();
    return c;
}

static void disconnect_client(struct client *c) {
    for (int i = 0; i < nclients; i++) {
        if (clients[i] != c) continue;
        memmove(&clients[i], &clients[i + 1], (--nclients - i) * sizeof(*clients));
        break;
    }
    client_disconnect(c);
}

/* Input, through the same signals a real backend uses. */

static void key(uint32_t code, bool pressed) {
    struct wlr_keyboard_key_event ev = {
        .time_msec = ++now_msec,
        .keycode = code,
        .update_state = true,
        .state = pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED,
    };
    wlr_keyboard_notify_key(&keyboard, &ev);
}

static void tap(uint32_t code) {
    key(code, true);
    key(code, false);
}

static void chord(uint32_t mod, uint32_t code) {
    key(mod, true);
    tap(code);
    key(mod, false);
    settle();
}

static void move(double x, double y) {
    struct wlr_pointer_motion_absolute_event ev = {
        .pointer = &pointer, .time_msec = ++now_msec, .x = x / OUT_W, .y = y / OUT_H,
    };
    wl_signal_emit_mutable(&pointer.events.motion_absolute, &ev);
    wl_signal_emit_mutable(&pointer.events.frame, &pointer);
    settle();
}

static void button(bool pressed) {
    struct wlr_pointer_button_event ev = {
        .pointer = &pointer,
        .time_msec = ++now_msec,
        .button = BTN_LEFT,
        .state = pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED,
    };
    wlr_pointer_notify_button(&pointer, &ev);
    wl_signal_emit_mutable(&pointer.events.frame, &pointer);
    settle();
}

/* Server side helpers */

/* Spiral only focuses a new window it launched itself. Stand in for the launch:
 * the client is in this process, so our session is the launched one. */
static void expect_launch(void) {
    server.launch_session = getsid(0);
    server.launch_deadline = spiral_monotonic_seconds() + 3600;
    server.last_launched_widget = -1;
}

static struct surface *open_window(struct client *c, const char *app_id) {
    expect_launch();
    struct surface *s = client_toplevel(c, app_id);
    UNTIL(c->kb_focus == s->wl);
    settle();
    return s;
}

static struct spiral_toplevel *server_toplevel(const char *app_id) {
    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server.toplevels, link) {
        const char *id = spiral_tl_app_id(tl);
        if (id && strcmp(id, app_id) == 0) return tl;
    }
    FAIL("no server toplevel '%s'", app_id);
}

static bool focused_is(const char *app_id) {
    return server.focused && strcmp(spiral_tl_app_id(server.focused), app_id) == 0;
}

static struct wlr_surface *seat_keyboard_surface(void) {
    return server.seat->keyboard_state.focused_surface;
}

static struct wlr_scene_node *node_at(double x, double y) {
    double sx, sy;
    return wlr_scene_node_at(&server.scene->tree.node, x, y, &sx, &sy);
}

static struct wlr_surface *surface_at(double x, double y) {
    struct wlr_scene_node *node = node_at(x, y);
    if (!node || node->type != WLR_SCENE_NODE_BUFFER) return NULL;
    struct wlr_scene_surface *ss =
        wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
    return ss ? ss->surface : NULL;
}

static bool under_lock_tree(struct wlr_scene_node *node) {
    while (node && node != &server.lock_tree->node)
        node = node->parent ? &node->parent->node : NULL;
    return node != NULL;
}

/* Setup and teardown */

static int remove_entry(const char *path, const struct stat *st, int type, struct FTW *ftw) {
    return remove(path);
}

static char tmp[64];

static void remove_tmp(void) {
    if (tmp[0]) nftw(tmp, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
}

static void set_dir(const char *var, const char *name) {
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", tmp, name);
    if (mkdir(path, 0700) != 0) FAIL("mkdir %s", path);
    setenv(var, path, 1);
}

/* Nothing of the user's session, config or buses is reachable afterwards. */
static void isolate(void) {
    snprintf(tmp, sizeof(tmp), "/tmp/spiral-test-XXXXXX");
    if (!mkdtemp(tmp)) FAIL("mkdtemp");
    atexit(remove_tmp);
    set_dir("HOME", "home");
    set_dir("XDG_CONFIG_HOME", "config");
    set_dir("XDG_DATA_HOME", "data");
    set_dir("XDG_STATE_HOME", "state");
    set_dir("XDG_CACHE_HOME", "cache");
    set_dir("XDG_RUNTIME_DIR", "run");
    set_dir("XDG_DATA_DIRS", "share");
    set_dir("XDG_CONFIG_DIRS", "etc");

    char nobus[128];
    snprintf(nobus, sizeof(nobus), "unix:path=%s/no-bus", tmp);
    setenv("DBUS_SESSION_BUS_ADDRESS", nobus, 1);
    setenv("DBUS_SYSTEM_BUS_ADDRESS", nobus, 1);
    setenv("WLR_BACKENDS", "headless", 1);
    setenv("WLR_RENDERER", "pixman", 1);
    setenv("WLR_HEADLESS_OUTPUTS", "1", 1);
    static const char *const unset[] = {
        "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "DISPLAY", "XDG_SESSION_ID",
        "XKB_DEFAULT_RULES", "XKB_DEFAULT_MODEL", "XKB_DEFAULT_LAYOUT",
        "XKB_DEFAULT_VARIANT", "XKB_DEFAULT_OPTIONS",
    };
    for (size_t i = 0; i < sizeof(unset) / sizeof(*unset); i++) unsetenv(unset[i]);
}

static void start(void) {
    char config[128];
    snprintf(config, sizeof(config), "%s/spiral.conf", tmp);
    FILE *fp = fopen(config, "w");
    CHECK(fp != NULL);
    fputs("auto_add_apps = false\nweather_fetch = false\nlock_after_min = 0\nscale = 1\n", fp);
    fclose(fp);

    CHECK(spiral_server_init(&server, config, 0, NULL, false, NULL) == 0);
    CHECK(server.session == NULL); /* never a real session */
    CHECK(wlr_backend_start(server.backend));
    UNTIL(!wl_list_empty(&server.outputs));
    CHECK(spiral_primary_output(&server)->width == OUT_W);
    CHECK(spiral_primary_output(&server)->height == OUT_H);

    wlr_keyboard_init(&keyboard, &keyboard_impl, "test-keyboard");
    wl_signal_emit_mutable(&server.backend->events.new_input, &keyboard.base);
    wlr_pointer_init(&pointer, &pointer_impl, "test-pointer");
    wl_signal_emit_mutable(&server.backend->events.new_input, &pointer.base);
    CHECK(server.home_visible);
}

/* Clients still connected are left for spiral_server_destroy to drop. */
static void stop(void) {
    wlr_keyboard_finish(&keyboard);
    wlr_pointer_finish(&pointer);
    CHECK(wl_list_empty(&server.keyboards));
    spiral_server_destroy(&server);
    while (nclients) disconnect_client(clients[0]);
}

/* Tests */

static void test_windows(void) {
    struct client *a = connect_client(), *b = connect_client();

    /* A window nobody asked for must not take over. */
    struct surface *stray = client_toplevel(a, "stray");
    UNTIL(stray->configures > 0);
    settle();
    CHECK(server.home_visible && !server.focused);
    CHECK(a->kb_focus == NULL);
    surface_destroy(stray);
    settle();
    CHECK(wl_list_empty(&server.toplevels));

    struct surface *wa = open_window(a, "app-a");
    CHECK(focused_is("app-a") && !server.home_visible);
    CHECK(wa->w == OUT_W && wa->h == OUT_H);
    CHECK(wa->fullscreen && wa->activated);
    CHECK(surface_at(5, 5) == spiral_tl_surface(server.focused));
    CHECK(surface_at(OUT_W - 5, OUT_H - 5) == spiral_tl_surface(server.focused));

    tap(KEY_A);
    settle();
    CHECK(a->keys == 1 && a->last_key == KEY_A);
    CHECK(b->keys == 0);

    /* F9 to Home and back */
    tap(KEY_F9);
    settle();
    CHECK(server.home_visible);
    CHECK(a->kb_focus == NULL && seat_keyboard_surface() == NULL);
    CHECK(!wa->activated);
    CHECK(surface_at(5, 5) == NULL);
    int keys = a->keys;
    tap(KEY_A);
    settle();
    CHECK(a->keys == keys);
    tap(KEY_F9);
    settle();
    CHECK(!server.home_visible && a->kb_focus == wa->wl && wa->activated);

    struct surface *wb = open_window(b, "app-b");
    CHECK(focused_is("app-b"));
    CHECK(a->kb_focus == NULL && !wa->activated && wb->activated);
    keys = a->keys;
    int bkeys = b->keys;
    tap(KEY_A);
    settle();
    CHECK(a->keys == keys && b->keys == bkeys + 1);

    /* A second window from the same client, unasked for, still no focus. */
    struct surface *stray2 = client_toplevel(a, "stray2");
    UNTIL(stray2->configures > 0);
    settle();
    CHECK(focused_is("app-b") && b->kb_focus == wb->wl && a->kb_focus == NULL);
    surface_destroy(stray2);
    settle();

    /* Alt+Tab commits on Alt release. */
    chord(KEY_LEFTALT, KEY_TAB);
    CHECK(focused_is("app-a"));
    CHECK(a->kb_focus == wa->wl && b->kb_focus == NULL);
    CHECK(surface_at(5, 5) == spiral_tl_surface(server.focused));
    keys = a->keys;
    bkeys = b->keys;
    tap(KEY_A);
    settle();
    CHECK(a->keys == keys + 1 && b->keys == bkeys);
    chord(KEY_LEFTALT, KEY_TAB);
    CHECK(focused_is("app-b") && b->kb_focus == wb->wl && a->kb_focus == NULL);

    /* Close by keybinding: the client is asked, then closes. */
    chord(KEY_LEFTALT, KEY_C);
    CHECK(wb->close_requested && !wa->close_requested);
    surface_destroy(wb);
    settle();
    CHECK(server.home_visible && !server.focused);
    CHECK(a->kb_focus == NULL && b->kb_focus == NULL);
    CHECK(seat_keyboard_surface() == NULL);

    chord(KEY_LEFTALT, KEY_TAB);
    CHECK(focused_is("app-a") && a->kb_focus == wa->wl);

    /* The focused client dies. */
    disconnect_client(a);
    UNTIL(wl_list_empty(&server.toplevels));
    CHECK(server.home_visible && !server.focused);
    CHECK(seat_keyboard_surface() == NULL);
}

/* Popup position in layout coordinates, the parent window being at the origin. */
static void check_on_screen(const struct surface *p, int parent_x, int parent_y) {
    int x = parent_x + p->x, y = parent_y + p->y;
    checks++;
    if (x < 0 || y < 0 || x + p->w > OUT_W || y + p->h > OUT_H)
        FAIL("popup off screen: %d,%d %dx%d", x, y, p->w, p->h);
}

static void test_popups(void) {
    struct client *a = connect_client();
    struct surface *win = open_window(a, "app-a");
    const uint32_t slide = XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
                           XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y;
    const uint32_t flip = XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X |
                          XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y;

    /* Control: a popup that allows no adjustment does hang off the screen. */
    struct surface *p = client_popup(win, OUT_W - 10, OUT_H - 10, 200, 100, 0);
    UNTIL(p->configures > 0);
    CHECK(p->x + p->w > OUT_W && p->y + p->h > OUT_H);
    surface_destroy(p);

    p = client_popup(win, OUT_W - 10, OUT_H - 10, 200, 100, flip);
    UNTIL(p->configures > 0);
    CHECK(p->w == 200 && p->h == 100);
    check_on_screen(p, 0, 0);
    surface_destroy(p);

    p = client_popup(win, OUT_W - 10, OUT_H - 10, 200, 100, slide);
    UNTIL(p->configures > 0);
    CHECK(p->x == OUT_W - 200 && p->y == OUT_H - 100);
    CHECK(p->w == 200 && p->h == 100);
    settle();
    CHECK(surface_at(OUT_W - 100, OUT_H - 50) != spiral_tl_surface(server.focused));
    CHECK(surface_at(OUT_W - 100, OUT_H - 50) != NULL);

    /* A submenu is constrained against the screen, not against its parent. */
    struct surface *sub = client_popup(p, 190, 90, 200, 100, slide);
    UNTIL(sub->configures > 0);
    check_on_screen(sub, p->x, p->y);

    /* Unmapping the parent window dismisses the whole popup chain. */
    surface_unmap(win);
    UNTIL(p->popup_done && sub->popup_done);
    CHECK(server.home_visible && !server.focused);
    surface_destroy(sub);
    surface_destroy(p);
    surface_destroy(win);
    settle();
    CHECK(wl_list_empty(&server.toplevels));

    /* The client dies with a popup open. */
    win = open_window(a, "app-a");
    p = client_popup(win, 100, 100, 200, 100, slide);
    UNTIL(p->configures > 0);
    settle();
    disconnect_client(a);
    UNTIL(wl_list_empty(&server.toplevels));
    CHECK(surface_at(150, 150) == NULL);
}

/* Press on the source window and start a drag with that press's serial. */
static void begin_drag(struct client *c, struct surface *origin, double x, double y) {
    move(x, y);
    UNTIL(c->ptr_focus == origin->wl);
    button(true);
    CHECK(c->button_serial != 0);
    client_start_drag(c, origin, c->button_serial);
    settle();
    CHECK(server.seat->drag != NULL);
}

/* The drop target reads the data the source writes, then finishes the offer. */
static void receive(struct client *src, struct client *dst) {
    CHECK(dst->offer != NULL && dst->offer_has_mime);
    int fds[2];
    CHECK(pipe2(fds, O_CLOEXEC | O_NONBLOCK) == 0);
    wl_data_offer_receive(dst->offer, TEST_MIME, fds[1]);
    close(fds[1]);
    UNTIL(src->source_sent);
    char buf[16] = {0};
    CHECK(read(fds[0], buf, sizeof(buf)) == 7 && memcmp(buf, "dragged", 7) == 0);
    close(fds[0]);
    wl_data_offer_finish(dst->offer);
    UNTIL(src->source_finished);
    CHECK(src->source_dropped); /* wlroots also sends cancelled once finished */
    client_source_destroy(src);
    settle();
}

static void test_dnd(void) {
    struct client *a = connect_client(), *b = connect_client();
    struct surface *wa = open_window(a, "app-a");
    struct surface *panel = client_layer(b, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP, 400, 100, 0, 0);
    UNTIL(panel->configures > 0);
    settle();

    /* Within one window */
    begin_drag(a, wa, 100, 400);
    move(300, 500);
    UNTIL(a->drag_over == wa->wl);
    button(false);
    CHECK(a->drops == 1 && server.seat->drag == NULL);
    receive(a, a);
    CHECK(a->kb_focus == wa->wl);

    /* Onto another client's surface */
    begin_drag(a, wa, 100, 400);
    move(OUT_W / 2, 50);
    UNTIL(b->drag_over == panel->wl);
    CHECK(a->drag_over == NULL);
    button(false);
    CHECK(b->drops == 1 && a->drops == 1);
    receive(a, b);

    /* A made-up serial starts nothing. */
    move(100, 400);
    button(true);
    client_start_drag(a, wa, a->button_serial + 1000);
    UNTIL(a->source_cancelled);
    CHECK(server.seat->drag == NULL);
    client_source_destroy(a);
    button(false);

    /* The source goes away mid-drag. */
    begin_drag(a, wa, 100, 400);
    move(OUT_W / 2, 50);
    UNTIL(b->drag_over == panel->wl);
    int leaves = b->drag_leaves;
    client_source_destroy(a);
    UNTIL(b->drag_leaves == leaves + 1);
    CHECK(server.seat->drag == NULL && b->drops == 1);
    button(false);
    CHECK(a->kb_focus == wa->wl);

    /* Into another window, switching with Alt+Tab while dragging */
    struct surface *wb = open_window(b, "app-b");
    chord(KEY_LEFTALT, KEY_TAB);
    CHECK(focused_is("app-a") && a->kb_focus == wa->wl);
    begin_drag(a, wa, 100, 400);
    chord(KEY_LEFTALT, KEY_TAB);
    CHECK(focused_is("app-b"));
    move(300, 500);
    UNTIL(b->drag_over == wb->wl);
    button(false);
    CHECK(b->drops == 2 && server.seat->drag == NULL);
    CHECK(b->kb_focus == wb->wl && a->kb_focus == NULL);
    receive(a, b);

    /* The source client dies mid-drag. */
    begin_drag(b, wb, 100, 400);
    move(OUT_W / 2, 50);
    UNTIL(b->drag_over == panel->wl);
    move(100, 400);
    UNTIL(b->drag_over == wb->wl);
    disconnect_client(b);
    UNTIL(server.seat->drag == NULL);
    button(false);
    UNTIL(server.home_visible);
    CHECK(seat_keyboard_surface() == NULL);
    CHECK(a->kb_focus == NULL);
}

static void test_layer(void) {
    struct client *a = connect_client(), *b = connect_client();
    struct surface *wa = open_window(a, "app-a");

    struct surface *bar = client_layer(b, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
        0, 40, 40, 0);
    UNTIL(bar->configures > 0 && wa->h == OUT_H - 40);
    settle();
    CHECK(bar->w == OUT_W && bar->h == 40 && wa->w == OUT_W);
    struct wlr_box usable = spiral_primary_output(&server)->usable;
    CHECK(usable.x == 0 && usable.y == 40 && usable.width == OUT_W && usable.height == OUT_H - 40);
    int x, y;
    wlr_scene_node_coords(&server.focused->scene_tree->node, &x, &y);
    CHECK(x == 0 && y == 40);
    CHECK(a->kb_focus == wa->wl && b->kb_focus == NULL); /* a bar takes no keys */

    /* Popups stay out of the reserved strip too. */
    struct surface *p = client_popup(wa, 100, 0, 200, 100,
                                     XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
    UNTIL(p->configures > 0);
    CHECK(p->y >= 0);
    surface_destroy(p);
    settle();

    struct surface *dialog = client_layer(b, 0, 300, 200, 0,
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    UNTIL(b->kb_focus == dialog->wl);
    settle();
    CHECK(a->kb_focus == NULL);
    int keys = a->keys, bkeys = b->keys;
    tap(KEY_A);
    tap(KEY_F9); /* the surface owns the keyboard, Spiral's binding included */
    settle();
    CHECK(a->keys == keys && b->keys == bkeys + 2);
    CHECK(!server.home_visible);
    /* Clicking the window does not take an exclusive surface's keyboard. */
    move(50, 500);
    button(true);
    button(false);
    CHECK(b->kb_focus == dialog->wl && a->kb_focus == NULL);

    surface_destroy(dialog);
    UNTIL(a->kb_focus == wa->wl);
    settle();
    CHECK(b->kb_focus == NULL);

    /* On demand: the click decides. */
    struct surface *menu = client_layer(b, ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT, 100, 100, 0,
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND);
    UNTIL(menu->configures > 0);
    settle();
    CHECK(a->kb_focus == wa->wl);
    move(50, OUT_H / 2 + 20);
    button(true);
    button(false);
    CHECK(b->kb_focus == menu->wl && a->kb_focus == NULL);
    move(600, 500);
    button(true);
    button(false);
    CHECK(a->kb_focus == wa->wl && b->kb_focus == NULL);

    surface_destroy(bar);
    UNTIL(wa->h == OUT_H);
    settle();
    CHECK(spiral_primary_output(&server)->usable.y == 0);
    /* menu stays mapped: teardown must cope with it. */
}

static void type_word(const char *word) {
    static const struct { char c; uint32_t code; } map[] = {
        {'s', KEY_S}, {'e', KEY_E}, {'a', KEY_A}, {'m', KEY_M}, {'w', KEY_W},
        {'r', KEY_R}, {'o', KEY_O}, {'n', KEY_N}, {'g', KEY_G},
    };
    for (; *word; word++) {
        size_t i = 0;
        while (i < sizeof(map) / sizeof(*map) && map[i].c != *word) i++;
        CHECK(i < sizeof(map) / sizeof(*map));
        tap(map[i].code);
    }
}

struct seen {
    int keys, buttons, motions, ptr_enters, kb_enters, drag_enters;
};

static struct seen seen_by(const struct client *c) {
    return (struct seen){ c->keys, c->buttons, c->ptr_motions, c->ptr_enters,
                          c->kb_enters, c->drag_enters };
}

static void check_nothing_new(const struct client *c, struct seen before) {
    CHECK(c->keys == before.keys);
    CHECK(c->buttons == before.buttons);
    CHECK(c->ptr_motions == before.motions);
    CHECK(c->ptr_enters == before.ptr_enters);
    CHECK(c->kb_enters == before.kb_enters);
    CHECK(c->drag_enters == before.drag_enters);
    CHECK(c->kb_focus == NULL && c->ptr_focus == NULL);
}

static void check_locked_screen(void) {
    CHECK(server.locked);
    CHECK(seat_keyboard_surface() == NULL);
    CHECK(server.seat->pointer_state.focused_surface == NULL);
    static const int points[][2] = {
        {0, 0}, {OUT_W - 1, 0}, {0, OUT_H - 1}, {OUT_W - 1, OUT_H - 1}, {OUT_W / 2, OUT_H / 2},
    };
    for (size_t i = 0; i < sizeof(points) / sizeof(*points); i++) {
        CHECK(under_lock_tree(node_at(points[i][0], points[i][1])));
        CHECK(surface_at(points[i][0], points[i][1]) == NULL);
    }
}

static void test_lock(void) {
    struct client *a = connect_client(), *b = connect_client();
    struct surface *wa = open_window(a, "app-a");
    struct surface *wb = open_window(b, "app-b");

    /* Control: xdg-activation does move focus when unlocked. */
    client_request_token(a);
    UNTIL(a->token[0]);
    expect_launch();
    snprintf(server.launch_token, sizeof(server.launch_token), "%s", a->token);
    xdg_activation_v1_activate(a->activation, a->token, wa->wl);
    UNTIL(a->kb_focus == wa->wl);
    chord(KEY_LEFTALT, KEY_TAB);
    CHECK(focused_is("app-b") && b->kb_focus == wb->wl);

    move(200, 200);
    UNTIL(b->ptr_focus == wb->wl);
    chord(KEY_LEFTMETA, KEY_L);
    CHECK(server.locked);
    CHECK(a->kb_focus == NULL && b->kb_focus == NULL && b->ptr_focus == NULL);
    check_locked_screen();
    struct seen sa = seen_by(a), sb = seen_by(b);

    /* Every key goes to the password field. */
    type_word("sesame");
    settle();
    CHECK(server.lock_len == strlen(PASSWORD) &&
          memcmp(server.lock_password, PASSWORD, server.lock_len) == 0);
    tap(KEY_ESC);
    CHECK(server.lock_len == 0);
    chord(KEY_LEFTALT, KEY_TAB);
    chord(KEY_LEFTALT, KEY_C);
    tap(KEY_F9);
    tap(KEY_ESC);
    settle();
    CHECK(focused_is("app-b") && !server.home_visible);
    CHECK(!wa->close_requested && !wb->close_requested);

    /* Pointer input reaches nobody. */
    move(300, 300);
    button(true);
    button(false);
    move(OUT_W - 5, 5);
    check_locked_screen();

    /* Nobody gains focus: direct requests, activation, new surfaces. */
    spiral_focus_toplevel(&server, server_toplevel("app-a"));
    spiral_restore_keyboard_focus(&server);
    spiral_keyboard_enter(&server, spiral_tl_surface(server.focused));
    expect_launch();
    snprintf(server.launch_token, sizeof(server.launch_token), "%s", a->token);
    xdg_activation_v1_activate(a->activation, a->token, wa->wl);
    settle();
    CHECK(focused_is("app-b"));

    expect_launch();
    struct surface *late = client_toplevel(a, "late");
    UNTIL(late->configures > 0);
    settle();
    CHECK(focused_is("app-b"));
    struct surface *layer = client_layer(a, 0, 300, 200, 0,
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    UNTIL(layer->configures > 0);
    settle();
    struct surface *popup = client_popup(wb, 10, 10, 200, 100, 0);
    UNTIL(popup->configures > 0);
    settle();
    client_start_drag(b, wb, b->button_serial);
    UNTIL(b->source_cancelled);
    client_source_destroy(b);
    CHECK(server.seat->drag == NULL);
    move(100, 100);
    button(true);
    button(false);
    check_locked_screen();
    check_nothing_new(a, sa);
    check_nothing_new(b, sb);
    surface_destroy(popup);
    surface_destroy(layer);
    surface_destroy(late);
    settle();
    check_locked_screen();

    /* Wrong password */
    type_word("wrong");
    tap(KEY_ENTER);
    CHECK(server.auth_fd >= 0 && server.lock_len == 0);
    type_word("sesame"); /* ignored while the check runs */
    CHECK(server.lock_len == 0);
    UNTIL(server.auth_fd < 0);
    settle();
    CHECK(server.locked && server.lock_failed);
    check_locked_screen();
    check_nothing_new(a, sa);
    check_nothing_new(b, sb);

    /* Right password */
    type_word("sesame");
    CHECK(!server.lock_failed);
    tap(KEY_ENTER);
    UNTIL(!server.locked);
    settle();
    CHECK(focused_is("app-b"));
    CHECK(b->kb_focus == wb->wl && a->kb_focus == NULL);
    CHECK(a->keys == sa.keys && b->keys == sb.keys);
    CHECK(!under_lock_tree(node_at(5, 5)));
    CHECK(surface_at(5, 5) == spiral_tl_surface(server.focused));
    tap(KEY_A);
    settle();
    CHECK(b->keys == sb.keys + 1 && a->keys == sa.keys);

    /* Shut down while locked with clients connected. */
    chord(KEY_LEFTMETA, KEY_L);
    CHECK(server.locked);
}

/* Helpers for the feature groups */

static void press_button(uint32_t code, bool pressed) {
    struct wlr_pointer_button_event ev = {
        .pointer = &pointer, .time_msec = ++now_msec, .button = code,
        .state = pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED,
    };
    wlr_pointer_notify_button(&pointer, &ev);
    wl_signal_emit_mutable(&pointer.events.frame, &pointer);
    settle();
}

/* A mouse, as opposed to move(), which is a tablet. */
static void move_by(double dx, double dy) {
    struct wlr_pointer_motion_event ev = {
        .pointer = &pointer, .time_msec = ++now_msec,
        .delta_x = dx, .delta_y = dy, .unaccel_dx = dx, .unaccel_dy = dy,
    };
    wl_signal_emit_mutable(&pointer.events.motion, &ev);
    wl_signal_emit_mutable(&pointer.events.frame, &pointer);
    settle();
}

static void click(double x, double y) {
    move(x, y);
    press_button(BTN_LEFT, true);
    press_button(BTN_LEFT, false);
}

/* The client never heard of this key: no press, release or held-on-enter. */
static void check_unseen(const struct client *c, uint32_t code) {
    checks++;
    if (c->presses_of[code] || c->releases_of[code] || c->entered_of[code])
        FAIL("key %u leaked to a client: %d presses, %d releases, %d enters", code,
             c->presses_of[code], c->releases_of[code], c->entered_of[code]);
}

/* Two windows, app-b focused and app-a the one Alt+Tab goes to. */
static void two_windows(struct client **a, struct client **b,
                        struct surface **wa, struct surface **wb) {
    *a = connect_client();
    *b = connect_client();
    *wa = open_window(*a, "app-a");
    *wb = open_window(*b, "app-b");
}

/* Alt held, Tab tapped, the spiral up. Release Alt to commit. */
static void hold_switcher(void) {
    key(KEY_LEFTALT, true);
    tap(KEY_TAB);
    CHECK(server.switcher.open && !server.switcher.visible);
    UNTIL(server.switcher.visible); /* the switcher's own delay timer */
    settle();
}

static void lock_now(void) {
    spiral_lock(&server);
    settle();
    CHECK(server.locked);
}

static void unlock_now(void) {
    type_word(PASSWORD);
    tap(KEY_ENTER);
    UNTIL(!server.locked);
    settle();
}

static void test_switcher(void) {
    struct client *a, *b;
    struct surface *wa, *wb;
    two_windows(&a, &b, &wa, &wb);

    /* Quick taps go back and forth, without ever drawing the spiral. */
    key(KEY_LEFTALT, true);
    tap(KEY_TAB);
    CHECK(server.switcher.open && !server.switcher.visible && focused_is("app-b"));
    key(KEY_LEFTALT, false);
    settle();
    CHECK(!server.switcher.open && focused_is("app-a") && a->kb_focus == wa->wl);
    chord(KEY_LEFTALT, KEY_TAB);
    CHECK(focused_is("app-b") && b->kb_focus == wb->wl && a->kb_focus == NULL);
    check_unseen(a, KEY_TAB);
    check_unseen(b, KEY_TAB);

    /* Held: shown after the delay, no client has the keyboard; Esc cancels. */
    hold_switcher();
    CHECK(a->kb_focus == NULL && b->kb_focus == NULL);
    CHECK(server.seat->pointer_state.focused_surface == NULL);
    tap(KEY_ESC);
    settle();
    CHECK(!server.switcher.open && !server.switcher.visible);
    CHECK(focused_is("app-b") && b->kb_focus == wb->wl);
    key(KEY_LEFTALT, false);
    settle();
    CHECK(focused_is("app-b") && b->kb_focus == wb->wl);
    check_unseen(a, KEY_TAB);
    check_unseen(b, KEY_TAB);
    check_unseen(b, KEY_ESC);
    CHECK(a->orphan_releases == 0 && b->orphan_releases == 0);

    /* Esc released after the focus is already back. */
    hold_switcher();
    key(KEY_ESC, true);
    settle();
    CHECK(b->kb_focus == wb->wl);
    key(KEY_ESC, false);
    key(KEY_LEFTALT, false);
    settle();
    check_unseen(b, KEY_ESC);

    /* Lock while held. */
    hold_switcher();
    lock_now();
    CHECK(!server.switcher.open && !server.switcher.visible && focused_is("app-b"));
    check_locked_screen();
    struct seen sa = seen_by(a), sb = seen_by(b);
    int releases = b->releases;
    tap(KEY_TAB); /* Alt still down: goes to the lock screen */
    CHECK(!server.switcher.open);
    key(KEY_LEFTALT, false);
    settle();
    check_nothing_new(a, sa);
    check_nothing_new(b, sb);
    CHECK(b->releases == releases);
    unlock_now();
    CHECK(focused_is("app-b") && b->kb_focus == wb->wl);
    check_unseen(b, KEY_TAB);

    /* Lock by keybinding, with the switcher not drawn yet. */
    key(KEY_LEFTALT, true);
    tap(KEY_TAB);
    CHECK(server.switcher.open);
    key(KEY_LEFTMETA, true);
    tap(KEY_L);
    key(KEY_LEFTMETA, false);
    key(KEY_LEFTALT, false);
    settle();
    CHECK(server.locked && !server.switcher.open && focused_is("app-b"));
    unlock_now();
    CHECK(focused_is("app-b") && b->kb_focus == wb->wl);
    check_unseen(b, KEY_L);
    check_unseen(b, KEY_TAB);

    /* The selected window is destroyed while the switcher is up. */
    struct client *c = connect_client();
    struct surface *wc = open_window(c, "app-c");
    hold_switcher();
    CHECK(server.switcher.selected == server_toplevel("app-b"));
    surface_destroy(wb);
    settle();
    CHECK(server.switcher.open && server.switcher.visible);
    CHECK(server.switcher.selected == server_toplevel("app-a"));
    key(KEY_LEFTALT, false);
    settle();
    CHECK(focused_is("app-a") && a->kb_focus == wa->wl);

    /* The same with its client dying, before the spiral is drawn. */
    key(KEY_LEFTALT, true);
    tap(KEY_TAB);
    CHECK(server.switcher.selected == server_toplevel("app-c"));
    disconnect_client(c);
    UNTIL(wl_list_length(&server.toplevels) == 1);
    key(KEY_LEFTALT, false);
    settle();
    CHECK(!server.switcher.open && focused_is("app-a") && a->kb_focus == wa->wl);
    (void)wc;

    /* The last window goes while the switcher is up. */
    wb = open_window(b, "app-b");
    hold_switcher();
    surface_destroy(wa);
    surface_destroy(wb);
    settle();
    CHECK(!server.switcher.open && !server.switcher.visible && server.home_visible);
    key(KEY_LEFTALT, false);
    settle();
    CHECK(seat_keyboard_surface() == NULL);

    /* Opened from Home: commit takes the most recent window, Esc stays Home. */
    wa = open_window(a, "app-a");
    wb = open_window(b, "app-b");
    tap(KEY_F9);
    settle();
    CHECK(server.home_visible);
    int a_releases = a->releases, b_releases = b->releases;
    hold_switcher();
    CHECK(server.switcher.selected == server_toplevel("app-b"));
    tap(KEY_ESC);
    key(KEY_LEFTALT, false);
    settle();
    CHECK(server.home_visible && seat_keyboard_surface() == NULL);
    CHECK(a->releases == a_releases && b->releases == b_releases);
    int tabs = b->presses_of[KEY_TAB];
    chord(KEY_LEFTALT, KEY_TAB);
    CHECK(!server.home_visible && focused_is("app-b") && b->kb_focus == wb->wl);
    CHECK(b->presses_of[KEY_TAB] == tabs);
    check_unseen(b, KEY_TAB);
    check_unseen(b, KEY_ESC);
    CHECK(a->orphan_releases == 0 && b->orphan_releases == 0);
}

static void test_pointer(void) {
    struct client *a, *b;
    struct surface *wa, *wb;
    two_windows(&a, &b, &wa, &wb);
    CHECK(b->constraints && b->relative_manager);
    client_relative_pointer(b);
    move(200, 200);
    UNTIL(b->ptr_focus == wb->wl);

    /* Lock: relative motion arrives, the cursor stays. */
    client_lock_pointer(wb);
    UNTIL(b->locked);
    wl_surface_commit(wb->wl); /* gives the lock its region, the whole window */
    settle();
    double cx = server.cursor->x, cy = server.cursor->y;
    int motions = b->ptr_motions;
    move_by(30, -10);
    move_by(5000, 5000);
    CHECK(server.cursor->x == cx && server.cursor->y == cy);
    CHECK(b->rel_motions == 2 && b->rel_x == 5030 && b->rel_y == 4990);
    CHECK(b->ptr_motions == motions);
    move(900, 600); /* an absolute device cannot drag it away either */
    CHECK(server.cursor->x == cx && server.cursor->y == cy);
    CHECK(b->rel_motions == 3 && b->ptr_motions == motions);

    /* F9 releases it; coming back locks again. */
    tap(KEY_F9);
    UNTIL(!b->locked);
    CHECK(b->unlocks == 1 && server.home_visible);
    int rel = b->rel_motions;
    move_by(10, 10);
    CHECK(server.cursor->x == cx + 10 && b->rel_motions == rel);
    move_by(-10, -10);
    tap(KEY_F9);
    settle();
    move_by(1, 1); /* the pointer re-enters the window */
    UNTIL(b->locked);

    /* The switcher releases it; Esc takes it back. */
    hold_switcher();
    UNTIL(!b->locked);
    cx = server.cursor->x;
    move_by(10, 0);
    CHECK(server.cursor->x == cx + 10);
    tap(KEY_ESC);
    key(KEY_LEFTALT, false);
    settle();
    move_by(-10, 0);
    UNTIL(b->locked);

    /* A quick Alt+Tab releases it too, and the other window never had one. */
    chord(KEY_LEFTALT, KEY_TAB);
    CHECK(focused_is("app-a"));
    UNTIL(!b->locked);
    cx = server.cursor->x;
    move_by(10, 0);
    CHECK(server.cursor->x == cx + 10);
    chord(KEY_LEFTALT, KEY_TAB);
    move_by(-10, 0);
    UNTIL(b->locked);

    /* Lock screen */
    lock_now();
    UNTIL(!b->locked);
    rel = b->rel_motions;
    cx = server.cursor->x;
    move_by(25, 0);
    CHECK(server.cursor->x == cx + 25 && b->rel_motions == rel && !b->locked);
    move_by(-25, 0);
    unlock_now();
    move_by(1, 0);
    UNTIL(b->locked);

    client_constraint_destroy(b);
    settle();
    cx = server.cursor->x;
    move_by(10, 0);
    CHECK(server.cursor->x == cx + 10);

    /* Confine: motion is clamped to the region. */
    move(150, 150);
    client_confine_pointer(wb, 100, 100, 200, 100);
    UNTIL(b->confined);
    move_by(5000, 0);
    CHECK(server.cursor->x >= 299 && server.cursor->x < 300 && server.cursor->y == 150);
    move_by(0, 5000);
    CHECK(server.cursor->y >= 199 && server.cursor->y < 200);
    move_by(-5000, -5000);
    CHECK(server.cursor->x == 100 && server.cursor->y == 100);
    move(900, 600);
    CHECK(server.cursor->x >= 100 && server.cursor->x < 300 &&
          server.cursor->y >= 100 && server.cursor->y < 200);
    CHECK(b->ptr_focus == wb->wl && b->ptr_x < 200 + 100 && b->ptr_y < 200);
    tap(KEY_F9);
    UNTIL(!b->confined);
    CHECK(b->unconfines == 1);
    move(900, 600);
    CHECK(server.cursor->x == 900 && server.cursor->y == 600);
    tap(KEY_F9);
    settle();
    move(150, 150);
    UNTIL(b->confined);
    lock_now();
    UNTIL(!b->confined);
    move_by(800, 400);
    CHECK(server.cursor->x == 950 && server.cursor->y == 550);
    unlock_now();

    /* The client dies holding the constraint. */
    move(150, 150);
    UNTIL(b->confined);
    disconnect_client(b);
    UNTIL(wl_list_length(&server.toplevels) == 1);
    move(900, 600);
    CHECK(server.cursor->x == 900 && server.cursor->y == 600);
    CHECK(a->orphan_releases == 0);
}

static void test_ime(void) {
    struct client *app = connect_client(), *method = connect_client(), *other = connect_client();
    CHECK(app->text_manager && method->im_manager && method->vkbd_manager);
    struct surface *other_win = open_window(other, "app-other");
    struct surface *win = open_window(app, "app-text");

    client_input_method(method);
    client_text_input(app);
    UNTIL(app->text_focus == win->wl);
    client_text_enable(app);
    UNTIL(method->im_active);
    settle();

    /* A typed key goes to the grab, not to the client. */
    int keys = app->keys, releases = app->releases;
    tap(KEY_A);
    settle();
    CHECK(method->grab_presses_of[KEY_A] == 1 && method->grab_releases_of[KEY_A] == 1);
    CHECK(app->keys == keys && app->releases == releases);
    client_commit_text(method, "ka");
    UNTIL(strcmp(app->committed, "ka") == 0);

    /* The method's virtual keyboard reaches the window; anyone else's does not. */
    client_virtual_keyboard(method);
    client_virtual_keyboard(other);
    settle();
    client_virtual_key(other, KEY_X, true);
    client_virtual_key(other, KEY_X, false);
    settle();
    CHECK(app->keys == keys && other->keys == 0 && app->releases == releases);
    CHECK(method->grab_presses_of[KEY_X] == 0);
    client_virtual_key(method, KEY_B, true);
    client_virtual_key(method, KEY_B, false);
    UNTIL(app->presses_of[KEY_B] == 1 && app->releases_of[KEY_B] == 1);
    CHECK(method->grab_presses_of[KEY_B] == 0);

    /* A quick Alt+Tab while grabbed: Alt reaches the method, the release commits. */
    key(KEY_LEFTALT, true);
    settle();
    tap(KEY_TAB);
    CHECK(server.switcher.open);
    key(KEY_LEFTALT, false);
    settle();
    CHECK(!server.switcher.open && focused_is("app-other") && other->kb_focus == other_win->wl);
    CHECK(method->grab_presses_of[KEY_LEFTALT] == 1 && method->grab_releases_of[KEY_LEFTALT] == 1);
    CHECK(method->grab_presses_of[KEY_TAB] == 0 && method->grab_releases_of[KEY_TAB] == 0);
    CHECK(method->grab_mods == 0);
    check_unseen(app, KEY_TAB);
    check_unseen(other, KEY_TAB);
    UNTIL(!method->im_active && app->text_focus == NULL);
    /* No text input in this window: keys go straight to it. */
    int grabbed = method->grab_keys;
    tap(KEY_C);
    settle();
    CHECK(other->presses_of[KEY_C] == 1 && method->grab_keys == grabbed);

    chord(KEY_LEFTALT, KEY_TAB);
    UNTIL(app->text_focus == win->wl);
    client_text_enable(app);
    UNTIL(method->im_active);
    settle();

    /* Held switcher: nothing but the modifier reaches the method. */
    grabbed = method->grab_keys;
    hold_switcher();
    UNTIL(!method->im_active);
    tap(KEY_ESC);
    key(KEY_LEFTALT, false);
    settle();
    CHECK(method->grab_presses_of[KEY_ESC] == 0);
    CHECK(method->grab_releases_of[KEY_LEFTALT] == method->grab_presses_of[KEY_LEFTALT]);
    client_text_enable(app);
    UNTIL(method->im_active);
    settle();

    /* Lock with a key held in the grab: it is lifted, then silence. */
    key(KEY_S, true);
    settle();
    CHECK(method->grab_presses_of[KEY_S] == 1 && method->grab_releases_of[KEY_S] == 0);
    lock_now();
    UNTIL(!method->im_active);
    CHECK(method->grab_releases_of[KEY_S] == 1);
    grabbed = method->grab_keys;
    int text_dones = app->text_dones;
    keys = app->keys;
    key(KEY_S, false);
    type_word("sesam");
    client_virtual_key(method, KEY_B, true);
    client_virtual_key(method, KEY_B, false);
    client_commit_text(method, "leak");
    settle();
    CHECK(method->grab_keys == grabbed && method->grab_mods == 0);
    CHECK(app->keys == keys && app->text_dones == text_dones);
    CHECK(strcmp(app->committed, "ka") == 0);
    CHECK(server.lock_len == 5);
    tap(KEY_ESC);
    unlock_now();
    CHECK(method->grab_keys == grabbed);
    UNTIL(app->text_focus == win->wl);

    /* The method dies with a key held on its virtual keyboard. */
    client_virtual_key(method, KEY_D, true);
    UNTIL(app->presses_of[KEY_D] == 1);
    disconnect_client(method);
    UNTIL(app->releases_of[KEY_D] == 1);
    tap(KEY_E);
    settle();
    CHECK(app->presses_of[KEY_E] == 1 && app->releases_of[KEY_E] == 1);
}

/* What a power-management client or a key would do, without needing a client. */
static void set_power(struct wlr_output *output, bool on) {
    struct wlr_output_power_v1_set_mode_event ev = {
        .output = output,
        .mode = on ? ZWLR_OUTPUT_POWER_V1_MODE_ON : ZWLR_OUTPUT_POWER_V1_MODE_OFF,
    };
    wl_signal_emit_mutable(&server.power_manager->events.set_mode, &ev);
}

static void find_headless(struct wlr_backend *backend, void *data) {
    if (wlr_backend_is_headless(backend)) *(struct wlr_backend **)data = backend;
}

static struct wlr_output *add_output(void) {
    struct wlr_backend *headless = NULL;
    if (wlr_backend_is_multi(server.backend))
        wlr_multi_for_each_backend(server.backend, find_headless, &headless);
    else
        find_headless(server.backend, &headless);
    CHECK(headless != NULL);
    struct wlr_output *output = wlr_headless_add_output(headless, 800, 600);
    CHECK(output != NULL);
    settle();
    return output;
}

static struct spiral_output *server_output(int index) {
    struct spiral_output *out;
    wl_list_for_each(out, &server.outputs, link)
        if (index-- == 0) return out;
    FAIL("no output %d", index);
}

static void test_power(void) {
    struct client *a = connect_client();
    CHECK(a->power_manager && a->output);
    struct surface *wa = open_window(a, "app-a");
    struct spiral_output *out = spiral_primary_output(&server);
    move(200, 200);

    client_output_power(a, false);
    UNTIL(out->powered_off);
    CHECK(!out->wlr_output->enabled && a->kb_focus == wa->wl);
    key(KEY_A, true);
    CHECK(!out->powered_off && out->wlr_output->enabled);
    key(KEY_A, false);
    settle();
    check_unseen(a, KEY_A);
    tap(KEY_A);
    settle();
    CHECK(a->presses_of[KEY_A] == 1 && a->releases_of[KEY_A] == 1);

    /* Another key pressed while the waking one is still down is delivered. */
    client_output_power(a, false);
    UNTIL(out->powered_off);
    key(KEY_B, true);
    tap(KEY_C);
    key(KEY_B, false);
    settle();
    check_unseen(a, KEY_B);
    CHECK(a->presses_of[KEY_C] == 1 && a->releases_of[KEY_C] == 1);
    CHECK(a->orphan_releases == 0);

    /* A waking global shortcut does nothing else. */
    client_output_power(a, false);
    UNTIL(out->powered_off);
    tap(KEY_F9);
    settle();
    CHECK(!out->powered_off && !server.home_visible);

    /* Click to wake. */
    client_output_power(a, false);
    UNTIL(out->powered_off);
    int buttons = a->buttons;
    press_button(BTN_LEFT, true);
    CHECK(!out->powered_off);
    press_button(BTN_LEFT, false);
    CHECK(a->buttons == buttons);
    press_button(BTN_LEFT, true);
    press_button(BTN_LEFT, false);
    CHECK(a->buttons == buttons + 2);

    /* Locked and dark: the waking key is not typed into the password. */
    lock_now();
    client_output_power(a, false);
    UNTIL(out->powered_off);
    tap(KEY_X);
    CHECK(!out->powered_off && server.lock_len == 0);
    unlock_now();

    /* Turned on again by the protocol, the next key is not swallowed. */
    client_output_power(a, false);
    UNTIL(out->powered_off);
    client_output_power(a, true);
    UNTIL(!out->powered_off);
    tap(KEY_D);
    settle();
    CHECK(a->presses_of[KEY_D] == 1);

    /* An output destroyed while everything is off lights the rest. */
    struct wlr_output *second = add_output();
    CHECK(wl_list_length(&server.outputs) == 2);
    struct spiral_output *out2 = server_output(1);
    set_power(out->wlr_output, false);
    set_power(second, false);
    CHECK(out->powered_off && out2->powered_off);
    wlr_output_destroy(second);
    settle();
    CHECK(wl_list_length(&server.outputs) == 1 && !out->powered_off);
    CHECK(out->wlr_output->enabled);

    /* The same with the primary, under a focused window. */
    second = add_output();
    out2 = server_output(1);
    set_power(out->wlr_output, false);
    set_power(second, false);
    wlr_output_destroy(out->wlr_output);
    settle();
    CHECK(wl_list_length(&server.outputs) == 1 && spiral_primary_output(&server) == out2);
    CHECK(!out2->powered_off && second->enabled);
    CHECK(focused_is("app-a") && a->kb_focus == wa->wl);
    UNTIL(wa->w == 800 && wa->h == 600);

    /* The only output goes while it is off. */
    set_power(second, false);
    wlr_output_destroy(second);
    settle();
    CHECK(wl_list_empty(&server.outputs));
    tap(KEY_E);
    tap(KEY_F9);
    settle();
    CHECK(server.home_visible);
    add_output();
    CHECK(!spiral_primary_output(&server)->powered_off);
    tap(KEY_F9);
    settle();
    CHECK(a->kb_focus == wa->wl);
    CHECK(a->orphan_releases == 0);
}

#define RED 0xc0102aU
#define GREEN 0x10b040U

/* Capture one frame; true if it arrived. */
static bool grab_frame(struct capture *cap) {
    capture_frame(cap);
    UNTIL(cap->ready || cap->failed || cap->stopped);
    return cap->ready;
}

static uint32_t pixel(const struct capture *cap, int x, int y) {
    uint32_t p = cap->pixels[y * cap->w + x];
    if (cap->format == WL_SHM_FORMAT_XBGR8888 || cap->format == WL_SHM_FORMAT_ABGR8888)
        p = (p & 0x00ff00) | ((p & 0xff) << 16) | ((p >> 16) & 0xff);
    return p & 0xffffff;
}

static long count_colour(const struct capture *cap, uint32_t colour) {
    long n = 0;
    for (int y = 0; y < cap->h; y++)
        for (int x = 0; x < cap->w; x++) n += pixel(cap, x, y) == colour;
    return n;
}

static struct capture *output_capture(struct client *c) {
    struct capture *cap = client_capture_output(c);
    UNTIL(cap->done);
    return cap;
}

static struct surface *open_coloured(struct client *c, const char *app_id, uint32_t colour) {
    expect_launch();
    struct surface *s = client_toplevel(c, app_id);
    s->color = colour;
    UNTIL(c->kb_focus == s->wl);
    settle();
    return s;
}

static void test_capture(void) {
    struct client *a = connect_client(), *b = connect_client(), *grim = connect_client();
    CHECK(grim->output_source_manager && grim->window_source_manager && grim->copy_manager);
    open_coloured(a, "app-red", RED);
    open_coloured(b, "app-green", GREEN);
    client_list_toplevels(grim);
    UNTIL(grim->nwindows == 2 && grim->windows[0].app_id[0] && grim->windows[1].app_id[0]);

    struct capture *screen = output_capture(grim);
    CHECK(screen->w == OUT_W && screen->h == OUT_H);
    CHECK(grab_frame(screen));
    CHECK(pixel(screen, OUT_W / 2, OUT_H / 2) == GREEN);
    CHECK(count_colour(screen, GREEN) > (long)OUT_W * OUT_H * 9 / 10);
    CHECK(count_colour(screen, RED) == 0);

    /* A hidden window is captured on its own. */
    struct capture *window = client_capture_window(grim, "app-red");
    CHECK(window != NULL);
    UNTIL(window->done);
    CHECK(grab_frame(window));
    CHECK(count_colour(window, RED) == (long)window->w * window->h);

    lock_now();
    UNTIL(window->stopped);
    CHECK(grab_frame(screen));
    CHECK(count_colour(screen, GREEN) == 0 && count_colour(screen, RED) == 0);
    CHECK(pixel(screen, 0, 0) != GREEN);

    /* Asked for while locked: stopped before any frame, for both windows. */
    static const char *const ids[] = {"app-red", "app-green"};
    for (int i = 0; i < 2; i++) {
        struct capture *denied = client_capture_window(grim, ids[i]);
        CHECK(denied != NULL);
        UNTIL(denied->stopped);
        CHECK(!denied->ready);
        capture_destroy(denied);
    }
    struct capture *fresh = output_capture(grim);
    CHECK(grab_frame(fresh));
    CHECK(count_colour(fresh, GREEN) == 0 && count_colour(fresh, RED) == 0);
    capture_destroy(fresh);
    capture_destroy(window);

    unlock_now();
    CHECK(grab_frame(screen));
    CHECK(pixel(screen, OUT_W / 2, OUT_H / 2) == GREEN);
    window = client_capture_window(grim, "app-green");
    UNTIL(window->done);
    CHECK(grab_frame(window));
    CHECK(pixel(window, window->w / 2, window->h / 2) == GREEN);

    /* The captured window goes away. */
    disconnect_client(b);
    UNTIL(window->stopped);
    capture_destroy(window);
    CHECK(grab_frame(screen));
    CHECK(count_colour(screen, GREEN) == 0);
    capture_destroy(screen);
    settle();
}

static int tile_count(void) {
    return spiral_visible_count(&server);
}

static void open_why(void) {
    CHECK(server.home_visible && server.home_view == HOME_TILES);
    tap(KEY_I);
    settle();
    CHECK(server.home_view == HOME_WHY && spiral_sub_count(&server) > 1);
}

/* The model's reply, as the refresh timer would hand it over. */
static void offer_setting(void) {
    static struct spiral_llm_response res;
    memset(&res, 0, sizeof(res));
    res.prompt_id = 7;
    res.ok = true;
    res.action_count = 1;
    res.actions[0].type = SPIRAL_ACTION_SET_SETTING;
    snprintf(res.actions[0].target, sizeof(res.actions[0].target), "show_numbers");
    res.actions[0].value_kind = AVAL_BOOL;
    res.actions[0].boolean = true;
    server.actions_prompt_id = 7;
    spiral_actions_offer(&server, &res);
    settle();
}

static void check_not_run(void) {
    CHECK(!server.cfg.show_numbers);
}

static void test_sub(void) {
    struct client *a = connect_client();
    CHECK(server.home_visible && tile_count() > 1 && !server.cfg.show_numbers);

    open_why();
    tap(KEY_ESC);
    CHECK(server.home_view == HOME_TILES && server.home_visible);
    open_why();
    tap(KEY_I);
    CHECK(server.home_view == HOME_TILES);

    /* Alt+Tab over it. */
    struct surface *wa = open_window(a, "app-a");
    tap(KEY_F9);
    settle();
    open_why();
    hold_switcher();
    CHECK(server.home_view == HOME_WHY);
    tap(KEY_ESC);
    key(KEY_LEFTALT, false);
    settle();
    CHECK(server.home_visible && server.home_view == HOME_WHY && a->kb_focus == NULL);
    int keys = a->keys, releases = a->releases;
    chord(KEY_LEFTALT, KEY_TAB);
    CHECK(focused_is("app-a") && server.home_view == HOME_TILES && a->kb_focus == wa->wl);
    CHECK(a->keys == keys && a->releases <= releases + 1); /* at most Alt */
    check_unseen(a, KEY_TAB);
    check_unseen(a, KEY_I);
    tap(KEY_F9);
    settle();
    CHECK(server.home_view == HOME_TILES);

    open_why();
    lock_now();
    CHECK(server.home_view == HOME_TILES);
    unlock_now();
    CHECK(server.home_visible && server.home_view == HOME_TILES);

    /* A stale reply is ignored. */
    static struct spiral_llm_response stale;
    stale.prompt_id = 3;
    stale.action_count = 1;
    server.actions_prompt_id = 7;
    spiral_actions_offer(&server, &stale);
    CHECK(server.home_view == HOME_TILES);

    offer_setting();
    CHECK(server.home_view == HOME_CONFIRM && server.action_count == 1);
    CHECK(spiral_sub_count(&server) == 3 && server.sub_rank == 0);
    CHECK(server.actions_armed_ms > monotonic_ms());
    check_not_run();
    static const uint32_t digits[] = {KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7,
                                      KEY_8, KEY_9, KEY_0};
    server.actions_armed_ms = 0; /* armed: digits still do nothing */
    for (size_t i = 0; i < sizeof(digits) / sizeof(*digits); i++) tap(digits[i]);
    settle();
    CHECK(server.home_view == HOME_CONFIRM);
    check_not_run();

    /* Before the arm delay, Enter and Space on the action do nothing. */
    server.actions_armed_ms = INT64_MAX;
    tap(KEY_TAB);
    CHECK(server.sub_rank == 1);
    tap(KEY_ENTER);
    tap(KEY_SPACE);
    spiral_sub_activate(&server, 1);
    settle();
    CHECK(server.home_view == HOME_CONFIRM);
    check_not_run();

    /* Nor does a click on the action's tile. */
    server.actions_armed_ms = INT64_MAX;
    CHECK(server.layout.cell_count == 3);
    click(server.layout.rects[1].x + server.layout.rects[1].w / 2,
          server.layout.rects[1].y + server.layout.rects[1].h / 2);
    CHECK(server.home_view == HOME_CONFIRM);
    check_not_run();

    /* Over it: the switcher does not run anything either. */
    server.actions_armed_ms = 0;
    hold_switcher();
    tap(KEY_ESC);
    key(KEY_LEFTALT, false);
    settle();
    CHECK(server.home_view == HOME_CONFIRM);
    check_not_run();

    /* Locked: the view closes, and nothing can run or be offered. */
    lock_now();
    CHECK(server.home_view == HOME_TILES && server.action_count == 0);
    tap(KEY_ENTER);
    spiral_sub_activate(&server, 1);
    offer_setting();
    CHECK(server.home_view == HOME_TILES);
    check_not_run();
    tap(KEY_ESC);
    unlock_now();
    CHECK(server.home_view == HOME_TILES);
    tap(KEY_ENTER);
    settle();
    check_not_run();
    spiral_show_home(&server);
    settle();

    offer_setting();
    CHECK(server.home_view == HOME_CONFIRM);
    server.actions_armed_ms = 0;
    tap(KEY_TAB);
    tap(KEY_ESC);
    CHECK(server.home_view == HOME_TILES && server.action_count == 0);
    check_not_run();
    tap(KEY_ENTER); /* the Home tile, not the cancelled action */
    settle();
    check_not_run();
    spiral_show_home(&server);
    settle();

    /* Control: confirmed once armed, it does run. */
    offer_setting();
    server.actions_armed_ms = 0;
    tap(KEY_TAB);
    tap(KEY_ENTER);
    settle();
    CHECK(server.home_view == HOME_TILES && server.cfg.show_numbers);
}

/* A notification as the bus service would add it. */
static uint32_t notify(const char *summary, bool has_default, bool with_action) {
    uint32_t id = spiral_notify_add(&server.notify, 0, "tester", summary, "body", false,
                                    has_default, time(NULL));
    struct spiral_notification *n = spiral_notify_find(&server.notify, id);
    CHECK(n != NULL);
    if (with_action) CHECK(spiral_notify_add_action(n, "reply", "Reply"));
    snprintf(n->sender, sizeof(n->sender), ":1.7");
    spiral_notifications_changed(&server, id);
    settle();
    return id;
}

static int app_cell(enum spiral_app_cell_kind kind, int value) {
    for (int i = 1; i < server.app.cell_count; i++)
        if (server.app.cells[i].kind == kind && server.app.cells[i].value == value) return i;
    return -1;
}

static void check_event(int i, uint32_t id, int reason, const char *name) {
    CHECK(i < server.notify.event_count);
    const struct spiral_notify_event *ev = &server.notify.events[i];
    CHECK(ev->id == id && ev->reason == reason);
    CHECK(strcmp(ev->key, name) == 0 && strcmp(ev->sender, ":1.7") == 0);
}

static void test_notify(void) {
    struct client *a = connect_client();
    struct surface *wa = open_window(a, "app-a");
    /* Without a bus dispatcher the queued signals stay where we can read them. */
    struct spiral_bus *bus = server.bus;
    server.bus = NULL;
    const double tx = OUT_W - 100, ty = 100;

    uint32_t id = notify("with action", false, true);
    CHECK(server.toast_id == id && a->kb_focus == wa->wl);
    CHECK(surface_at(tx, ty) != spiral_tl_surface(server.focused));

    /* A click on a toast with only named actions opens the detail view. */
    int buttons = a->buttons;
    click(tx, ty);
    CHECK(a->buttons == buttons);
    CHECK(server.app_visible && server.app.kind == SPIRAL_APP_NOTIFICATIONS);
    CHECK(server.app.notify_detail == id && server.toast_id == 0);
    CHECK(server.app.selected_rank == 1 && server.notify.event_count == 0);
    CHECK(app_cell(ACELL_NOTIFY_ACTION, 0) == 1 && a->kb_focus == NULL);
    tap(KEY_ENTER);
    settle();
    CHECK(server.notify.event_count == 2);
    check_event(0, id, 0, "reply");
    check_event(1, id, NOTIFY_DISMISSED, "");
    CHECK(server.notify.count == 0 && server.app.notify_detail == 0);
    server.notify.event_count = 0;
    tap(KEY_ESC);
    settle();
    CHECK(server.home_visible);
    tap(KEY_F9);
    settle();
    CHECK(a->kb_focus == wa->wl);

    /* A click on a toast with a default action invokes it at once. */
    id = notify("with default", true, false);
    click(tx, ty);
    CHECK(!server.app_visible && a->kb_focus == wa->wl && server.toast_id == 0);
    CHECK(server.notify.event_count == 2 && server.notify.count == 0);
    check_event(0, id, 0, "default");
    check_event(1, id, NOTIFY_DISMISSED, "");
    server.notify.event_count = 0;

    /* The same place without a toast is the window's again. */
    buttons = a->buttons;
    click(tx, ty);
    CHECK(a->buttons == buttons + 2);

    /* Reached from the inbox. */
    id = notify("in the inbox", false, true);
    chord(KEY_LEFTMETA, KEY_N);
    CHECK(server.app_visible && server.app.kind == SPIRAL_APP_NOTIFICATIONS);
    int rank = app_cell(ACELL_NOTIFICATION, (int)id);
    CHECK(rank > 0 && rank < 9);
    tap(KEY_1 + rank);
    CHECK(server.app.notify_detail == id && server.notify.event_count == 0);

    /* Locked: the keys reach the password field, and no toast is shown. */
    lock_now();
    CHECK(server.toast_id == 0);
    tap(KEY_ENTER);
    tap(KEY_ESC);
    uint32_t hidden = notify("while locked", true, false);
    CHECK(server.toast_id == 0 && server.notify.event_count == 0);
    click(tx, ty);
    CHECK(server.notify.event_count == 0 && server.notify.count == 2);
    unlock_now();

    /* The notification is closed by its sender while its detail is open. */
    CHECK(server.app_visible && server.app.notify_detail == id);
    spiral_notify_close(&server.notify, id, NOTIFY_CLOSED_BY_APP);
    spiral_notifications_changed(&server, 0);
    settle();
    CHECK(server.app.notify_detail == 0 && server.app.selected_rank == 0);
    tap(KEY_ENTER); /* the hub now: search, not an action */
    settle();
    check_event(0, id, NOTIFY_CLOSED_BY_APP, "");
    CHECK(server.notify.event_count == 1);
    CHECK(spiral_notify_find(&server.notify, hidden) != NULL);
    server.notify.event_count = 0;

    /* A toast clicked while the switcher is up drops the switcher. */
    tap(KEY_ESC); /* leave the search, then the inbox */
    tap(KEY_ESC);
    settle();
    CHECK(server.home_visible);
    struct surface *wa2 = open_window(a, "app-b");
    id = notify("over the switcher", true, false);
    hold_switcher();
    buttons = a->buttons;
    click(tx, ty);
    CHECK(!server.switcher.open && a->buttons == buttons && a->kb_focus == wa2->wl);
    check_event(0, id, 0, "default");
    key(KEY_LEFTALT, false);
    settle();
    CHECK(focused_is("app-b"));
    server.notify.event_count = 0;

    /* A critical notification returns once a brief message is dismissed. */
    uint32_t critical = spiral_notify_add(&server.notify, 0, "tester", "critical", "body",
                                          true, false, time(NULL));
    spiral_notifications_changed(&server, critical);
    spiral_toast_message(&server, "brief", "", false);
    settle();
    CHECK(server.toast_id == UINT32_MAX);
    click(tx, ty);
    CHECK(server.toast_id == critical);

    /* With the pointer locked, a click is not for the popup. */
    CHECK(a->constraints != NULL);
    click(tx, ty); /* drop it, then lock where the popup will appear */
    CHECK(server.toast_id == 0);
    client_lock_pointer(wa2);
    UNTIL(a->locked);
    critical = spiral_notify_add(&server.notify, 0, "tester", "over a game", "body",
                                 true, false, time(NULL));
    spiral_notifications_changed(&server, critical);
    settle();
    CHECK(server.toast_id == critical && a->locked);
    buttons = a->buttons;
    press_button(BTN_LEFT, true);
    press_button(BTN_LEFT, false);
    CHECK(server.toast_id == critical && spiral_notify_find(&server.notify, critical) != NULL);
    CHECK(a->buttons == buttons + 2); /* the popup must not take a locked pointer's click */
    client_constraint_destroy(a);
    settle();
    server.bus = bus;
}

static void reset_gpu(void) {
    struct wlr_renderer *old = server.renderer;
    wl_signal_emit_mutable(&old->events.lost, NULL);
    CHECK(server.renderer == old); /* rebuilt from the event loop, not inside the signal */
    UNTIL(server.renderer != old);
    settle();
}

static void test_gpu(void) {
    struct client *a = connect_client(), *b = connect_client(), *grim = connect_client();
    open_coloured(a, "app-red", RED);
    struct surface *wb = open_coloured(b, "app-green", GREEN);
    client_list_toplevels(grim);
    UNTIL(grim->nwindows == 2 && grim->windows[0].app_id[0] && grim->windows[1].app_id[0]);
    struct capture *window = client_capture_window(grim, "app-red");
    UNTIL(window->done);
    CHECK(grab_frame(window));

    /* With windows mapped and one being captured. */
    int configures = wb->configures;
    reset_gpu();
    UNTIL(wb->configures >= configures + 2 && wb->h == OUT_H); /* shrunk, then restored */
    UNTIL(window->stopped);
    capture_destroy(window);
    struct capture *screen = output_capture(grim);
    CHECK(grab_frame(screen));
    CHECK(pixel(screen, OUT_W / 2, OUT_H / 2) == GREEN);
    CHECK(count_colour(screen, GREEN) > (long)OUT_W * OUT_H * 9 / 10);
    window = client_capture_window(grim, "app-red");
    UNTIL(window->done);
    CHECK(grab_frame(window));
    CHECK(count_colour(window, RED) == (long)window->w * window->h);
    capture_destroy(window);

    /* With the switcher drawn. */
    hold_switcher();
    CHECK(grab_frame(screen));
    CHECK(count_colour(screen, GREEN) < 1000);
    reset_gpu();
    CHECK(server.switcher.open && server.switcher.visible);
    UNTIL(server.switcher.node != NULL);
    CHECK(grab_frame(screen));
    CHECK(count_colour(screen, GREEN) < 1000 && count_colour(screen, 0) < OUT_W * OUT_H / 2);
    key(KEY_LEFTALT, false);
    settle();
    CHECK(focused_is("app-red"));
    CHECK(grab_frame(screen));
    CHECK(pixel(screen, OUT_W / 2, OUT_H / 2) == RED);

    /* With the output off. */
    struct spiral_output *out = spiral_primary_output(&server);
    set_power(out->wlr_output, false);
    CHECK(out->powered_off);
    reset_gpu();
    CHECK(out->powered_off && !out->wlr_output->enabled);
    tap(KEY_LEFTSHIFT);
    CHECK(!out->powered_off);
    CHECK(grab_frame(screen));
    CHECK(pixel(screen, OUT_W / 2, OUT_H / 2) == RED);

    /* While locked. */
    lock_now();
    reset_gpu();
    CHECK(grab_frame(screen));
    CHECK(count_colour(screen, RED) == 0 && count_colour(screen, GREEN) == 0);
    CHECK(count_colour(screen, 0) < OUT_W * OUT_H / 2); /* the lock screen is drawn */
    unlock_now();
    CHECK(grab_frame(screen));
    CHECK(pixel(screen, OUT_W / 2, OUT_H / 2) == RED);
    capture_destroy(screen);

    /* Shut down with a reset pending. */
    wl_signal_emit_mutable(&server.renderer->events.lost, NULL);
}

static const struct {
    const char *name;
    void (*run)(void);
} tests[] = {
    { "windows", test_windows },
    { "popups", test_popups },
    { "dnd", test_dnd },
    { "layer", test_layer },
    { "lock", test_lock },
    { "switcher", test_switcher },
    { "pointer", test_pointer },
    { "ime", test_ime },
    { "power", test_power },
    { "capture", test_capture },
    { "sub", test_sub },
    { "notify", test_notify },
    { "gpu", test_gpu },
};
#define NTESTS (sizeof(tests) / sizeof(*tests))

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--auth-helper"))
        return spiral_auth_helper();

    for (int i = 1; i < argc; i++) {
        size_t t = 0;
        while (t < NTESTS && strcmp(argv[i], tests[t].name) != 0) t++;
        if (t == NTESTS) FAIL("unknown test group '%s'", argv[i]);
    }

    isolate();
    for (size_t t = 0; t < NTESTS; t++) {
        bool wanted = argc < 2;
        for (int i = 1; i < argc; i++) wanted |= !strcmp(argv[i], tests[t].name);
        if (!wanted) continue;
        group = tests[t].name;
        int before = checks;
        start();
        tests[t].run();
        stop();
        fprintf(stderr, "PASS %s (%d checks)\n", group, checks - before);
    }
    return 0;
}
