# Persistent Cards (`card-launcher` & `card-run`)

## How Cards Work

`card-launcher` (`/usr/bin/card-launcher`) is the system dashboard and direct
parent process of every managed card terminal (`foot` on Wayland, `xterm` on
X11 via `/usr/bin/carddeck-wm`). Each managed terminal runs `/usr/bin/card-run <id>`.

- **Switching cards:** `F9` / `F8`, `Alt+Tab` / `Alt+Shift+Tab`, or click any
  card in the live `Open Cards` list on `CardDeck-Launcher` (or press `1–9`).
- **Factory card:** On first boot (absent `deck`), `card-launcher` seeds a
  persistent `CardDeck-Shell` (`/bin/bash -l`). `tmux` remains installed if you
  want split panes or SSH detach.
- **New shell card:** `Alt+Enter` (calls `card-launcher --open ...`).
- **Close card:** `Alt+Q` (or clean `exit 0` from the app). Closing removes the
  card from persistent state; reboot/poweroff preserves all open cards.
- **Live foreground tracking & reboot resume:** `card-run` tracks each card's
  live foreground command (shown in `Open Cards` and `carddeck cards list`).
  Interactive TUIs (`ICANON == 0` on the PTY) that dwell ≥ 15 s
  (`CARDDECK_RESUME_DWELL_SEC`) auto-resume with their exact `argv`, `cwd`, and
  environment after reboot; shorter TUIs or cooked-mode CLI commands show a
  top-of-screen notice and are added to bash history (`Up + Enter` to rerun).
- **Crash retention:** If a TUI app crashes or exits non-zero, `card-run` keeps
  the card open with its output (`Enter` restarts in place, `Alt+Q` closes,
  reboot resurrects it).

## Persistent State Layout (`/var/lib/carddeck/`)

```text
/var/lib/carddeck/
├── deck              # Ordered card IDs (empty = user closed all; absent = fresh install seeds CardDeck-Shell)
├── next-id           # Monotonic card ID counter
├── .key              # Per-machine 32-byte encryption key (mode 0600)
└── cards/<id>/
    ├── title         # Card window title
    ├── argv          # NUL-delimited command argv
    ├── cwd           # Live working directory tracked from /proc/<pid>/cwd
    ├── singleton     # Optional dedup key (e.g. btop)
    ├── env.enc       # Encrypted per-card exported environment (mode 0600)
    ├── resume-argv   # Optional NUL-delimited foreground command to resume/hint
    ├── resume-mode   # "auto" (TUI >= dwell) or "hint" (short TUI / CLI)
    └── resume-env.enc # Encrypted foreground env overrides for auto-resume
```

Do not edit `deck` or `cards/<id>/` while `card-launcher` is running; use
`carddeck cards list` or `carddeck cards open ...` instead.
