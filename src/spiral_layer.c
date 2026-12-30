#define _GNU_SOURCE
#include "spiral_compositor.h"

#include <stdlib.h>
#include <wlr/types/wlr_layer_shell_v1.h>

/* A mapped top/overlay surface that asked for exclusive keyboard input. */
bool spiral_layer_takes_keyboard(const struct spiral_layer *layer) {
    const struct wlr_layer_surface_v1 *ls = layer->layer_surface;
    return ls->surface->mapped &&
           ls->current.layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP &&
           ls->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
}

static void arrange_output(struct spiral_server *server, struct spiral_output *out) {
    struct wlr_box full;
    wlr_output_layout_get_box(server->output_layout, out->wlr_output, &full);
    if (wlr_box_empty(&full)) return;
    struct wlr_box usable = full;
    /* Surfaces reserving space go first so the others are placed around them. */
    for (int exclusive = 1; exclusive >= 0; exclusive--) {
        for (int layer = 3; layer >= 0; layer--) {
            struct spiral_layer *l;
            wl_list_for_each(l, &server->layers, link) {
                struct wlr_layer_surface_v1 *ls = l->layer_surface;
                if (ls->output != out->wlr_output || !ls->initialized ||
                    (int)ls->current.layer != layer ||
                    (ls->current.exclusive_zone > 0) != exclusive) continue;
                wlr_scene_layer_surface_v1_configure(l->scene, &full, &usable);
            }
        }
    }
    out->usable = usable;
}

void spiral_arrange_outputs(struct spiral_server *server) {
    struct spiral_output *out;
    wl_list_for_each(out, &server->outputs, link) arrange_output(server, out);
    struct spiral_toplevel *tl;
    wl_list_for_each(tl, &server->toplevels, link) {
        if (tl->mapped) spiral_fit_toplevel(server, tl);
    }
}

static void update_focus(struct spiral_server *server) {
    struct spiral_layer *l, *wanted = NULL;
    wl_list_for_each(l, &server->layers, link) {
        if (spiral_layer_takes_keyboard(l) &&
            (!wanted || l->layer_surface->current.layer >= wanted->layer_surface->current.layer))
            wanted = l;
    }
    if (!wanted && server->layer_focus &&
        server->layer_focus->layer_surface->surface->mapped &&
        server->layer_focus->layer_surface->current.keyboard_interactive)
        wanted = server->layer_focus; /* clicked on-demand surface keeps focus */
    if (wanted == server->layer_focus) return;
    server->layer_focus = wanted;
    spiral_restore_keyboard_focus(server);
}

static void handle_map(struct wl_listener *listener, void *data) {
    struct spiral_layer *l = wl_container_of(listener, l, map);
    spiral_arrange_outputs(l->server);
    update_focus(l->server);
}

static void handle_unmap(struct wl_listener *listener, void *data) {
    struct spiral_layer *l = wl_container_of(listener, l, unmap);
    struct spiral_server *server = l->server;
    bool had_focus = server->layer_focus == l;
    if (had_focus) server->layer_focus = NULL;
    spiral_arrange_outputs(server);
    update_focus(server);
    if (had_focus && !server->layer_focus) spiral_restore_keyboard_focus(server);
}

static void handle_commit(struct wl_listener *listener, void *data) {
    struct spiral_layer *l = wl_container_of(listener, l, commit);
    struct wlr_layer_surface_v1 *ls = l->layer_surface;
    if (!ls->initialized) return;
    if (ls->current.committed & WLR_LAYER_SURFACE_V1_STATE_LAYER)
        wlr_scene_node_reparent(&l->scene->tree->node, l->server->layer_tree[ls->current.layer]);
    if (ls->initial_commit || ls->current.committed) {
        spiral_arrange_outputs(l->server);
        update_focus(l->server);
    }
}

static void handle_popup(struct wl_listener *listener, void *data) {
    struct spiral_layer *l = wl_container_of(listener, l, new_popup);
    spiral_popup_setup(l->server, data, l->scene->tree);
}

static void handle_destroy(struct wl_listener *listener, void *data) {
    struct spiral_layer *l = wl_container_of(listener, l, destroy);
    struct spiral_server *server = l->server;
    bool had_focus = server->layer_focus == l;
    if (had_focus) server->layer_focus = NULL;
    wl_list_remove(&l->map.link);
    wl_list_remove(&l->unmap.link);
    wl_list_remove(&l->commit.link);
    wl_list_remove(&l->destroy.link);
    wl_list_remove(&l->new_popup.link);
    wl_list_remove(&l->link);
    free(l);
    spiral_arrange_outputs(server);
    if (had_focus) spiral_restore_keyboard_focus(server);
}

static void handle_new_layer_surface(struct wl_listener *listener, void *data) {
    struct spiral_server *server = wl_container_of(listener, server, new_layer_surface);
    struct wlr_layer_surface_v1 *ls = data;
    struct spiral_output *out = spiral_primary_output(server);
    if (!ls->output) {
        if (!out) {
            wlr_layer_surface_v1_destroy(ls);
            return;
        }
        ls->output = out->wlr_output;
    }
    struct spiral_layer *l = calloc(1, sizeof(*l));
    if (!l) {
        wlr_layer_surface_v1_destroy(ls);
        return;
    }
    l->server = server;
    l->layer_surface = ls;
    l->scene = wlr_scene_layer_surface_v1_create(server->layer_tree[ls->pending.layer], ls);
    if (!l->scene) {
        free(l);
        wlr_layer_surface_v1_destroy(ls);
        return;
    }
    l->map.notify = handle_map;
    wl_signal_add(&ls->surface->events.map, &l->map);
    l->unmap.notify = handle_unmap;
    wl_signal_add(&ls->surface->events.unmap, &l->unmap);
    l->commit.notify = handle_commit;
    wl_signal_add(&ls->surface->events.commit, &l->commit);
    l->destroy.notify = handle_destroy;
    wl_signal_add(&ls->events.destroy, &l->destroy);
    l->new_popup.notify = handle_popup;
    wl_signal_add(&ls->events.new_popup, &l->new_popup);
    wl_list_insert(&server->layers, &l->link);
}

void spiral_layers_output_destroyed(struct spiral_server *server, struct wlr_output *output) {
    struct spiral_layer *l, *tmp;
    wl_list_for_each_safe(l, tmp, &server->layers, link) {
        if (l->layer_surface->output == output) wlr_layer_surface_v1_destroy(l->layer_surface);
    }
}

void spiral_layer_init(struct spiral_server *server) {
    server->layer_shell = wlr_layer_shell_v1_create(server->wl_display, 4);
    if (!server->layer_shell) return;
    server->new_layer_surface.notify = handle_new_layer_surface;
    wl_signal_add(&server->layer_shell->events.new_surface, &server->new_layer_surface);
}

void spiral_layer_finish(struct spiral_server *server) {
    if (server->layer_shell) wl_list_remove(&server->new_layer_surface.link);
}
