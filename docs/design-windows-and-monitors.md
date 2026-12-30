# Design proposal: monitors and side-by-side windows

Status: **proposal, not agreed, nothing implemented.** The roadmap asks for agreement on these two items before coding. Each open decision has a recommendation, so a reply such as "agree, except 3" is enough.

## Where things stand

- One window is visible at a time, full screen, on the first monitor. `server->focused` and the `home_visible` / `settings_visible` / `app_visible` flags describe the whole session.
- Home, Settings and the built-in apps each render one buffer, sized for the first monitor.
- Every monitor gets the same `scale` and is placed automatically, left to right.
- Other monitors show only layer-shell surfaces and the lock screen.

## Multiple monitors

**Model.** Each monitor shows either one window or a Spiral view. One monitor is *active*: it has keyboard focus, and new windows, Home and popups open there. A window belongs to one monitor and fills it.

This moves "what is visible" from the server to `struct spiral_output`: a `shown` window plus a flag for the Spiral view. `server->focused` becomes the active monitor's shown window. There is still one copy of Home, Settings and app state, so only one Spiral view is open at a time.

| # | Decision | Recommendation | Alternative |
| --- | --- | --- | --- |
| 1 | How a monitor becomes active | Clicking it, or `Super+Tab` to the next monitor. Moving the pointer alone does nothing. | Focus follows the pointer between monitors |
| 2 | What an idle monitor shows | Wallpaper only | A second, read-only Home |
| 3 | Moving a window | `Super+Shift+Tab` sends it to the next monitor and follows it | Drag, which has no visible handle in Spiral |
| 4 | Unplugging a monitor | Its windows move to the active monitor and return when the same monitor reconnects, matched by make, model and serial | They stay where they moved |
| 5 | Arrangement and scale | A `[monitor.NAME]` section with `scale`, `position`, `mode` and `enabled`, plus a Settings tile per monitor. The existing `scale` stays as the default. | Support `wlr-output-management` only and leave it to external tools such as `kanshi` |

**Order of work**

1. Move visibility into `spiral_output`, with no visible change on one monitor.
2. Per-monitor windows and the active monitor.
3. Configuration and hotplug memory.
4. The Settings view.

Headless tests with two outputs cover steps 1 to 3.

**Risks.** Focus, the lock screen, popups and layer surfaces all assume the first monitor today. Mixed scales also mean Home must be rendered again when it moves to another monitor.

## Side-by-side windows

**Does it fit?** The spiral is about one thing at the center. General tiling would add a second layout language with its own borders, resizing and shortcuts. A single pair covers the common cases (editor and docs, video and notes) without that.

| # | Decision | Recommendation | Alternative |
| --- | --- | --- | --- |
| 6 | Support it at all | Yes, limited to two windows | No split; rely on a second monitor |
| 7 | Making a pair | In the window switcher, a secondary action (right-click or `+`) places that window beside the current one | A dedicated shortcut that takes the previous window |
| 8 | Ratio | Three steps: half, two thirds, one third. No free resizing. | Draggable divider |
| 9 | Look | The configured `cell_gap` between the two, and the usual accent ring on the focused one | No gap and no ring |
| 10 | Leaving the pair | Closing either window, or opening another one, returns to a single full window | Remember pairs |

Paired windows would be told they are tiled rather than fullscreen. Today every window is told it is fullscreen, and some apps hide their controls in that state, so the change should be checked against common apps.

On monitors that are taller than they are wide, the pair stacks vertically.

**Order.** Do this after monitors step 2. A pair is then a second `shown` slot on an output, and building it earlier would mean writing it twice.
