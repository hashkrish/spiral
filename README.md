# Spiral

Spiral is a Linux Wayland window manager built on `wlroots-0.20`. Open a widget with a click or its number key. Press **F9** to return to the Home spiral.

![Nine Home tiles spiral counterclockwise from Terminal in the center, starting with Clock on the right](docs/preview.png)

The filled center tile has the highest priority. The priority order runs counterclockwise from the center, starting to the right. Enable `show_numbers = true` (or **Settings → General → Numbers**) to display `1`–`9` keycaps on tiles. The outline follows your selection. A dot marks a running app, a pin marks a priority boost, and a down arrow marks a demotion.

Spiral learns locally from app use, time of day, and system conditions. On the Home spiral, press **/** for **universal search** (widgets, installed apps, settings, notes, bookmarks, and `$HOME` files) or **?** for an **AI prompt** such as “plan my tasks” or “music and web”. Both inputs wrap cleanly inside the center cell. If configured, Spiral also sends context and prompts to your model endpoint. Set `provider = none` for local ranking alone.

## Included essential apps (Spiral Design System)

Every built-in view shares the `spiral_ds.h` tokens and `spiral_ui` Cairo/Pango renderer library — continuous counter-clockwise Archimedean spiral placement (`r(θ) = r1 + b·θ`, `x = cx + r·cos(θ)`, `y = cy - r·sin(θ)`) with center-cell `/` search (hiding mismatches), geometry-aware Vim motions, `Ctrl+n`/`Ctrl+p`, `Space`/`Enter`, live themes, opt-in keycaps, and fixed `cell_size` / `cell_gap` / `cell_shrink` / `cell_shape` support:

- **Clock** (9 cells): live time, seconds/day/week, stopwatch start/pause/reset, UTC, timezone, calendar launch.
- **System** (9 cells): live CPU, memory, battery/AC, and root disk meters, uptime, kernel, and `btop`/`top` launch.
- **Notes**: tasks persisted to `~/.config/spiral/notes.txt` (add/edit in center cell, toggle done with `+`/right-click, delete with `d`/middle-click, `/` filter).
- **Media** (9 cells): track status, Play/Pause, Next, Previous, Vol `+`/`-`, Mute (`playerctl` / `wpctl`).
- **Network** (9 cells): online status, interface, IPv4, Bluetooth, hostname, DNS, `nmcli` details.
- **Files**: directory browser starting at `$HOME` (folders first, image/video thumbnails, opening text previews for readable files, hidden toggle, `/` filter, opens files via `xdg-open`).
- **Apps**: `.desktop` launcher scanning system and user apps with resolved application icons (`/` searches all installed apps).
- **Weather** (9 cells): cached forecast, editable location, auto-fetch toggle, manual note update.
- **Web / Bookmarks**: saved bookmarks from `~/.config/spiral/bookmarks.txt`, browser launch, add/delete, `/` filter.
- **Settings**: full `'e'`-spiral configuration for general, LLM, theme, and widgets (auto-saves atomically).
- **Terminal** launches your configured terminal emulator directly. **Spiral AI** opens the priority prompt.

There are twelve built-in widgets. Press **+** to raise `max_cells` (presets `9`, `25`, `49`, `81`). Arrow keys, Vim motions, and `Ctrl+n`/`Ctrl+p` follow the spiral-equation coordinates directly.

## Build & Test

Requirements: `cmake`, `pkg-config`, `wlroots-0.20`, `wayland-server`, `wayland-protocols`, `xkbcommon`, `cairo`, `pangocairo`, `libcurl`, `json-c`, `pixman-1`.

```bash
cd spiral
cmake -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

## Run

Run **nested** inside your current Wayland session (Hyprland/Sway/etc.):

```bash
./build/spiral
./build/spiral --max-cells 25
./build/spiral --settings
./build/spiral --app notes
./build/spiral --app files
```

Or run on a TTY directly (`wlroots` picks the DRM/KMS backend automatically).

## Controls

| Action | Binding |
|---|---|
| Navigate spiral spatially | Arrow keys or Vim `h` / `j` / `k` / `l` |
| Row edge / first / last cell | `0` / `^` / `$`, `gg` (center), `G` (last) |
| Return selection to center | `Home`, `gg`, or `Esc` |
| Step along `'e'` spiral order | `Ctrl+n` / `Ctrl+p` or `Tab` / `Shift+Tab` |
| Open / focus cell's app | Left click cell, `Enter`, `Space`, or keys `1`–`9` |
| Pin or unpin widget | Right click cell (or `P`) |
| Demote or restore widget | Middle click cell (or `D`) |
| Change max visible cells (`9,25,49,81`) | `+` / `-` |
| Universal search (Home spiral) | `/` (widgets, apps, settings, notes, bookmarks, files) |
| AI priority prompt (Home spiral) | `?` or click **Spiral AI** (wraps inside center cell) |
| Apply prompt / lock search filter | `Enter` or click the center cell |
| Cancel prompt / clear search | `Esc` or click outside the spiral |
| Open Settings app | `,`, `Ctrl+,` / `Alt+,` / `Super+,`, or click **Settings** |
| Search Settings (hides mismatches) | `/` inside Settings (center cell; `Esc` clears) |
| Step Settings value (e.g. cell size) | `+`/`-`, `[`/`]`, or right/middle click |
| Save Settings | Auto-saves on change, or `Ctrl+S` / **Save** tile |
| Trigger async LLM sync | `Shift+L` |
| Toggle Home spiral ↔ active app | `Alt+G`, `Super+G`, `Super+Space` or `F9` |
| Cycle open applications | `Alt+Tab` |
| Close active application | `Alt+C` / `Super+C` |
| Quit Spiral | `Alt+Shift+Q` / `Super+Shift+Q` |

## Configuration & Local LLM Setup

Open **Settings** (press `,` or `Ctrl+,`, or run `./build/spiral --settings`) to navigate general, LLM, theme, and widget options in the same `'e'`-spiral layout. You can set `cell_size` to `0` (`Auto`) or a fixed pixel value (`96`, `128`, `160`, `192`, `224`, `256`, `320`, or any integer `48–512`), `cell_gap` to `-1` (`Auto`) or `0–64` px between cells, adjust `cell_shrink` (`0.00–0.10`, default `0.04`) so each outer tile steps down subtly along the spiral, toggle `auto_add_apps` (on by default) and `auto_add_min_uses` (`1–20`, default `3`) to automatically promote frequently used apps to Home with their resolved icons (removing an auto-added tile in **Widgets** suppresses re-adding it), and configure `wallpaper` (click/Enter opens the built-in image file picker; `+`/right-click types a path; or press `+`/right-click on an image in **Files**), `cell_shape` (`rounded`, `square`, `squircle`, `circle`, `diamond`, `hexagon`, `octagon`), `opacity` (`0.20–1.00`), and `blur` (`0–40`). Changes apply live and save atomically to `~/.config/spiral/spiral.conf`. Press `/` inside Settings to search from the center cell — mismatches are hidden until cleared with `Esc`.

You can also copy [spiral.conf.example](config/spiral.conf.example) to `~/.config/spiral/spiral.conf` manually.

To enable the small LLM backend with Ollama:

```bash
ollama pull qwen2.5:0.5b
ollama serve
```

Learned state, transitions, app-focus dwell, idle events, search selections, and interaction history are automatically persisted to SQLite3 at `~/.local/share/spiral/spiral.db` (legacy `learner.json` files auto-import once on first launch).
