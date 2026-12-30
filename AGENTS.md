# Spiral Design & Architecture Guidelines

This document defines the design language, interaction model, and engineering invariants for **Spiral**. Every built-in view, widget, and feature (including Settings and future built-in apps) must follow these rules so the entire compositor feels like one cohesive product.

Reference screenshot: [docs/preview.png](docs/preview.png).

## 1. Core Spatial Grammar (`'e'` Spiral)

- **Canvas**: Pure `theme.bg` backdrop. Do **not** add header bars, sidebars, footers, scrollbars, toolbars, tab strips, or floating chrome outside the spiral layout.
- **Spiral equation layout**: Cells are placed directly along the counter-clockwise screen-space Archimedean spiral equation `r(θ) = r1 + b·θ` (`x = cx + r·cos(θ)`, `y = cy - r·sin(θ)`) via `spiral_compute_layout()` / `spiral_layout_ui()`, with every tile strictly square (`w == h`). Rank `0` anchors the center, rank `1` sits directly to the right (`θ = 0`) at exact `cell_gap`, and each subsequent rank advances monotonically along `θ` with integer-rect collision refinement so no tiles overlap in any shape. Rank `0` is centered exactly in the viewport, horizontally and vertically, so the lopsided spiral bounding box (`bounds_x/y/w/h/size`) is not. `max_cells` (`1–81`, presets `9`, `25`, `49`, `81`) caps the maximum visible widget count on the Home spiral.
- **Progressive shrink**: Each rank along the spiral reduces its square side length slightly via `exp(-cell_shrink * rank / span)` (`span = max(1.0, (count - 1) / 8.0)`, default `cell_shrink = 0.04`, range `0.00–0.10`, keeping rank `0` full size and every cell strictly square).
- **Cell shapes**: Route all tile clipping, wallpaper frosted-glass clips, fills, borders, and focus rings through `spiral_ui_shape_path()` / `spiral_ui_shape_rim()` supporting `theme.cell_shape` (`rounded`, `square`, `squircle`, `circle`, `diamond`, `hexagon`, `octagon`). Centered shapes (`circle`, `diamond`, `hexagon`) automatically adjust padding and center text/icons to prevent edge clipping.
- **Wallpaper, transparency & blur**: `spiral_ui_render_screen()` renders an optional cover-fit wallpaper (`theme.wallpaper`, supporting `~/`, cached with mtime/size/blur key) with translucent frosted glass tiles (`theme.opacity`, `0.20–1.00`) backed by a cached 3-pass separable box blur (`theme.blur`, `0–40`). Always call `spiral_ui_clear_wallpaper_cache()` on shutdown.
- **Order**: Counter-clockwise spiral starting at the center (`rank 0`), then `θ = 0` (right) winding outward counter-clockwise (matching the lowercase `'e'` direction).
- **Center cell (`rank 0`)**: The highest-priority / hub tile. It is always filled with `theme.accent` (via `draw_core()` with subtle contour lines) and uses `contrast_color(accent)` for foreground ink.
- **Outer cells (`rank >= 1`)**: Surface cards (`theme.surface`, or `theme.surface_hover` when active/hovered) with a `1px` border (`theme.border`) and a top-left radial glow tinted by the tile's accent color (`0.085` alpha fading to `0`).
- **Active count & navigation**: Views pass their exact active tile count to `spiral_layout_ui()` (auto-size is capped smoothly when `count < 9` so search results stay calm and proportional). Spatial navigation (`spiral_move_rank()` and `spiral_row_edge_rank()`) operates directly on the placed screen-space `layout->rects[]` centers, wrapping around at the outer edges of the spiral.
- **Cell sizing**: Reuse `spiral_layout_ui()` / `spiral_compute_layout()`. Respect `cfg->cell_size`, `cfg->cell_shrink`, and `cfg->cell_gap` (`-1` = Auto, `0–64` px):
  - `0` = **Auto** (binary-searches the largest square cell size that fits the whole spiral inside the viewport with rank `0` at its center).
  - Positive fixed value = exact square pixel size (presets: `96, 128, 160, 192, 224, 256, 320`; manual input clamped to `[48, 512]`), scaled down automatically if the spiral would leave the viewport around the centered rank `0`, so tiles never clip.

## 2. Interaction & Keyboard Consistency

Every spiral view shares the same controls:

- **Arrow keys / Vim `h`, `j`, `k`, `l`**: Move spatially across the spiral (`spiral_move_rank()`), wrapping at outer edges. All Vim motions are **off by default** and opt-in via `vim_keys = true`; arrow keys always work. Do not steal lowercase `h`/`j`/`k`/`l` on the Home spiral for non-motion actions.
- **Vim jumps**: `0`/`^` and `$` move to the leftmost/rightmost visible cell in the current row (`spiral_row_edge_rank()`); `gg` jumps to center (`rank 0`); `G` jumps to the last visible cell (`count - 1`).
- **`Ctrl+n` / `Ctrl+p` and `Tab` / `Shift+Tab`**: Step forward/backward along spiral order (`spiral_step_rank()`). During active search (`/`), the border highlight automatically moves to the highest-priority match (`rank 1` when matches exist), `Enter` selects the highlighted match directly, `Ctrl+n` advances through matches, and **`Ctrl+p` returns focus to the center `Search` cell (`rank 0`)** in typing mode.
- **`1`–`9`**: Quick-activate by spiral rank (`1` = center, `2` = right, `3` = up-right, ...). Keycaps are **hidden by default** and opt-in via `show_numbers = true`.
- **`Home`**: Return selection to the center cell (`rank 0`).
- **`Alt+Tab` window switcher**: open windows as a spiral in most-recently-used order (`rank 0` = current window). `server->switcher` overlays the current view without changing the home/settings/app flags: `spiral_app_view()` means a client window is on screen, `spiral_client_view()` ignores the overlay. The spiral appears only after a short delay or a second key, releasing `Alt` activates, and `Esc` returns to the exact prior view. `Super+Tab` is unused.
- **Left click / `Enter` / `Space`**: Activate the tile (open app, enter sub-spiral, toggle bool, cycle enum, or open the center-cell editor for text/color/number values).
- **Right click / `+` / `=` / `]`** and **Middle click / `-` / `_` / `[`**: Contextual step/adjust action on tiles (pin/demote on the Home spiral; step forward/backward on configurable settings tiles).
- **`/` (Universal search on Home / view search in apps & Settings)** and **`?` (AI prompt on Home)**: Input always lives **inside the center cell (`rank 0`)** and wraps cleanly via `PANGO_WRAP_WORD_CHAR` in `spiral_ui_draw_center_input()`.
  - On the Home spiral, `/` searches widgets, installed `.desktop` apps, settings, notes, bookmarks, and `$HOME` files via `spiral_search.c`; `?` opens the AI prompt (clicking `Spiral AI` also opens it).
  - **Search must hide mismatches completely**: exclude non-matching tiles from the active cell list rather than dimming or graying them out.
  - With 0 matches, keep only the center `Search` cell visible showing `"No matches"` (highlight stays on `rank 0`).
  - While typing, the border highlight sits on `rank 1` (highest-priority match) so pressing `Enter` selects it immediately; `Ctrl+p` returns focus to the center `Search` cell.
- **Center-cell editing**: Text, color, numeric, search, and AI prompt editors temporarily replace only the contents of `rank 0` (leaving surrounding tiles visible and calm) and wrap multi-line text inside the cell with vertical auto-scroll to keep the caret visible. Inside an active editor, `Left`/`Right` step presets for numeric fields, `Enter` applies, and `Esc` cancels.
- **`Esc` / click outside the spiral**: Layered back navigation:
  1. Cancel active edit.
  2. Clear active search filter (restoring hidden tiles).
  3. Step up one spiral view (e.g., `Widget Detail → Widgets → Settings Root`).
  4. Return to the Home spiral.

## 3. Visual Tokens & Cairo/Pango Rules

- **Palette**: Read colors from `struct spiral_theme` (`bg`, `surface`, `surface_hover`, `border`, `accent`, `text`, `muted`, `ok`, `warn`). Never hardcode light/dark backgrounds or foreground inks that ignore the live theme.
- **Contrast**: Derive ink on filled accent cells using `contrast_color(accent)`.
- **Geometry & typography**:
  - Corner radius: `min(24, side * 0.092)`.
  - Tile padding: `round(side * 0.105)`.
  - Focus ring: outer `2px` `rim()` in `theme.accent` (offset `min(4, gap * 0.35)`), drawn on non-center active tiles and on the center tile during keyboard/search/edit focus.
  - Keycaps: **opt-in** (`cfg->show_numbers`, default `false`). Only render top-right `1..9` keycaps when enabled and `rank < 9 && side >= 76`; when hidden, shift the status dot neatly into the top-right corner.
  - Status dot: top-right next to the keycap (`theme.ok` for active/on/saved, `theme.warn` for alert/unsaved).
  - Compact/tiny degradation: degrade cleanly when `side < 140` (compact) and `side < 76` (tiny icon + short centered title).
  - Use `PANGO_ELLIPSIZE_START` for file paths so filenames remain legible, and `PANGO_ELLIPSIZE_END` elsewhere.
- **Vector icons**: Draw crisp minimal Cairo stroke/fill icons with zero emoji or icon-font dependencies.
- **Cairo path hygiene**: Always call `cairo_new_path(cr)` immediately after `pango_cairo_show_layout()` and at the start of every icon/arc helper (and before each separate `cairo_arc()` subpath). Pango leaves the current point set after `cairo_move_to()`, which otherwise creates stray diagonal lines across elements.

## 4. Architecture & Persistence

- **No extra UI toolkits**: Keep Spiral on `wlroots-0.20`, `cairo`, `pangocairo`, `xkbcommon`, `json-c`, `libcurl`, `libinput`, `sqlite3`, `libpam`, `libsystemd` (sd-bus), and `xcb` for XWayland.
- **Essentials are built in**: launcher, wallpaper, notifications, and lock screen are part of Spiral. Do not depend on external bars, launchers, daemons, or lockers. Do not introduce GTK, Qt, or external helper windows for built-in Spiral UI.
- **Clean module split (Spiral Design System)**:
  - `include/spiral_ds.h`: pure-C design tokens (`SPIRAL_DS_*`), icon registry (`enum spiral_ds_icon`), and canonical data specs (`spiral_tile_spec`, `spiral_center_spec`, `spiral_screen_spec`). Zero Wayland/Cairo dependencies.
  - `spiral_core` (`src/spiral_layout.c`, `src/spiral_config.c`, `src/spiral_widgets.c`, `src/spiral_learner.c`, `src/spiral_db.c`, `src/spiral_llm.c`, `src/spiral_settings.c`, `src/spiral_apps.c`, `src/spiral_search.c`, `src/spiral_weather.c`, `src/spiral_notify.c`, `src/spiral_actions.c`, `src/spiral_switcher.c`, `src/spiral_osd.c`, `src/spiral_shot_path.c`): pure C logic with no Wayland/Cairo dependencies, unit-tested in `tests/test_spiral.c`. Built-in apps emit `spiral_screen_spec` via `*_build_screen()`.
  - `spiral_ui` (`include/spiral_ui.h`, `src/spiral_ui.c`): reusable Cairo/Pango design system renderer implementing `spiral_ui_draw_icon()`, `spiral_ui_draw_core()`, `spiral_ui_draw_tile()`, `spiral_ui_draw_center_input()`, and `spiral_ui_render_screen()`.
  - `src/spiral_render.c`: thin compositor adapter wrapping `spiral_ui` into `wlr_buffer`s (plus live System battery/CPU/RAM overlays on the Home spiral).
  - `src/spiral_layer.c`, `src/spiral_xwayland.c`: layer-shell arrangement and X11 windows.
  - `src/spiral_lock.c` + `src/spiral_auth.c` (PAM helper process), `src/spiral_toast.c`, `src/spiral_bus.c` (notification service, logind). `src/spiral_notify.c` is the pure-C notification store in `spiral_core`.
  - Scene order is fixed by tree creation; the lock tree stays topmost. Anything that grants keyboard or pointer focus must respect `server->locked` (use `spiral_restore_keyboard_focus()` / `spiral_keyboard_enter()`).
  - `src/spiral_compositor.c`: state and view transitions, rendering of dirty views, config reload, timers, process spawning, wlroots scene and server init/run/destroy.
  - `src/spiral_seat.c`: input devices, cursor motion/buttons/axis, keyboard setup and key events, selection, drag.
  - `src/spiral_keys.c`: keybindings and per-view key handlers (shared `handle_spiral_nav_key()` across Home, Settings, and all essential apps).
  - `src/spiral_window.c`: toplevels, popups, decorations, activation, keyboard focus, fit, cycling.
  - `src/spiral_output.c`: outputs, frames, scales, layout changes. Seat, window and output each own their listeners through `_init`/`_finish`; calls between these files are declared in `include/spiral_internal.h`.
  - `src/spiral_pointer.c` (libinput settings, pointer constraints, relative motion), `src/spiral_ime.c` (text input and input methods), `src/spiral_mediakeys.c`, `src/spiral_power.c` (display power), `src/spiral_capture.c` (screenshots, capture protocols), `src/spiral_gpu.c` (renderer recovery), `src/spiral_session.c` (session environment).
  - `src/spiral_sub.c`: Home sub-spirals ("Why here", AI confirmation). `src/spiral_switcher_view.c`: the `Alt+Tab` overlay.
  - A new cached scene buffer or texture must also be dropped in `spiral_gpu.c`. A new view that can show private content must close or hide in `spiral_lock()`.
  - AI actions go through the allowlist in `spiral_actions.c` and always need the user's confirmation. Never add settings that run commands, move data off the machine or weaken locking.
- **Creating a new Spiral app**:
  1. Add an `enum spiral_app_kind` entry and pure-C state/actions in `spiral_apps.c` (or its own `spiral_core` module).
  2. Emit a `struct spiral_screen_spec` with `rank 0` as the center hub (`spiral_ds_icon`, concise `title` + `subline`, optional `meter` / `has_dot` / `is_color` / `is_path`), and lay out active tiles via `spiral_layout_ui(..., app->cell_count, width, height, cfg->cell_size, cfg->cell_shrink, cfg->cell_gap)`.
  3. Support `/` search in the center cell (hiding mismatches), opt-in Vim motions (`h/j/k/l`, `0/^/$`, `gg/G`, gated on `cfg->vim_keys`), `Ctrl+n/p` / `Tab`, `Enter`/`Space`, and `Esc` layered back.
  4. Render strictly through `spiral_ui_render_screen()` / `spiral_render_screen_buffer()` — never duplicate tile or icon drawing code.
  5. Shell-escape dynamic arguments with `spiral_shell_quote()` and write files atomically (`.tmp` + `rename`).
- **Included essential Spiral apps**: `Settings`, `Clock`, `System`, `Notes`, `Media`, `Network`, `Files`, `Apps`, `Weather`, `Web` (Bookmarks), and `Notifications`. `Terminal` and custom widgets launch their configured external commands directly.
- **Live configuration**: Changes made inside Settings apply immediately (spiral layout, `max_cells`, fixed `cell_size`, `cell_gap`, `cell_shrink`, `cell_shape`, theme colors, font family, widget visibility/definitions, and `spiral_llm_update_config()`) and save atomically via `spiral_config_save()` (write `.tmp`, check errors, `rename`).
- **Learner consistency**: Whenever widgets are added, removed, or reconfigured, call `spiral_learner_sync_widgets()` so existing usage stats are preserved.
- **Read-only vs removable**: Built-in widget IDs (`spiral_config_is_builtin_widget_id()`) can be disabled but not deleted; custom widgets can be added and removed.

## 5. Verification Checklist

Before finishing changes in `spiral/`:

1. Build with zero new compiler warnings:
   ```bash
   cmake -B build && cmake --build build -j
   ```
2. Run unit and headless compositor tests:
   ```bash
   ctest --test-dir build --output-on-failure
   ```
3. Smoke-test headless startup when touching compositor code:
   ```bash
   timeout 2 env WLR_BACKENDS=headless WLR_RENDERER=pixman ./build/spiral --settings
   ```
4. For any rendering change, render PNGs of the affected states (including multi-turn 16/25/81-cell and `/` search-filtered states), visually inspect them against `docs/preview.png`, and check for clipped text, overlaps, or stray Cairo lines.
5. Update `config/spiral.conf.example`, `README.md`, and `tests/test_spiral.c` whenever configuration keys, built-in widgets, or controls change.
