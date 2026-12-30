# Roadmap

The spiral, search, settings, ranking, lock screen and notifications are in place. What is missing is mostly what everyday apps expect from a compositor, so that comes before new widgets. Phases are in priority order. Basic CI from phase 4 should start early, to protect the larger changes in phases 2 and 3.

## 1. Everyday app basics

- [x] Drag-and-drop
- [x] Middle-click paste (primary selection)
- [x] Keep menus on screen near its edges
- [x] Weather fetch
- [ ] Touchpad and mouse settings: tap-to-click, natural scrolling and pointer speed
- [ ] Volume, brightness and media keys

## 2. A full session

- [x] Clipboard managers (data control)
- [ ] Screenshots and screen sharing: capture protocols and desktop portal setup
- [ ] Login screen entry: a session file and `XDG_CURRENT_DESKTOP`
- [ ] Power: turn the display off when idle; suspend, restart and shut down from System
- [ ] Pointer lock and relative motion for games
- [ ] Text input and input methods, including Indic and CJK typing
- [ ] Recover from GPU resets

## 3. Windows and monitors

The first two items change Spiral's core model. Agree on the design before coding.

- [ ] Multiple monitors: per-monitor windows, scale and arrangement
- [ ] Side-by-side windows: decide whether a split view fits the spiral design
- [ ] Window switcher: a spiral of open windows for `Alt+Tab`

## 4. Release readiness

- [ ] CI: build, unit tests and a headless startup check
- [ ] Headless tests for windows, focus, dragging, popups and the lock screen
- [ ] Split input and output handling out of `spiral_compositor.c` as phases 1 and 3 touch them
- [ ] License, version tag and Arch package

## 5. What makes Spiral different

- [ ] AI actions that you confirm, such as opening an app or changing a setting
- [ ] Show why a tile is ranked where it is
- [ ] Notification action buttons, and history that survives a restart
