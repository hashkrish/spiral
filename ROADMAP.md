# Roadmap

The spiral, search, settings, ranking, lock screen, notifications and most of what everyday apps expect from a compositor are in place. What is left is mainly multiple monitors and the first release. Phases are in priority order.

## 1. Everyday app basics

- [x] Drag-and-drop
- [x] Middle-click paste (primary selection)
- [x] Keep menus on screen near its edges
- [x] Weather fetch
- [x] Touchpad and mouse settings: tap-to-click, natural scrolling and pointer speed
- [x] Volume, brightness and media keys

## 2. A full session

- [x] Clipboard managers (data control)
- [x] Screenshots and screen sharing: capture protocols and desktop portal setup
- [x] Login screen entry: a session file and `XDG_CURRENT_DESKTOP`
- [x] Power: turn the display off when idle; suspend, restart and shut down from System
- [x] Pointer lock and relative motion for games
- [x] Text input and input methods, including Indic and CJK typing
- [x] Recover from GPU resets

## 3. Windows and monitors

The first two items change Spiral's core model. Agree on the design before coding; see the [proposal](docs/design-windows-and-monitors.md).

- [ ] Multiple monitors: per-monitor windows, scale and arrangement
- [ ] Side-by-side windows: decide whether a split view fits the spiral design
- [x] Window switcher: a spiral of open windows for `Alt+Tab`

## 4. Release readiness

- [x] CI: build, unit tests and a headless startup check
- [x] Headless tests for windows, focus, dragging, popups and the lock screen
- [x] Split input and output handling out of `spiral_compositor.c` as phases 1 and 3 touch them
- [x] Version number and Arch package recipe
- [ ] License and first version tag

## 5. What makes Spiral different

- [x] AI actions that you confirm, such as opening an app or changing a setting
- [x] Show why a tile is ranked where it is
- [x] Notification action buttons, and history that survives a restart
