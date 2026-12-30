# Spiral

Spiral is a Wayland compositor for Linux built on `wlroots-0.20`. Essentials are built in, so there is no separate launcher, bar, notification daemon, wallpaper tool or screen locker to install. It arranges apps and widgets in a spiral, with the highest-priority tile at the center. Spiral learns from what you use, the time of day, and system conditions. Ranking works locally without a model server.

![Nine Home tiles spiral counterclockwise from Terminal in the center, starting with Clock on the right](docs/preview.png)

## Build and run

You'll need a C11 compiler, glibc 2.34 or newer, CMake 3.16 or newer, `pkg-config`, POSIX threads, `wayland-scanner`, and `wayland-protocols`. Install the development files for these libraries, listed by their `pkg-config` names.

- **Wayland and input** — `wlroots-0.20`, `wayland-server`, `xkbcommon`, `libinput`
- **Rendering** — `cairo`, `pangocairo`, `pixman-1`
- **Data and networking** — `sqlite3`, `json-c`, `libcurl` 7.85 or newer
- **Session** — `pam`, `libsystemd`, `xcb`, `xcb-icccm`, and Xwayland at runtime for X11 apps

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

## Install

On Arch Linux, the package in [`packaging/arch`](packaging/arch/PKGBUILD) builds the latest commit from GitHub.

```sh
cd packaging/arch
makepkg -si
```

Elsewhere, install the libraries listed above and run these commands.

```sh
cmake -B build -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build -j
sudo cmake --install build
```

The `/usr` prefix also installs the lock screen's PAM service in `/etc/pam.d/spiral`. With any other prefix the lock screen uses the `login` service. `spiral --version` prints the installed version.

## Login session

Installing adds a **Spiral** entry to `share/wayland-sessions`. Log out and pick it in your display manager. Spiral sets `XDG_CURRENT_DESKTOP=spiral`, `XDG_SESSION_DESKTOP=spiral` and `XDG_SESSION_TYPE=wayland` for the apps it starts. When it runs the display itself, it also passes these and the display names to systemd user and D-Bus activated services. It does not do this when nested in another desktop.

## Desktop portals

Apps use portals for file dialogs, screenshots and screen sharing. Install `xdg-desktop-portal-wlr` for screenshots and screen sharing and `xdg-desktop-portal-gtk` for the rest. Spiral installs `share/xdg-desktop-portal/spiral-portals.conf` to select them. Screenshots and screen sharing also need Spiral's screen capture protocols, which ship in the same release.

### Startup options

| Command | Result |
| --- | --- |
| `./build/spiral --max-cells 25` | Show up to 25 Home tiles |
| `./build/spiral --settings` | Open Settings directly |
| `./build/spiral --app files` | Start in the file browser |
| `./build/spiral --config ./test.conf` | Use a different configuration file |
| `./build/spiral --startup 'foot'` | Launch a command at startup |
| `./build/spiral --version` | Print the version |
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
| Show why the selected tile ranks where it does | `i` (`i` or `Esc` to return) |
| Raise or lower the tile limit (9, 25, 49, 81) | `+` / `-` or `]` / `[` |
| Open Settings | `,` |
| Enter a ranking prompt | `?` or click **Spiral AI** |
| Request a model refresh | `Shift+L` |

### Windows and session

| Action | Keys |
| --- | --- |
| Switch between Home and the focused window | `F9`, `Alt+G`, `Super+G`, or `Super+Space` |
| Toggle Settings | `Ctrl+,`, `Alt+,`, or `Super+,` |
| Switch windows (see below) | `Alt+Tab` / `Alt+Shift+Tab` |
| Close the focused window | `Alt+C` or `Super+C` |
| Lock the screen | `Super+L` or `Ctrl+Alt+L` |
| Volume, mute, mic mute | Media keys (`wpctl`; raising stops at 100%) |
| Play, pause, next, previous, stop | Media keys (`playerctl`) |
| Screen brightness | Brightness keys (logind; never fully off) |
| Reload the config file | `Super+Shift+R` or `Alt+Shift+R` |
| Open notifications | `Super+N` |
| Save a screenshot | `Print` |
| Quit Spiral | `Alt+Shift+Q` or `Super+Shift+Q` |
| Switch to another TTY | `Ctrl+Alt+F1`–`F12` |

#### Window switcher

A quick **Alt+Tab** goes back to the previous window. Keep **Alt** held to see open windows as a spiral, most recently used first: the center is the current window. Release **Alt** to switch.

| While it is open | Keys and mouse |
| --- | --- |
| Next or previous window | `Tab` / `Shift+Tab` or `Ctrl+n` / `Ctrl+p` |
| Move in a direction | Arrow keys (and `h` `j` `k` `l` with Vim keys on), or point with the mouse |
| Switch now | `Enter`, `Space`, `1`–`9` or click |
| Close the selected window | `d`, `c` or middle-click |
| Cancel | `Esc` or click outside the spiral |

From Home, Settings or a built-in app, the center is the most recent window and is selected first. The spiral shows at most 81 windows. Tiles show icons and titles, not live previews.

## Session essentials

### Screen lock

Press **Super+L** or **Ctrl+Alt+L**, or open **System → Lock**. Type your password and press **Enter**. In a session started from a TTY or display manager, Spiral also locks after 10 idle minutes (**Settings → General → Lock after**, 0 to disable), before the system suspends, and on `loginctl lock-session`. Video players that inhibit idling keep the screen unlocked. Volume, mute, play/pause and brightness keys keep working on the lock screen; mic mute, next, previous and stop do not.

### Display power

In a session started from a TTY or display manager, displays turn off after 15 idle minutes (**Settings → General → Screen off**, 0 to disable), or about 30 seconds after input stops once the screen is locked. Any key, button or pointer movement turns them back on; that key or button press does nothing else. Windows stay where they are. Idle inhibitors apply as for locking. External tools such as `wlopm` can switch displays through `wlr-output-power-management`.

The password is checked by PAM in a separate process, using `/etc/pam.d/spiral` if it exists and the `login` service otherwise. Failed attempts count toward your system's lockout policy. If you can't unlock, switch to another TTY with **Ctrl+Alt+F3** and end the Spiral process. Spiral has its own lock screen and does not support external lockers such as swaylock or hyprlock.

### Screenshots and screen sharing

**Print** saves a PNG of every monitor to `Screenshots` in your pictures folder (`XDG_PICTURES_DIR`, else `~/Pictures`) and shows the path in a popup. It does nothing while the screen is locked.

`grim`, `wf-recorder`, OBS and `xdg-desktop-portal-wlr` work through the screencopy, export-dmabuf and image-copy-capture protocols. Single windows can be captured too, including hidden ones (`grim -T <identifier>`); menus and other popups are not part of a window capture. While locked, screen captures show only the lock screen and window captures are stopped. As on other wlroots compositors, any Wayland app you run can capture the screen without asking.

If the graphics driver resets, Spiral rebuilds its renderer and briefly resizes windows so they redraw. An app that ignores this stays blank until it next redraws, and running window captures stop.

### Notifications

Spiral provides `org.freedesktop.Notifications` on the session bus. New notifications pop up as a tile in the top-right corner for six seconds; critical ones stay until clicked. Click a popup to run its default action; if it has other actions but no default one, the click opens it instead. Right-click a popup to open it. The **Notifications** tile keeps the last 24, with search, **Quiet** (no popups except critical), and **Clear**; entries you have opened are dimmed.

Opening a notification shows the message at the center with a tile for each action it offers (up to four, plus **Open** for the default one), **Dismiss** and **Back**. `Esc` returns to the list. Actions are offered only while the app that sent them is still connected to the session bus, so a sender that exits immediately (`notify-send` without `-A` or `-w`) has none. An action closes the notification unless the sender marked it resident.

History is kept in Spiral's database (readable only by you) and restored after a restart, without actions. Notifications marked transient are never saved. Set `save_notifications = false`, or turn off **History** in Settings, to delete what is stored and save nothing. If another notification daemon already owns the name, Spiral leaves it in charge.

### Displays and apps

- **Scaling:** **Settings → General → Scale** is Auto or 0.5 to 3. Auto uses 1, 1.5 or 2 based on the screen's pixel density. The value applies to every monitor. X11 apps are upscaled and can look soft above 1.
- **X11 apps:** run through Xwayland, which starts on first use.
- **Layer-shell:** on-screen keyboards, pickers and similar surfaces work. Spiral's Home covers the `background` and `bottom` layers.
- **Multiple monitors:** Spiral's interface and app windows use the first monitor. The lock screen covers all of them.
- **Copy, paste and drag:** drag-and-drop works within an app, and middle-click pastes selected text. To drag to another window, press **Alt+Tab** while holding the button. During a drag each **Tab** switches windows at once, without the spiral.
- **Clipboard managers:** tools such as `cliphist` and `wl-clipboard` work in the background. This means any Wayland app you run can read the clipboard without being focused.
- **Wallpaper:** built in, under **Settings → Theme → Wallpaper**.

### Typing in other languages

Spiral supports input methods such as fcitx5 and IBus for Chinese, Japanese, Korean and Indic typing in application windows. Install your input method and its engines, then start it with Spiral:

```sh
./build/spiral --startup 'fcitx5 -d'
```

For IBus, use `--startup 'sh -c "ibus-daemon -dr && exec /usr/lib/ibus/ibus-wayland"'` (the path varies by distribution). `--startup` runs one command; to start more than one program, put them in a script.

Native Wayland apps that support `text-input-v3` (GTK 3 and 4, and many others) need no environment variables. For Qt apps and X11 apps, set these before starting Spiral so that everything it launches inherits them (replace `fcitx` with `ibus` for IBus):

```sh
export QT_IM_MODULE=fcitx
export XMODIFIERS=@im=fcitx
export GTK_IM_MODULE=fcitx   # only for X11 (XWayland) GTK apps
```

- **Privacy:** an input method sees what you type into text fields and can type into applications, and Spiral cannot tell a real one from any other program. Only one can be connected at a time, and **any Wayland client you run can take that place if it is free.** Virtual keyboard input is accepted only from the connected input method, so tools such as `wtype` do not work. Nothing typed on the lock screen reaches the input method.
- **Spiral's own screens:** search, notes, prompts and settings do not use the input method. They accept non-Latin text from a keyboard layout, for example `kb_layout = us,in` with `kb_variant = ,tam`.

## Built-in widgets

Spiral includes thirteen widgets and shows up to nine by default. Press **+** on Home to make room for more, or use **/** to find a widget that's out of view.

| Widget | What you can do |
| --- | --- |
| **Apps** | Find and launch installed applications from their `.desktop` entries. |
| **Files** | Browse from `$HOME`, toggle hidden files, preview text and thumbnails, and open files with `xdg-open`. |
| **Terminal** | Launch your configured terminal emulator. |
| **Web** | Open the browser and manage bookmarks. |
| **Notes** | Add or edit tasks in the center tile. Toggle completion with `+` or right-click. Delete with `d` or middle-click. |
| **Clock** | Check local time and UTC, run a stopwatch, or open a calendar. |
| **System** | Check CPU, memory, battery, disk usage, uptime, and kernel version. Launch `btop` or `top`. Lock, suspend, restart or shut down through logind; restart and shut down need a second press within a few seconds. |
| **Network** | Check the active interface, IPv4 address, hostname, DNS, and Bluetooth status. |
| **Notifications** | Read, search and dismiss notifications, or silence popups. |
| **Media** | Control playback with `playerctl` and volume with `wpctl`. |
| **Weather** | View the weather for a place you name, or write the weather note yourself. |
| **Settings** | Adjust layout, theme, widgets, and model settings. |
| **Spiral AI** | Describe what you want to do to influence tile priorities. |

### Why here

Select a tile on Home and press **i**. The center shows the widget and its rank; each surrounding tile is one reason, strongest first, such as “Used often around this time” or “You pinned it”. The bar is that reason's share of the listed reasons. Reasons shown in the warning color count against the tile.

## Configuration

Press **,** on Home to open Settings. Changes apply immediately and save automatically to `~/.config/spiral/spiral.conf` by default. After editing the file by hand, press **Super+Shift+R** to reload it; do this before changing anything in Settings or pinning a tile, which would save over your edit. For manual edits, see the [annotated configuration example](config/spiral.conf.example), including custom widget definitions.

In Settings, press **Enter** to toggle a switch, cycle a choice, or edit a value. Use **+** / **-**, **]** / **[**, or right-click / middle-click to step through values. In the center editor, **Enter** applies a change and **Esc** cancels it. Press **Ctrl+S** to save manually.

### Layout and appearance

| Section | Key | Default | Options |
| --- | --- | --- | --- |
| `[general]` | `max_cells` | `9` | Limit Home to 1–81 tiles. |
| `[general]` | `cell_size` | `0` | Auto-fit or set 48–512 px. Fixed sizes shrink if needed to fit the screen. |
| `[general]` | `cell_gap` | `-1` | Automatic spacing or 0–64 px. |
| `[general]` | `cell_shrink` | `0.04` | Set how quickly tiles shrink outward, from 0 to 0.10. Use 0 for equal sizes. |
| `[general]` | `show_numbers` | `false` | Show position labels on the first nine tiles. |
| `[general]` | `scale` | `0` | Display scale. 0 is Auto, or 0.5–3. |
| `[general]` | `lock_after_min` | `10` | Idle minutes before locking (0–240, 0 never). |
| `[general]` | `screen_off_min` | `15` | Idle minutes before displays turn off (0–240, 0 never). |
| `[general]` | `vim_keys` | `false` | Enable Vim motions (`h/j/k/l`, `0/^/$`, `gg/G`). |
| `[theme]` | `cell_shape` | `rounded` | `rounded`, `square`, `squircle`, `circle`, `diamond`, `hexagon`, or `octagon`. |
| `[theme]` | `wallpaper` | Unset | Image path, including paths starting with `~/`. |
| `[theme]` | `opacity` | `0.82` | Tile opacity from 0.20 to 1.00. |
| `[theme]` | `blur` | `16` | Wallpaper blur behind tiles from 0 to 40. |

To pick a wallpaper, open **Settings → Theme → Wallpaper** or right-click an image in **Files**. Right-click the Wallpaper setting to type a path instead.

### Weather

Set **Weather → Location** to a city or place name, then turn on **Auto-fetch**. Spiral gets the current weather from [wttr.in](https://wttr.in) every 30 minutes, which sends the location to that service. It is off by default, and nothing is fetched while the location is blank. A fetch replaces a note you wrote with **Set Note**. The keys are `weather_fetch` and `weather_location` under `[general]`.

### Keyboard

The `[input]` section uses the same names as Hyprland's `input {}` block, so you can copy your values across. For example, to make Caps Lock act as Ctrl:

```ini
[input]
kb_layout = us
kb_options = ctrl:nocaps
```

| Key | Default | Meaning |
| --- | --- | --- |
| `kb_layout` | System default | XKB layout, or several separated by commas. |
| `kb_variant` | System default | Variant for each layout. Requires `kb_layout`. |
| `kb_options` | System default | XKB options such as `ctrl:nocaps`, `caps:escape`, `caps:swapescape`, or `grp:alt_shift_toggle`. |
| `kb_model`, `kb_rules` | System default | XKB model and rules file. |
| `repeat_rate` | `25` | Key repeats per second (0–200, 0 disables). |
| `repeat_delay` | `450` | Milliseconds before a held key repeats (100–2000). |

The settings apply to Spiral and every app in it. Press **Super+Shift+R** after editing. If the layout cannot be loaded, Spiral shows a notification and uses the default keymap. Spiral shortcuts follow the active layout, so switch to a Latin layout to use letter shortcuts.

### Mouse and touchpad

These keys also live in `[input]` and in **Settings → Input**, where changes apply at once. Hyprland nests touchpad options in `touchpad {}`; Spiral uses flat keys instead.

| Key | Default | Meaning |
| --- | --- | --- |
| `sensitivity` | `0` | Pointer speed, -1.0 to 1.0. |
| `accel_profile` | Device default | Blank, `flat`, or `adaptive`. |
| `natural_scroll` | `false` | Natural scrolling for mice. |
| `left_handed` | `false` | Swap primary and secondary buttons. |
| `scroll_factor` | `1.0` | Mouse scroll multiplier, 0.1 to 10. |
| `touchpad_natural_scroll` | `false` | Natural scrolling for touchpads. |
| `tap_to_click` | `true` | Tap the touchpad to click. |
| `disable_while_typing` | `true` | Ignore the touchpad while typing. |
| `touchpad_scroll_factor` | `1.0` | Touchpad scroll multiplier, 0.1 to 10. |
| `clickfinger_behavior` | `false` | Two-finger press is right click, three-finger press is middle. |

Device settings apply to hardware Spiral drives through libinput, and only where the device supports them. Inside another desktop session, the host controls the devices and only the scroll factors apply.

Games and remote desktops can lock or confine the pointer and read relative motion. This works only for the focused window. Press **F9** to get the pointer back; the lock screen releases it too.

### Automatic app shortcuts

Spiral adds frequently used apps to Home by default. Under `[general]`, set `auto_add_min_uses` to adjust the threshold (1–20, default 3) or `auto_add_apps = false` to disable this feature. Removing an automatically added app in **Settings → Widgets** prevents Spiral from adding it again.

## Optional model ranking

### ChatGPT subscription

Install a recent Codex CLI on Spiral’s `PATH` and run `codex login` to sign in with your ChatGPT account. If you’re already signed in, check with `codex login status`. Spiral uses your account’s Codex allowance. Set **Model** in LLM & AI or use `codex_model` in the file. Leave it blank to use the CLI default. [Codex authentication](https://learn.chatgpt.com/docs/auth)

Choose **Settings → LLM & AI → Provider → codex** and set **Sync interval** to **0** for manual use. You can also set these options in `spiral.conf`.

```ini
[llm]
provider = codex
codex_model = gpt-6-luna
timeout_ms = 60000
sync_interval_sec = 0
```

On Home, press **?**, type a question or a ranking preference such as `prioritize music and web`, and press **Enter**. The center tile shows progress and the reply. Press **Esc** to dismiss it, or press **?** to start another prompt. The Codex provider uses a minimum timeout of 30 seconds.

### Pi harness (experimental)

Put the [Pi CLI](https://pi.dev/) on Spiral’s `PATH` and configure a model and sign in through Pi. In **Settings → LLM & AI**, choose **Provider → pi** and leave **Sync interval** at **0** to send requests only on demand. Set **Model** to a Pi model such as `provider/model`, or leave it blank to use Pi’s default. The equivalent keys in `spiral.conf` are `provider`, `pi_model`, and `sync_interval_sec` in the `[llm]` section.

Press **?** on Home to submit a prompt and read the reply in Spiral’s center tile. Spiral starts a fresh Pi process for each request with tools, extensions, and session saving disabled. The Pi provider uses a minimum timeout of 30 seconds.

### Claude Code

Put a recent [Claude Code CLI](https://code.claude.com/docs/en/setup) with `--safe-mode` support on Spiral’s `PATH` and sign in with `claude auth login`. Choose **Settings → LLM & AI → Provider → claude**. Leave **Model** blank to use the `haiku` alias, which lets Claude Code pick the current Haiku model. Enter an alias such as `sonnet` or a full model ID to override it. In `spiral.conf`, use `provider = claude` and the optional `claude_model` key in `[llm]`.

With **Sync interval** set to **0**, press **?** on Home to send a prompt on demand and see the reply in the center tile. Spiral runs Claude Code in print mode with tools and session saving disabled. The Claude Code provider uses a minimum timeout of 30 seconds.

### Ollama and OpenAI-compatible endpoints

Spiral uses local ranking by default. To enable manual requests to Ollama, set the following in `spiral.conf`.

```ini
[llm]
provider = ollama
endpoint = http://127.0.0.1:11434/api/chat
sync_interval_sec = 0
```

Set `provider = none` to disable model requests. A positive sync interval enables a request at startup and recurring requests at that interval in seconds. **Existing configurations keep their provider and interval.** Check both when upgrading.

### Actions you confirm

When you submit a prompt with **?**, the model can also propose up to three actions: open an enabled widget, launch an installed app, or change one of these settings: `max_cells`, `cell_size`, `cell_gap`, `cell_shrink`, `show_numbers`, `vim_keys`, `scale`, `cell_shape`, `opacity`, `blur` and `accent`. Spiral checks every proposal against your configuration and installed apps and discards the rest. It never takes a command from the model, and these actions cannot change widget commands, model or endpoint settings, or screen locking.

Nothing runs by itself. A confirmation spiral lists what each action will do, in Spiral's own words. Press **Enter** or click a tile to run that one action; the others are dropped. **Esc**, **Cancel** or a click outside drops them all. Number keys do nothing there, and activation is ignored for half a second after it appears. A reply that arrives after you left Home, started another prompt or locked the screen offers no actions, and neither do background refreshes. Changed settings are saved like changes made in Settings.

With a prompt, Spiral also sends the names, current values and allowed ranges of the settings above, the IDs of enabled widgets, and at most eight installed apps (desktop ID and name) whose names match words in your prompt.

### What is sent

Requests include the model, local time, CPU, memory and battery levels, widget IDs, usage statistics and transition counts. Widget IDs can identify apps. Pressing **?** and submitting a prompt also sends that prompt. Apart from the app names described above, window titles, search history, note text, previous prompts, IP addresses, media titles and weather text stay local.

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
| `~/.local/share/spiral/spiral.db` | SQLite database of learned priorities, app usage, focus time, idle events, search selections, and notification history |
| `~/.cache/spiral/weather.txt` | Cached weather text |

When the database is empty, Spiral imports legacy learning data from `learner.json` in the same directory if present.
