# Spiral

Spiral is a Wayland compositor for Linux built on `wlroots-0.20`. It arranges apps and widgets in a spiral, with the highest-priority tile at the center. Spiral learns from what you use, the time of day, and system conditions. Ranking works locally without a model server.

![Nine Home tiles spiral counterclockwise from Terminal in the center, starting with Clock on the right](docs/preview.png)

## Build and run

You'll need a C11 compiler, glibc 2.34 or newer, CMake 3.16 or newer, `pkg-config`, POSIX threads, `wayland-scanner`, and `wayland-protocols`. Install the development files for these libraries, listed by their `pkg-config` names.

- **Wayland and input** — `wlroots-0.20`, `wayland-server`, `xkbcommon`
- **Rendering** — `cairo`, `pangocairo`, `pixman-1`
- **Data and networking** — `sqlite3`, `json-c`, `libcurl` 7.85 or newer

Optional extras include `gdk-pixbuf-2.0` at build time for image formats beyond PNG and `ffmpegthumbnailer` at runtime for video thumbnails.

From the repository root, build Spiral and run the tests.

```sh
cmake -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
```

To try Spiral in a window, run it from a terminal in your existing Wayland session. You can also launch it from a TTY for a standalone session.

```sh
./build/spiral
```

Press **/**, type **notes**, and press **Enter** to open the first match. Press **F9** to return to Home or **Alt+Shift+Q** to quit Spiral.

### Startup options

| Command | Result |
| --- | --- |
| `./build/spiral --max-cells 25` | Show up to 25 Home tiles |
| `./build/spiral --settings` | Open Settings directly |
| `./build/spiral --app files` | Start in the file browser |
| `./build/spiral --config ./test.conf` | Use a different configuration file |
| `./build/spiral --startup 'foot'` | Launch a command at startup |
| `./build/spiral --help` | List options, app names, and shortcuts |

## Getting around

Tile order starts at the center, moves right, then winds counterclockwise. The outline marks your selection. A dot on Home marks a running app, a pin shows a priority boost, and a down arrow shows a demotion.

Use the arrow keys to move in a direction or **Tab** to follow the spiral. Number keys work even when their labels are hidden. Turn on **Settings → General → Numbers** to see them.

Vim keys are off by default. Turn on **Settings → General → Vim keys** (or set `vim_keys = true`) to use them.

| Action | Keys or mouse |
| --- | --- |
| Move left, down, up, right | Arrow keys, or `h`, `j`, `k`, `l` with Vim keys |
| Next or previous tile in spiral order | `Tab` / `Shift+Tab` or `Ctrl+n` / `Ctrl+p` |
| First or last tile in the current row | `0` or `^` / `$` (Vim keys) |
| Center tile | `Home`, or `gg` with Vim keys |
| Last tile | `G` (Vim keys) |
| Activate a tile | Left-click, `Enter`, or `Space` |
| Activate by position | `1`–`9` (`1` is the center, `2` is the tile to its right) |
| Cancel an edit, clear a filter, or go back one level | `Esc` or click outside the spiral |

### Search

Press **/** on Home to search widgets, installed apps, settings, notes, bookmarks, and visible files and folders directly under `$HOME`. Open **Files** to browse deeper. Inside a built-in app or Settings, **/** filters the current view.

Type in the center tile. Nonmatching tiles disappear and the first match is highlighted. Press **Enter** to open it, **Ctrl+n** to advance through matches, or **Ctrl+p** to return to the search field. If nothing matches, only the center tile remains.

### Home shortcuts

| Action | Keys or mouse |
| --- | --- |
| Pin or unpin a widget | `p` or right-click |
| Demote or restore a widget | `d` or middle-click |
| Raise or lower the tile limit (9, 25, 49, 81) | `+` / `-` or `]` / `[` |
| Open Settings | `,` |
| Enter a ranking prompt | `?` or click **Spiral AI** |
| Request a model refresh | `Shift+L` |

### Windows and session

| Action | Keys |
| --- | --- |
| Switch between Home and the focused window | `F9`, `Alt+G`, `Super+G`, or `Super+Space` |
| Toggle Settings | `Ctrl+,`, `Alt+,`, or `Super+,` |
| Cycle open windows | `Alt+Tab` |
| Close the focused window | `Alt+C` or `Super+C` |
| Quit Spiral | `Alt+Shift+Q` or `Super+Shift+Q` |
| Switch to another TTY | `Ctrl+Alt+F1`–`F12` |

## Built-in widgets

Spiral includes twelve widgets and shows up to nine by default. Press **+** on Home to make room for all twelve, or use **/** to find a widget that's out of view.

| Widget | What you can do |
| --- | --- |
| **Apps** | Find and launch installed applications from their `.desktop` entries. |
| **Files** | Browse from `$HOME`, toggle hidden files, preview text and thumbnails, and open files with `xdg-open`. |
| **Terminal** | Launch your configured terminal emulator. |
| **Web** | Open the browser and manage bookmarks. |
| **Notes** | Add or edit tasks in the center tile. Toggle completion with `+` or right-click. Delete with `d` or middle-click. |
| **Clock** | Check local time and UTC, run a stopwatch, or open a calendar. |
| **System** | Check CPU, memory, battery, disk usage, uptime, and kernel version. Launch `btop` or `top`. |
| **Network** | Check the active interface, IPv4 address, hostname, DNS, and Bluetooth status. |
| **Media** | Control playback with `playerctl` and volume with `wpctl`. |
| **Weather** | View cached weather, edit the location, or update the weather note manually. |
| **Settings** | Adjust layout, theme, widgets, and model settings. |
| **Spiral AI** | Describe what you want to do to influence tile priorities. |

## Configuration

Press **,** on Home to open Settings. Changes apply immediately and save automatically to `~/.config/spiral/spiral.conf` by default. For manual edits, see the [annotated configuration example](config/spiral.conf.example), including custom widget definitions.

In Settings, press **Enter** to toggle a switch, cycle a choice, or edit a value. Use **+** / **-**, **]** / **[**, or right-click / middle-click to step through values. In the center editor, **Enter** applies a change and **Esc** cancels it. Press **Ctrl+S** to save manually.

### Layout and appearance

| Section | Key | Default | Options |
| --- | --- | --- | --- |
| `[general]` | `max_cells` | `9` | Limit Home to 1–81 tiles. |
| `[general]` | `cell_size` | `0` | Auto-fit or set 48–512 px. Fixed sizes shrink if needed to fit the screen. |
| `[general]` | `cell_gap` | `-1` | Automatic spacing or 0–64 px. |
| `[general]` | `cell_shrink` | `0.04` | Set how quickly tiles shrink outward, from 0 to 0.10. Use 0 for equal sizes. |
| `[general]` | `show_numbers` | `false` | Show position labels on the first nine tiles. |
| `[general]` | `vim_keys` | `false` | Enable Vim motions (`h/j/k/l`, `0/^/$`, `gg/G`). |
| `[theme]` | `cell_shape` | `rounded` | `rounded`, `square`, `squircle`, `circle`, `diamond`, `hexagon`, or `octagon`. |
| `[theme]` | `wallpaper` | Unset | Image path, including paths starting with `~/`. |
| `[theme]` | `opacity` | `0.82` | Tile opacity from 0.20 to 1.00. |
| `[theme]` | `blur` | `16` | Wallpaper blur behind tiles from 0 to 40. |

To pick a wallpaper, open **Settings → Theme → Wallpaper** or right-click an image in **Files**. Right-click the Wallpaper setting to type a path instead.

### Automatic app shortcuts

Spiral adds frequently used apps to Home by default. Under `[general]`, set `auto_add_min_uses` to adjust the threshold (1–20, default 3) or `auto_add_apps = false` to disable this feature. Removing an automatically added app in **Settings → Widgets** prevents Spiral from adding it again.

## Optional model ranking

Spiral uses local ranking by default. To enable manual requests to Ollama, set the following in `spiral.conf`.

```ini
[llm]
provider = ollama
endpoint = http://127.0.0.1:11434/api/chat
sync_interval_sec = 0
```

Set `provider = none` to disable model requests. A positive sync interval enables a request at startup and recurring requests at that interval in seconds. **Existing configurations keep their provider and interval.** Check both when upgrading.

Requests include the model, local time, CPU, memory and battery levels, widget IDs, usage statistics and transition counts. Widget IDs can identify apps. Pressing **?** and submitting a prompt also sends that prompt. Window titles, search history, note text, previous prompts, IP addresses, media titles and weather text stay local.

Remote endpoints require HTTPS. HTTP is allowed for `localhost`, `127.0.0.1` and `[::1]`. Changing the endpoint in Settings clears the saved bearer token. Responses over 1 MiB are rejected.

To use the default model, start Ollama with `ollama serve` if it isn't already running. In another terminal, download the model.

```sh
ollama pull qwen2.5:0.5b
```

With `provider = ollama`, press **Shift+L** on Home to refresh priorities, or press **?**, type `music and web`, and press **Enter**. The [example configuration](config/spiral.conf.example) also covers OpenAI-compatible endpoints, refresh intervals, and the weight given to model rankings.

## Launching apps and handling files

Spiral gives each launch a single focus request that expires after ten seconds or another key or button press. A window must belong to the launched session or present the launch token. Settings and active editors keep focus. Use **Alt+Tab** to switch to a background window.

Installed apps and automatically added widgets launch with separate arguments. Files and bookmarks go to `xdg-open` as one argument. Only use trusted commands for `--startup` and manually created custom widgets, which run through the shell.

Images and video thumbnails load asynchronously in up to two resource-limited processes. A stalled preview times out after five seconds. The decoded pixels are cached in memory.

## Local files

Spiral creates private directories with mode 0700 and saves configuration, notes, bookmarks and the database with mode 0600. The optional API key is stored in plaintext in the configuration file. Keep copies and backups private.

Spiral follows `XDG_CONFIG_HOME`, `XDG_DATA_HOME`, and `XDG_CACHE_HOME`. The default paths are listed below.

| Path | Contents |
| --- | --- |
| `~/.config/spiral/spiral.conf` | Settings and widget definitions |
| `~/.config/spiral/notes.txt` | Notes and tasks |
| `~/.config/spiral/bookmarks.txt` | Web bookmarks |
| `~/.local/share/spiral/spiral.db` | SQLite database of learned priorities, app usage, focus time, idle events, and search selections |
| `~/.cache/spiral/weather.txt` | Cached weather text |

When the database is empty, Spiral imports legacy learning data from `learner.json` in the same directory if present.
