# CardDeck design

This document records the current design decisions and their reasons. For
build commands and supported targets, see [README.md](README.md).

## Cards, unmanaged windows, and startup order

**Definition:**
- A **card** is a TUI application inside a fullscreen terminal launched and
  lifecycle-managed by `card-launcher` (`/usr/bin/card-launcher`).
- A **window** created by a third-party application, CLI command, or AI agent
  (such as `Cog`) may look and feel identical in Sway or `ratpoison`, but it is
  not a card and its lifecycle belongs to its creator.

**Decision:** CardDeck presents fullscreen, text-based cards rather than a
desktop. Both display stacks start `CardDeck-Launcher` (`/usr/bin/card-launcher`),
which is the direct parent process of every managed card terminal and displays
a live clickable `Open Cards` list (mouse click or `1–9` to jump directly to
any card). On a fresh install (when `/var/lib/carddeck/deck` does not yet
exist), `card-launcher` seeds a persistent shell card (`CardDeck-Shell`,
`/bin/bash -l`) as the factory card so `cwd` and encrypted per-card environment
variables persist across reboots (`tmux` remains installed for ad-hoc use).
Once `/var/lib/carddeck/deck` exists, users decide whether it stays open or is
closed across reboots until the disk is formatted or reinstalled.

**Reason:** The card and its text interaction are the product. Window
management, terminals, and graphics infrastructure support that experience;
they are not substitutes for it. Graphical launchers or browser cards are not
the intended interface.

## Three-tier overlay split: common, display stack, and board

**Decision:** Root filesystem overlays are split into three layers, listed in
order in `BR2_ROOTFS_OVERLAY`:
1. `board/carddeck/overlay/` — Shared files (`etc/locale.conf`,
   `etc/profile.d/00-locale.sh`, base `etc/tmux.conf` with `,foot*:Tc,xterm*:Tc`
   and `source-file -q /etc/tmux-backend.conf`).
2. `board/carddeck/wayland/overlay/` **or** `board/carddeck/x11/overlay/` —
   Display-stack configuration.
3. `board/carddeck/<target>/overlay/` — Board-specific files (`fstab`, GPU
   driver config, session autostart, init drop-ins).

**Reason:** Separating Wayland (`Sway`/`Foot`/`carddeck-osd`) and X11
(`ratpoison`/`xterm`/`libinput`/`xclip` hooks/`S42carddeck`) from the common
base lets both stacks share locale and `tmux` configuration without leaking
Sway or systemd files onto X11/BusyBox images (or vice versa).

## Display stacks: Wayland vs. X11 2D EXA

**Decision:**
- **Wayland (`board/carddeck/wayland/overlay/`):** Uses Sway and Foot on
  DRM/KMS targets (`qemu-x86_64`). `F8`/`F9` and `Alt+Tab`/`Alt+Shift+Tab`
  switch fullscreen cards; `carddeck-osd` + `jq` + `swaybar` display a 2-second
  index/title OSD on focus changes.
- **X11 (`board/carddeck/x11/overlay/`):** Uses modular X.Org 21.1, `ratpoison`,
  and `xterm` on 2D-only / non-DRM hardware (`yeeloong-8089`). Provides the
  same card-switching hotkeys (`F8`/`F9`, `Alt+Tab`/`Alt+Shift+Tab`, `Alt+1..5`,
  `Alt+q`, `Alt+Return`) and a 2-second focus OSD using `ratpoison`'s native
  transient message bar (`addhook switchwin info`, `set msgwait 2`,
  `set bargravity ne`, `set bgcolor #243043`, zero background daemon or `jq`).

**Reason:** Legacy 2D-only GPUs such as the Silicon Motion SM712 LynxEM+ on
the Lemote YeeLoong 8089 have no upstream DRM/KMS driver and no 3D unit.
Wayland/wlroots requires DRM/KMS and Mesa/Pixman software compositing, whereas
X.Org + `xf86-video-siliconmotion` uses the SM712 2D hardware engine directly
with zero Mesa/3D overhead (~58 MB RAM used at idle).

## SM712 2D EXA hardware acceleration safety on Loongson-2F

**Decision:** On `yeeloong-8089`:
- `xf86-video-siliconmotion 1.7.10` is patched under
  `board/carddeck/yeeloong-8089/patches/xdriver_xf86-video-siliconmotion/` for
  MIPS64: replaces x86 `inb`/`outb` with SM712 MMIO/`vgaHW`, clears dangling
  `pSmi->IOBase` in `SMI_UnmapMem`, and keeps SM712 MMIO enabled across
  `SMI_DisableMmio` (since MIPS has no x86 PIO to re-enable it).
- `etc/X11/xorg.conf.d/10-sm712.conf` explicitly preloads `vgahw`, `exa`, and
  `int10` (avoiding `RTLD_NOW` unresolved symbols at `dlopen`), sets
  `VideoRam 4096`, `UseBIOS "off"`, `HWCursor "true"`, `AccelMethod "EXA"`,
  `pci_burst "false"`, `pci_retry "false"`, and `EXANoComposite "true"`.
- A fallback `fbdev` + `ShadowFB` config is retained at
  `/etc/X11/xorg-fbdev.conf`.

**Reason:** Enabling `pci_burst`/`pci_retry` or EXA `Composite` on SM712 RevB0
behind the Loongson-2F Bonito64 bridge deadlocks the PCI bus. With those
options disabled, hardware-accelerated `EXA Solid` (409.8 fps vs. 43.9 fps on
`fbdev`, 9.3x), `EXA CopyArea` scroll (176.0 fps vs. 51.3 fps, 3.4x), and the
hardware sprite cursor run with zero `SMI_GEReset` errors.

## Loongson-2F toolchain, kernel, and OpenSSH

**Decision:**
- The `yeeloong-8089` toolchain is configured as `mips64el` N64 hard-float with
  `--with-arch=loongson2f --with-tune=loongson2f` and
  `-march=loongson2f -mtune=loongson2f -Wa,-mfix-loongson2f-nop`.
- Linux `6.18.66` LTS (`lemote2f_defconfig` + `linux-yeeloong.fragment`)
  enables `CONFIG_CPU_LOONGSON2F_WORKAROUNDS=y`, `CONFIG_SECCOMP=y`, and
  `CONFIG_SECCOMP_FILTER=y`, and produces PMON-bootable `vmlinuz` / `vmlinux`.
- OpenSSH `10.6p2` is built with `# BR2_PACKAGE_OPENSSH_SANDBOX is not set`
  (`SANDBOX_NULL`) in `carddeck_yeeloong_8089_defconfig`.

**Reason:** Loongson-2F implements MIPS-III (not MIPS64r1/r2) and has a known
NOP pipeline erratum; configuring both GCC and the toolchain wrapper guarantees
zero illegal opcodes across glibc and userspace. OpenSSH 10.x's seccomp
sandbox aborted `sshd-session` on `lemote2f` before banner exchange; enabling
kernel `SECCOMP` and disabling the OpenSSH sandbox makes SSH reliable across
kernel updates.

## Clipboard integration

**Decision:** Shared `etc/tmux.conf` enables `mouse on` and `set-clipboard on`
(OSC 52). X11 targets additionally package upstream **`xclip 0.13`**
(`package/xclip/`) and load `etc/tmux-backend.conf` for mouse-drag copy to
X11 `CLIPBOARD`.

**Reason:** Buildroot `2026.11` does not ship `xclip` or `xsel`. While OSC 52
handles outbound terminal writes, terminal AI agents (OpenCode, Codex, Neovim)
and `tmux` copy-pipe rely on `xclip` on X11 for programmatic clipboard reads,
in-app copy buttons, and MIME target queries (`-t TARGETS`, `UTF8_STRING`,
`image/png`).

## AI-agent browser capability (Wayland vs. zero-Mesa X11)

**Decision:**
- **Wayland (`carddeck_x86_64_defconfig`):** Includes `Cog` + `WPE WebKit`
  (no browser card launched by default).
- **Zero-Mesa X11 (`carddeck_yeeloong_8089_defconfig`):** Packages
  **`edbrowse 3.8.19`** (`package/edbrowse/`) backed by **`quickjs-ng 0.19.0`**
  (`package/quickjs-ng/`) and `libcurl`, plus a ready-to-use `/root/.ebrc`
  (cookies, CA certs, cache dir, JS enabled by default).

**Reason:** Modern `WPEWebKit` and `WebKitGTK` (2.50+) require `libEGL` /
Mesa3D, which is unnecessary weight on a 2D-only MIPS-III board with no 3D GPU.
`edbrowse` + `quickjs-ng` provides full ES2023 JavaScript, DOM manipulation,
forms, and cookies over stdin/stdout (~5 MB combined) with zero Mesa or GUI
dependencies — ideal for programmatic AI-agent web access.

## Terminal fonts

**Decision:** Both Wayland (`foot`) and X11 (`xterm` via `libXft`/Fontconfig)
use **Terminus** at its native 16-pixel bitmap size (`8x16` cells) as the
primary terminal font, with scalable **Noto Sans Mono** for extended Latin and
**GNU Unifont** (`16x16` bitmap) as the CJK/BMP fallback. Both OSDs (`swaybar`
and `ratpoison`) use **Noto Sans Mono**. Shared Fontconfig rules
(`75-carddeck-bitmaps.conf` and `76-carddeck-fallback.conf`) enable the bitmap
families and define the fallback chain; `/etc/motd` provides a multilingual
smoke test.

**Reason:** Terminus is engineered for crisp pixel-aligned terminal reading
with minimal CPU overhead, while 16-pixel Unifont aligns 2:1 with Terminus
for CJK glyphs without shifting `tmux` pane borders. Because Terminus has
12 px ascent / 4 px descent while Unifont CJK glyphs use 14 px ascent / 2 px
descent, `foot` uses `line-height=20px` and `xterm` sets `scaleHeight: 1.15`
(~18–19 px rows, `127x31` cells on the YeeLoong's 1024x600 LCD) so tall CJK
strokes are never clipped while bitmaps remain 1:1 unscaled. Noto Sans Mono
adds broad Latin coverage in a compact scalable font. Unifont covers the Basic
Multilingual Plane rather than every regional CJK variant; when Rime is enabled,
scalable `unifont.otf` is also installed so Pango can render the Fcitx 5
candidate popup.

## Input methods

**Decision:** Both Wayland (`qemu-x86_64`) and X11 (`yeeloong-8089`) targets
enable `BR2_PACKAGE_CARDDECK_RIME`, which installs **Fcitx 5** (`5.1.25`),
**Rime** (`librime 1.19.0`, `fcitx5-rime 5.1.17`), OpenCC (`1.4.2`), and the
simplified Chinese pinyin schema (`pinyin_simp`), with a shared default profile
(`/etc/xdg/fcitx5/profile`: `keyboard-us` + `rime`).
- **Wayland (`qemu-x86_64`):** Enables both Wayland and X11 frontends (with
  XWayland in Sway), uses `systemd` as the Fcitx event loop backend and
  `librsvg` for SVG theme assets, and starts `fcitx5` inside `dbus-run-session`
  from `sway/config`.
- **X11 (`yeeloong-8089`):** Enables the X11 frontend (`xcb-imdkit` XIM) with
  zero Wayland/Mesa/Rust/systemd dependencies by selecting the `libuv` event
  loop + `libdbus` and disabling optional `librsvg` (`ENABLE_LIBRSVG=OFF`,
  rendering candidate popups via Cairo/Pango). `S42carddeck` starts a session
  `dbus-daemon` (`/run/user/0/bus`) and `fcitx5` before `ratpoison` and exports
  `XMODIFIERS=@im=fcitx` and `XCOMPOSEFILE` to all `xterm` cards.

**Reason:** One shared Fcitx 5 + Rime stack works identically on Wayland
text-input (`foot`) and native X11 XIM (`xterm`) without pulling systemd,
Wayland, Mesa, or Rust onto legacy 2D MIPS64 hardware. GTK and Qt input
modules are not included.

## Card launcher and persistent cards

**Decision:** `card-launcher` (`package/card-launcher/`) is a portable C11
program that combines the system dashboard (board/CPU model including MIPS
`/proc/cpuinfo`, online CPU count, `/proc` uptime/load/CPU/memory updated in
place) with persistent card lifecycle management:
- **Parent-process ownership & Card Definitions:** `card-launcher` is the direct
  parent of every managed card terminal (`foot` on Wayland, `xterm` on X11 via
  the display-stack `/usr/bin/carddeck-wm` adapter). There are strictly two
  kinds of **Card Definitions** on the launcher:
  1. **User-defined (`~/.config/carddeck/cards.d/*.card`):** Defined by the user
     or the user's AI agent (`carddeck defs define ...`); stay until removed.
  2. **Auto-learned (`/var/lib/carddeck/shortcuts/<hash>/`):** Recorded by
     `card-run` at the 15 s TUI dwell event with encrypted `env.enc`, promoted
     after 2 qualifying runs, and fading out after 30 idle days (none eternal).
     On fresh install, `Shell` and `btop` are pre-learned once as ordinary
     shortcuts so they follow the exact same card persistence and fade-out
     lifecycle as any other learned shortcut.
  Definitions may also set `persistent=false` for ephemeral cards omitted from
  `deck`. WM keybindings (`Alt+Enter` calling `card-launcher --open ...` over a
  local Unix socket) also spawn terminals through `card-launcher`. Both
  `card-launcher` and `card-run` are purely event-driven (DECSET 1004 focus
  pause + `SIGCHLD`/`SIGUSR1`/`SIGUSR2` self-pipes, zero background polling).
- **Persistent state (`/var/lib/carddeck/`):** Stores the ordered `deck` list,
  monotonic `next-id`, and per-card directories `cards/<id>/{title,argv,cwd[,singleton]}`
  using atomic `tmp` + `fsync` + `rename` writes. On boot, `card-launcher`
  restores all persisted cards in their saved order and returns focus to
  `CardDeck-Launcher`.
- **Direct container (`card-run`):** Each managed terminal runs
  `/usr/bin/card-run <id>`, which exports `CARDDECK_CARD_ID` /
  `CARDDECK_CARD_DIR`, restores and tracks live `cwd` from
  `/proc/<child_pid>/cwd`, and provides encrypted per-card environment storage
  (`card-run --save-env` / `--load-env`, ChaCha20 + HMAC-SHA256 keyed by a
  per-machine `0600` `/var/lib/carddeck/.key`, written to `cards/<id>/env.enc`
  with `0600`). A shared bash profile hook (`etc/profile.d/20-card-env.sh` +
  `/usr/share/carddeck/card-env.bash`) transparently saves and restores all
  user-exported variables across reboots (skipping only volatile session
  variables such as `DISPLAY`, `DBUS_SESSION_BUS_ADDRESS`, and `PWD`), while
  `etc/profile.d/10-prompt.sh` provides a vivid `user@host cwd` prompt.
  `card-run` also tracks the live foreground process via `tcgetpgrp(STDIN_FILENO)`
  (displayed in `card-launcher`'s live `Open Cards` list via tmpfs) and inspects
  `tcgetattr()`'s `ICANON` bit plus dwell time (`CARDDECK_RESUME_DWELL_SEC`,
  default `15 s`, excluding power commands like `reboot`/`poweroff`): an
  interactive TUI (`ICANON == 0`) that dwelled in the foreground is saved with
  its exact NUL-delimited `/proc/<fg>/cmdline` and encrypted inline environment
  (`resume-argv`, `resume-mode=auto`, `resume-env.enc`) and auto-resumed inside
  the restored shell after reboot; shorter TUIs or cooked-mode CLI commands
  (`ICANON == 1`) are recorded as `hint`, printing a top-of-screen notice and
  loading the command into bash history (`Up + Enter`) instead of auto-running.
  If the TUI app crashes or fails to launch (non-zero exit or crash signal),
  `card-run` keeps the card open with all error messages visible (`Enter` to
  restart, `Alt+Q` to close), preserving it across reboots so it is resurrected
  next boot. Clean exits (`exit 0`) close the terminal.
- **Shutdown-safe close detection:** `Alt+Q` uses standard WM close
  (`kill`/`delete`), leaving unmanaged windows untouched. When a managed child
  terminal exits, `card-launcher` wakes via `SIGCHLD`, waits a 50 ms debounce,
  and removes the card from `deck` only if `card-launcher` is not shutting down
  and `carddeck-wm ping` confirms the WM is still alive. Reboot, poweroff,
  service restart, or sudden power loss leaves `deck` intact.
- **Deferred:** Restoring last screen text (`cards/<id>/screen.txt`) is
  deferred to a future phase; the per-card directory reserves space for it.

**Reason:** Making `card-launcher` the parent of all managed card terminals
gives exact card count, order, and close detection directly from POSIX process
semantics without WM polling or `Alt+Q` hacks, while separating the card
container (`card-run`) from the TUI app ensures crashed apps remain inspectable
and recoverable across reboots. Cross-compiles identically for `x86_64` and
`mips64el` Loongson-2F with host unit tests (`package/card-launcher/tests/`).

## Event-driven runtime architecture (zero background polling)

**Decision:** Both `card-launcher` and `card-run` are single-threaded C11
processes driven exclusively by POSIX `poll(2)` kernel event multiplexing rather
than background timer loops:

- **`card-launcher` `poll(2)` event loop (5 multiplexed fds):**
  1. `sigchld_pipe[0]` — woken immediately by `SIGCHLD` when any managed card
     terminal exits or is closed via `Alt+Q`.
  2. `ipc_fd` (`$XDG_RUNTIME_DIR/card-launcher.sock`) — woken by WM open
     requests (`Alt+Enter` → `card-launcher --open`), CLI calls, and `NOTIFY`
     pushes from `card-run`.
  3. `STDIN_FILENO` — woken by keyboard input, SGR mouse clicks, and DECSET
     1004 terminal focus notifications (`\033[I` FocusIn / `\033[O` FocusOut).
  4. `/dev/rfkill` (`<linux/rfkill.h>`) — woken immediately by the kernel on
     WLAN hardware/software rfkill changes.
  5. `NETLINK_ROUTE` (`RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR`)
     — woken immediately on link up/down (`IFF_LOWER_UP`), DHCP IPv4/IPv6 lease
     changes, and NIC hotplug.
  6. `wpa_mon.fd` (attached only while the inline `[w] WiFi` pop-up is open;
     `wpa_supplicant` `SOCK_DGRAM` `ATTACH`) — woken immediately on
     `CTRL-EVENT-SCAN-RESULTS`, `CTRL-EVENT-SCAN-FAILED`, and association state
     changes so slow-scanning radios (e.g. ~8 s on USB `rtl8187`) populate live
     without fixed-delay polling.
  When `card-launcher` is unfocused (hidden behind another fullscreen card),
  `poll()` blocks with `timeout = -1` (0 wakeups/s, 0.0% CPU); while focused on
  Slot 0, a 2 s timeout refreshes only the visible clock/CPU/memory stats.
- **`card-run` → `card-launcher` push notifications:** `card-run` blocks in
  `poll()` on a unified `event_pipe` self-pipe fed by `SIGCHLD`, `SIGTERM`/
  `SIGHUP`, `SIGUSR1` (sent by bash's `PROMPT_COMMAND`), and `SIGUSR2` (sent by
  bash's `DEBUG` trap when starting a command). Only when a card's live
  foreground command (`fg`), `cwd`, or newly promoted learned shortcut actually
  changes does `card-run` send a non-blocking `NOTIFY\0` message over
  `card-launcher.sock` (with `SIGPIPE` ignored / `MSG_NOSIGNAL`). Direct-app
  cards (`btop`, `carddeck-wifi`, etc.) write their initial label before
  `fork()` and sleep in `poll(..., -1)` until exit or shutdown.
- **Window Manager / `carddeck-wm` notifications:** `/usr/bin/carddeck-wm` is a
  stateless one-shot adapter (`spawn`, `focus`, `slots`, `wait`, `ping`), not a
  polling daemon. `card-launcher` learns of WM switches via DECSET 1004
  FocusIn/FocusOut from `xterm`/`foot`, learns of card closes via `SIGCHLD`,
  and learns of new cards via `card-launcher.sock` — running `carddeck-wm slots`
  only on startup, card open, card close, or FocusIn (never on a timer).

**Reason:** Eliminates background wakeups across Xorg, `ratpoison`/`sway`,
`fcitx5`, `card-launcher`, and every idle `card-run` instance (verified at 0
wakeups/5 s per idle card and 0.8% total idle CPU on a 2009 800 MHz Loongson-2F
YeeLoong 8089), while keeping UI reactions to card switches, rfkill, and network
events instantaneous.

## Two-tier WiFi management and RF monitoring

**Decision:** WiFi is split into two interfaces sharing a common C11 control
library (`wifi_ctl.c`) built strictly on mainline cross-platform Linux APIs
(`wpa_supplicant` Unix `SOCK_DGRAM` control interface, `nl80211`/`iw`,
`/dev/rfkill`, `NETLINK_ROUTE`, `/sys/class/net`, `getifaddrs()`):

- **Everyday inline widget & ephemeral pop-up (`card-launcher`, `wifi_popup.c`):**
  Row 10 of `CardDeck-Launcher` shows live signal bars, SSID, connection state,
  and IPv4/IPv6 addresses (falling back to the active `ARPHRD_ETHER` wired NIC
  when no wireless adapter is present), paired with clickable/hotkeyed
  `[w] WiFi` and `[m] Monitor` actions. Pressing `w` opens an ephemeral inline
  profile pop-up to switch saved profiles, scan and connect (masked passphrase
  prompt), add hidden SSIDs, edit SSID/PSK/priority, forget profiles, or
  disconnect; pressing `Esc`/`q` dismisses it back to the clean dashboard.
- **Long-lived professional RF monitor card (`/usr/bin/carddeck-wifi`):**
  Opened via `[m] Monitor` or `carddeck wifi monitor` as a singleton managed
  card. Uses a responsive full-screen `TIOCGWINSZ`/`SIGWINCH` layout with
  side-by-side framed panes (`Link & Radio PHY` on the left; `Signal Quality,
  Error Statistics & Nearby APs` with co-channel count and `[s]` rescan on the
  right) plus full-width multi-row rolling throughput and auto-scaled signal
  dBm charts (up to 300 s ring buffer, scaling dynamically to terminal width and
  height). When unfocused (`\033[O`), it skips `iw` forks, scan reads, and
  terminal redraws while continuing lightweight 1 s sysfs/RSSI sampling so the
  temporal history is intact when switching back.
- **Managed `wpa_supplicant` persistence (`S40wpa_supplicant`):** Auto-detects
  `/sys/class/net/*/wireless` at boot, migrates `/etc/wpa_supplicant.conf` into
  `/var/lib/carddeck/wpa_supplicant.conf` (`0600`, `update_config=1`) so saved
  profiles survive rootfs updates, and silently exits on wired-only hardware.

**Reason:** Average users touch WiFi rarely and want an unobtrusive live status
indicator plus a disposable pop-up, whereas technicians troubleshooting wireless
links want a persistent diagnostic card with continuous 60-second history. Using
only mainline Linux APIs ensures identical behavior from legacy 2009 USB
802.11b/g hardware (`rtl8187`) up to modern Wi-Fi 7 `nl80211` adapters.

## Buildroot version pinning, startup, and locale

**Decision:**
- The `buildroot` submodule pins Buildroot `2026.11` (`fdd5941e9753`, Linux
  6.18 LTS headers, modern Sway/Foot/Xorg/tmux), with a clean single-bump
  upgrade path to Buildroot `2027.02` LTS when released.
- Shared `etc/locale.conf` and `00-locale.sh` select `en_US.UTF-8`
  (`BR2_GENERATE_LOCALE="en_US.UTF-8"`). On X11, `S42carddeck` starts
  `ratpoison` under `LC_ALL=C` (matching Buildroot's purged X11 locale table)
  while launching `xterm`, `tmux`, and `card-launcher` under `en_US.UTF-8`.

**Reason:** Keeps both targets aligned on a single Buildroot tree and ensures
`tmux 3.6b` and `ratpoison 1.4.9` start cleanly on every boot without
locale-related exits.

## On-device CLI and self-service agent skill

**Decision:** Every image installs a lightweight POSIX CLI (`/usr/bin/carddeck`:
`info [--json]`, `cards`, `defs`, `shortcuts`, `wifi`, `im`, `reload`, `docs`)
and a concise on-device skill under `/usr/share/carddeck/skill/` (`SKILL.md`,
`cards.md`, `wifi.md`, `shell.md`, plus a display-stack-specific `display.md`
layered by `wayland/overlay` or `x11/overlay`), exposed at the single open path
`~/.agents/skills/carddeck`.
User customizations live in persistent override locations (`~/.bashrc` sourced
via `/etc/profile.d/90-user-bashrc.sh`, `~/.Xresources` merged by
`S42carddeck`, and `~/.config/sway/local.conf` included by `sway/config`).

**Reason:** Any coding agent a user runs on the device can discover CardDeck's
conventions, inspect the active Wayland or X11 stack via `carddeck info --json`,
and safely customize prompts, terminals, or cards without vendor-specific agent
adapters or editing read-only system defaults under `/usr/share/carddeck/`.

## Loongson-2F QEMU offline development runner

**Decision:** `configs/carddeck_qemu_loongson2f_defconfig` builds a patched
Buildroot `host-qemu` `11.0.0` (`-M malta -cpu Loongson-2F`) alongside a
single-CPU, 64-bit, 16 KiB-page Malta Linux `6.18.66` kernel and graphical
CardDeck X11 rootfs (`1024x600` Bochs display via X.Org `modesetting` with
`AccelMethod "none"`, or Cirrus VGA via `fbdev`). Two in-repo patches under
`board/carddeck/qemu-loongson2f/patches/` enable Loongson-2F `.g` integer
arithmetic (also fixing signed `mod.g` 32-bit sign-extension in upstream QEMU),
private 3-operand FMA (`madd/msub/nmadd/nmsub.{s,d,ps}` in `SPECIAL2`), and
`CONFIG_CPU_LOONGSON2F` on Malta without enabling MIPS-IV or Loongson-3 LEXT.

**Reason:** Lets CardDeck X11, `card-launcher`, Fcitx 5 + Rime, and MIPS-III /
Loongson-2F userspace development and graphical testing continue seamlessly
when physical YeeLoong 8089 hardware is offline, while keeping all patches
reproducible inside the repository.

## Image and data safety

**Decision:** Each target builds into its own Buildroot output directory, and
hardware deployment preserves existing OS partitions (e.g., YeeLoong Cocreate
Debian 5.0 remains in PMON boot menu). On both QEMU targets (`qemu-x86_64` via
`carddeck-data-init.service` and `qemu-loongson2f` via `S00carddeck-data`),
`/root`, `/home`, and `/var/lib` live on a separate ext4 data disk
(`LABEL=carddeck-data`, `data/qemu-<target>.ext4`) initialized once so
persistent cards, encrypted card envs, Rime user dictionaries, and `~/.bashrc`
survive root image rebuilds.

**Reason:** Rebuilding or flashing an active filesystem can corrupt or erase
existing OS data, and separating guest data on QEMU preserves Rime learned
words and `/var/lib/carddeck` state across rootfs replacements without hiding
upgraded system files.
