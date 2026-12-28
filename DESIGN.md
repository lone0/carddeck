# CardDeck design

This document records the current design decisions and their reasons. For
build commands and supported targets, see [README.md](README.md).

## Text-first cards

**Decision:** CardDeck presents fullscreen, text-based cards rather than a
desktop. The current cards are a terminal running tmux and a system monitor.

**Reason:** The card and its text interaction are the product. Window
management, terminals, and graphics infrastructure support that experience;
they are not substitutes for it. Graphical launchers or browser cards are not
the intended interface.

## Card management and identification

**Decision:** The current configuration uses Sway and Foot to host cards. F8
and F9 switch cards, and Alt+Tab and Alt+Shift+Tab provide alternate bindings.
Sway temporarily disables fullscreen, changes focus, and re-enables it.

**Reason:** Sway can manage terminal cards consistently, while disabling
fullscreen during the focus change allows switching away from a fullscreen
card. Foot windows are made fullscreen by the Sway configuration.

**Decision:** A temporary Sway OSD shows the focused window's workspace-local
index and title for two seconds. `carddeck-osd` listens for Sway focus events,
uses `jq` to inspect the tree, and controls a transparent `swaybar`; a second
script supplies its status text.

**Reason:** Fullscreen cards otherwise provide little indication of which
card is active. The short-lived label identifies it without permanently
occupying card space. This implementation depends on Sway rather than on any
individual card.

## Monitor card

**Decision:** `card-monitor` is a C terminal program built and installed by a
Buildroot package. It shows the board or CPU model and online CPU count, reads
Linux `/proc` for uptime, load, CPU, and memory, and updates values in place
instead of repeatedly clearing the screen.

**Reason:** Buildroot can cross-compile and install the program for different
targets, while in-place updates avoid the flicker caused by full redraws.
CPU usage is calculated from changes in aggregate CPU times. Memory used
percentage is based on `MemTotal - MemAvailable`; the card also shows
`MemFree`, total, and available memory, since free and available are different.

The monitor's button or `b` key opens a fullscreen btop card. A serialized
Sway lookup focuses an existing btop card rather than creating a duplicate.

## Terminal fonts

**Decision:** Foot uses Terminus at its native 16-pixel size, with scalable
Noto Sans Mono and GNU Unifont as fallbacks. The OSD also uses Noto Sans Mono.
Fontconfig selectively permits the two bitmap families.

**Reason:** Terminus is designed for terminal reading; Unifont provides
16-pixel CJK glyphs and broad Basic Multilingual Plane coverage that Terminus
lacks. Noto Sans Mono adds broad Latin coverage in a compact scalable font.
Glyph coverage does not provide an input method, and the included Unifont does
not supply every regional CJK variant.

## Input methods

**Decision:** The x86-64 target uses Fcitx 5 with Rime and a simplified Chinese
pinyin schema. Fcitx has both its Wayland and X11 frontends enabled, and Sway
has XWayland enabled. Its small candidate popup supports text entry without
replacing the fullscreen cards. The Rime image includes scalable Unifont for
the popup because Pango cannot render the bitmap fallback.

**Reason:** Foot uses Wayland text input while X11 support keeps the input
method usable with X11 applications and potential future X11 sessions. Rime's
per-user data is writable and must be preserved separately from image rebuilds.
XIM input works under XWayland. A standalone Xvfb test opened an XIM context,
but complete native X11 text entry still requires testing. GTK and Qt input
modules are not included.

## Buildroot integration and hardware

**Decision:** CardDeck is a Buildroot external tree, with upstream Buildroot
pinned as a submodule. CardDeck's packages, configuration, and board-specific
additions live outside the submodule.

**Reason:** This reuses Buildroot's toolchain and package framework without
requiring changes to upstream sources. Pinning the submodule makes the
Buildroot version explicit.

**Decision:** Each target has its own defconfig and output directory. Shared
configuration lives in `board/carddeck/overlay/`; a target overlay follows it
so that board-specific files can override shared ones. Existing Buildroot
board support can be reused, with additional support under
`board/carddeck/<target>/`.

**Reason:** Hardware differs in boot, storage, display, input, and firmware,
while cards and common configuration should be reusable. Separate outputs
prevent targets from overwriting one another. Additional boards need their own
configuration and hardware validation.

**Decision:** Board-specific changes to Buildroot package source, including
window managers and display servers, are maintained as patches under the
target's `patches/<package>/` directory and selected through
`BR2_GLOBAL_PATCH_DIR`, preserving any existing patch directories.

**Reason:** Buildroot applies these changes reproducibly during the package
build without modifying the upstream submodule or transient build sources.
Generally useful fixes should be proposed upstream.

**Decision:** Build parallelism is not capped in the defconfig; Buildroot's
default applies unless configured by the builder. Target-specific startup and
launch scripts contain assumptions about the console, display, and hardware.

**Reason:** Builders can choose parallelism suited to their resources. Automatic
parallelism has previously exhausted memory, so lower it if needed.
Hardware-specific startup and display choices should not be assumed to work on
every board.

## Startup and locale

**Decision:** The current configuration uses root autologin on tty1 and starts
Sway from a target-specific profile script. The shared locale script selects
`en_US.UTF-8` and sorts before the Sway startup script.

**Reason:** This starts the card interface directly in the current target
environment. Setting the locale first ensures Sway and its cards inherit it.
Root autologin and tty1 startup are current deployment assumptions, not a
security model or requirements for other hardware.

## Image and data safety

**Decision:** A generated root filesystem image can also be a writable guest
disk. Rebuilds must use a separate output or image directory from any running
VM, and guest data must be preserved before regenerating an image.

**Reason:** Buildroot recreates the filesystem image, so rebuilding an active
disk can corrupt or erase guest data. Check each target's launcher or flashing
procedure before rebuilding or writing an image.

**Decision:** The QEMU target keeps `/root`, `/home`, and `/var/lib` on a
separate data disk, initialized once and mounted before services start. The
launcher creates a disk only when explicitly requested and only if it does not
exist. A missing or unmountable disk is a failure rather than a silent fallback
to the system image.

**Reason:** Per-user settings, learned words, and service state survive
replacement of the root image without hiding updated system files. This is not
a blanket overlay: `/etc` and application data written outside these locations
need explicit upgrade handling. Other targets need their own storage layout.

## Browser capability for AI agents

**Decision:** CardDeck includes a browser capability for a future AI agent to
read web pages. The current configuration includes Cog and WPE WebKit, but
starts no browser card and does not yet provide agent integration.

**Reason:** Web access can extend an AI agent's capabilities. The browser is
supporting infrastructure, not a replacement for CardDeck's text-based cards.
