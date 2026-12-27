# CardDeck design

This document records the current design decisions and their reasons. For
build commands and supported targets, see [README.md](README.md).

## Text-first cards and startup order

**Decision:** CardDeck presents fullscreen, text-based cards rather than a
desktop. Both display stacks start two cards in deterministic order:
1. **Card #1 — `CardDeck-Monitor`:** `/usr/bin/card-monitor` (focused on boot).
2. **Card #2 — `CardDeck-TUI`:** `tmux` session `carddeck`.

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
adds broad Latin coverage in a compact scalable font. Glyph coverage does not
provide an input method, and Unifont covers the Basic Multilingual Plane rather
than every regional CJK variant.

## Monitor card

**Decision:** `card-monitor` (`package/card-monitor/`) is a portable C terminal
program reading Linux `/proc` and updating in place without full-screen clears.

**Reason:** Cross-compiles identically for both `x86_64` and `mips64el`
Loongson-2F targets with host unit tests (`package/card-monitor/tests/`).

## Buildroot version pinning, startup, and locale

**Decision:**
- The `buildroot` submodule pins Buildroot `2026.11` (`fdd5941e9753`, Linux
  6.18 LTS headers, modern Sway/Foot/Xorg/tmux), with a clean single-bump
  upgrade path to Buildroot `2027.02` LTS when released.
- Shared `etc/locale.conf` and `00-locale.sh` select `en_US.UTF-8`
  (`BR2_GENERATE_LOCALE="en_US.UTF-8"`). On X11, `S42carddeck` starts
  `ratpoison` under `LC_ALL=C` (matching Buildroot's purged X11 locale table)
  while launching `xterm`, `tmux`, and `card-monitor` under `en_US.UTF-8`.

**Reason:** Keeps both targets aligned on a single Buildroot tree and ensures
`tmux 3.6b` and `ratpoison 1.4.9` start cleanly on every boot without
locale-related exits.

## Image and data safety

**Decision:** Each target builds into its own Buildroot output directory, and
hardware deployment preserves existing OS partitions (e.g., YeeLoong Cocreate
Debian 5.0 remains PMON `default 0`).

**Reason:** Rebuilding or flashing an active filesystem can corrupt or erase
existing OS data.
