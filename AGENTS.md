# CardDeck

## Purpose

CardDeck is a text-oriented interface made of fullscreen cards, not a desktop.
Keep cards text-based and the card interaction central when extending the
project. Sway, Wayland, X.Org, ratpoison, and terminal emulators are
implementation tools, not the product's user interface. Do not introduce
graphical launchers, browser cards or other graphical interfaces as substitutes
for text cards.

## Where to start

- Read `README.md` for supported targets, overlay layering, build steps,
  board-adding guidance, and the disk warning.
- Read `DESIGN.md` for design decisions and their reasons; keep it current
  when those decisions change.
- `configs/` contains the Buildroot defconfig for each target
  (`carddeck_x86_64_defconfig`, `carddeck_yeeloong_8089_defconfig`).
- Overlays follow a three-tier hierarchy:
  - `board/carddeck/overlay/` — shared common files (locale, base `tmux.conf`).
  - `board/carddeck/wayland/overlay/` — Wayland stack (`Sway`, `Foot`, `carddeck-osd`).
  - `board/carddeck/x11/overlay/` — X11 stack (`ratpoison`, `xterm`, `libinput`, `xclip` tmux hooks, `S42carddeck`, `.ebrc`).
  - `board/carddeck/<target>/` — target-specific overlays, kernel fragments, patches, and scripts.
- `package/card-launcher/` contains the Buildroot package, C sources
  (`card-launcher` and `card-run`), and tests for the launcher and persistent
  card container; `package/xclip/` provides upstream `xclip 0.13` for X11
  clipboard support; `package/edbrowse/` + `package/quickjs-ng/` provide the
  zero-Mesa JS/DOM agent browser for non-Wayland targets.
- `buildroot/` is the pinned upstream Buildroot `2026.11` submodule.

Both display stacks provide `F8`/`F9` and `Alt+Tab`/`Alt+Shift+Tab` card
switching, a 2-second card-switch OSD, and start `CardDeck-Launcher`
(`/usr/bin/card-launcher`), which owns and restores all persistent cards
(seeding `CardDeck-TUI` running `tmux` session `carddeck` on first boot).
Preserve the agent browser capability on each target (`Cog`/`WPE WebKit` on
Wayland; `edbrowse`/`quickjs-ng` on zero-Mesa X11).

## Extending CardDeck

- Support multiple hardware targets with separate
  `configs/carddeck_<target>_defconfig` files and target directories under
  `board/carddeck/<target>/`.
- Keep `BR2_ROOTFS_OVERLAY` ordered as:
  1. `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/overlay`
  2. `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/<wayland|x11>/overlay`
  3. `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/<target>/overlay`
  Never put Wayland-only, X11-only, or systemd-only files into the shared base
  `board/carddeck/overlay/`.
- Keep board-specific Buildroot package patches numbered under
  `board/carddeck/<target>/patches/<package>/` and referenced via
  `BR2_GLOBAL_PATCH_DIR` without discarding existing entries. Never edit the
  `buildroot/` submodule directly.
- Use a separate Buildroot output directory per target. Never rebuild or
  overwrite a disk used by a running VM or device.
- Run `python3 -m unittest discover -s package/card-launcher/tests` for launcher
  and container changes. For target or overlay changes, validate defconfigs for
  affected targets and verify hardware support on device before claiming it.
