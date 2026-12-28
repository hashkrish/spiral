#include "spiral_input.h"

/* NULL, unlike "", lets XKB_DEFAULT_OPTIONS apply. */
static const char *or_default(const char *s) {
    return s[0] ? s : NULL;
}

struct xkb_keymap *spiral_input_compile_keymap(const struct spiral_input_config *input,
                                               bool *fell_back) {
    if (fell_back) *fell_back = false;
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!ctx) return NULL;

    const struct xkb_rule_names names = {
        .rules = or_default(input->kb_rules),
        .model = or_default(input->kb_model),
        .layout = or_default(input->kb_layout),
        .variant = or_default(input->kb_variant),
        .options = or_default(input->kb_options),
    };
    struct xkb_keymap *keymap = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!keymap) {
        if (fell_back) *fell_back = true;
        keymap = xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
    }
    if (!keymap) {
        const struct xkb_rule_names us = {
            .rules = "evdev", .model = "pc105", .layout = "us", .variant = "", .options = "",
        };
        keymap = xkb_keymap_new_from_names(ctx, &us, XKB_KEYMAP_COMPILE_NO_FLAGS);
    }
    xkb_context_unref(ctx);
    return keymap;
}
