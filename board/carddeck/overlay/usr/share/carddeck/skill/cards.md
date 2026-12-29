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

## Card Definitions (User-Defined & Auto-Learned)

Everything under `Launch` on `CardDeck-Launcher` is a **Card Definition**
describing how a card opens (`name`, `key`, `cmd`, `cwd`, `persistent`,
`singleton`). There are strictly two kinds — no eternal built-in cards:

- **User-defined (`~/.config/carddeck/cards.d/*.card`):**
  Created by the user or the user's AI agent. Plain `key=value` format; stays
  until explicitly removed.
  ```ini
  name=Notes
  title=CardDeck-Notes
  key=e
  cmd=nano /root/notes.md
  cwd=/root
  persistent=true
  singleton=true
  ```
  Or manage via CLI:
  ```sh
  carddeck defs define 30-notes --name Notes --key e --cwd /root --persistent --singleton -- nano /root/notes.md
  carddeck defs list --json
  carddeck defs remove 30-notes
  ```
- **Auto-learned & pre-learned (`/var/lib/carddeck/shortcuts/<hash>/`):**
  On fresh install, `Shell` and `btop` are pre-learned once as ordinary
  shortcuts — none are eternal. Whenever the user runs an interactive TUI
  (`ICANON == 0`) inside a shell card and dwells ≥ 15 s, `card-run` records its
  `title`, `argv`, `cwd`, encrypted `env.enc` (`0600`), `count`, `first_used`,
  and `last_used`.
  - After **2 qualifying runs** (`CARDDECK_SHORTCUT_MIN_RUNS`), it appears
    automatically on `CardDeck-Launcher` (top 5 ranked by count/recency), opens
    as a lifecycle-managed persistent card, and replays its saved `cwd`, `argv`,
    and encrypted environment (keeping fresh `DISPLAY` / `XDG_RUNTIME_DIR`).
  - After **30 days** without use (`CARDDECK_SHORTCUT_FADE_DAYS`), unused
    shortcuts (including pre-learned ones) fade out automatically from the
    launcher.
  - Agents can inspect usage telemetry with `carddeck shortcuts list --json`,
    promote a learned shortcut into a user-defined `.card` file with
    `carddeck shortcuts promote <id> --name <Name> --key <k>`, or dismiss one
    with `carddeck shortcuts forget <id>`.

## Persistent State Layout (`/var/lib/carddeck/`)

```text
/var/lib/carddeck/
├── deck              # Ordered persistent card IDs (empty = user closed all; absent = fresh install seeds CardDeck-Shell)
├── next-id           # Monotonic card ID counter
├── .key              # Per-machine 32-byte encryption key (mode 0600)
├── shortcuts/<hash>/ # Auto-learned TUI Card Definitions (fade out after 30d idle)
│   ├── title         # Display label (e.g. "nano /etc/fstab")
│   ├── argv          # NUL-delimited exact command arguments (mode 0600)
│   ├── cwd           # Working directory
│   ├── env.enc       # Encrypted non-volatile environment (mode 0600)
│   └── meta          # count, first_used, last_used (epoch seconds)
└── cards/<id>/
    ├── title         # Card window title
    ├── argv          # NUL-delimited command argv
    ├── cwd           # Live working directory tracked from /proc/<pid>/cwd
    ├── singleton     # Optional dedup key (e.g. btop)
    ├── env.enc       # Encrypted per-card exported environment (mode 0600)
    ├── launch-env.enc # Optional encrypted env replayed when launched from shortcut
    ├── resume-argv   # Optional NUL-delimited foreground command to resume/hint
    ├── resume-mode   # "auto" (TUI >= dwell) or "hint" (short TUI / CLI)
    └── resume-env.enc # Encrypted foreground env overrides for auto-resume
```

Do not edit `deck` or `cards/<id>/` while `card-launcher` is running; use
`carddeck cards`, `carddeck defs`, and `carddeck shortcuts` instead.
