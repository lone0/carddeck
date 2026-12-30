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
  (`carddeck_x86_64_defconfig`, `carddeck_yeeloong_8089_defconfig`,
  `carddeck_qemu_loongson2f_defconfig`).
- Overlays follow a three-tier hierarchy:
  - `board/carddeck/overlay/` — shared common files (locale, base `tmux.conf`, `etc/motd`, Fontconfig rules `75-carddeck-bitmaps.conf` / `76-carddeck-fallback.conf`, `etc/xdg/fcitx5/profile`).
  - `board/carddeck/wayland/overlay/` — Wayland stack (`Sway`, `Foot`, `carddeck-osd`, `carddeck-wm`).
  - `board/carddeck/x11/overlay/` — X11 stack (`ratpoison`, `xterm`, `carddeck-wm`, `libinput`, `xclip` tmux hooks, `S42carddeck` starting session D-Bus + Fcitx 5 + ratpoison, `.ebrc`).
  - `board/carddeck/<target>/` — target-specific overlays, kernel fragments, patches, launchers, and scripts.
- External Buildroot packages under `package/`:
  - `package/card-launcher/` — `card-launcher` and `card-run` C11 sources and host tests.
  - `package/{terminus-font,gnu-unifont,noto-sans-mono,iosevka-term}/` — console bitmap/scalable font stack (downloaded at build time, SHA-256 verified).
  - `package/{carddeck-rime,fcitx5,fcitx5-rime,librime,opencc,marisa-trie,rime-data,xcb-imdkit,iso-codes,carddeck-ecm}/` — cross-platform Fcitx 5 + Rime Chinese pinyin stack (`systemd`+`librsvg` on Wayland/x86_64; `libuv`+`libdbus` without `librsvg` on non-Rust/SysVinit targets like YeeLoong 8089).
  - `package/xclip/` — upstream `xclip 0.13` for X11 clipboard support.
  - `package/{edbrowse,quickjs-ng}/` — zero-Mesa JS/DOM agent browser for non-Wayland targets.
- `buildroot/` is the pinned upstream Buildroot `2026.11` submodule.

Both display stacks provide `F8`/`F9` and `Alt+Tab`/`Alt+Shift+Tab` card
switching, a 2-second card-switch OSD, Fcitx 5 + Rime (`Ctrl+Space`), and start
`CardDeck-Launcher` (`/usr/bin/card-launcher`), which owns, lists (clickable +
`1–9` jump), and restores all persistent cards (seeding a persistent
`CardDeck-Shell` bash card on first boot). Preserve the agent browser
capability on each target (`Cog`/`WPE WebKit` on Wayland; `edbrowse`/`quickjs-ng`
on zero-Mesa X11).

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
- Run host unit tests before committing:
  - `python3 -m unittest discover -s package/card-launcher/tests -v`
  - `python3 -m unittest discover -s board/carddeck/qemu-x86_64/tests -v`
- For target, package, or overlay changes, validate all defconfigs (`0`
  `BR2_LEGACY=y` symbols) and verify hardware support on device before claiming
  it (use `carddeck_qemu_loongson2f_defconfig` for offline Loongson-2F X11
  development, see `.github/skills/loongson-2f-qemu/SKILL.md`). Buildroot
  requires a Linux host/VM with `O=` on a case-sensitive Linux filesystem (see
  `README.md`).
