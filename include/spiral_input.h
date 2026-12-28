#ifndef SPIRAL_INPUT_H
#define SPIRAL_INPUT_H

#include <xkbcommon/xkbcommon.h>
#include "spiral_config.h"

/* Compile the configured keymap. If it cannot be built, returns a fallback
 * keymap (default, then plain us) and sets *fell_back. NULL only when
 * xkbcommon cannot compile any keymap at all. */
struct xkb_keymap *spiral_input_compile_keymap(const struct spiral_input_config *input,
                                               bool *fell_back);

#endif /* SPIRAL_INPUT_H */
