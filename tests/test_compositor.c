/* Integration tests: the real compositor on the headless backend, driven through
 * fake input devices, with real Wayland clients on the same thread.
 *
 *   test_compositor [windows|popups|dnd|layer|lock]...   (default: all)
 */
#include "client.h"
#include "spiral_auth.h"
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

static const struct {
    const char *name;
    void (*run)(void);
} tests[] = {
    { "windows", test_windows },
    { "popups", test_popups },
    { "dnd", test_dnd },
    { "layer", test_layer },
    { "lock", test_lock },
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
