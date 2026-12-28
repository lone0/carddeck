# CardDeck

CardDeck is a text-oriented interface made of fullscreen cards, built using
Buildroot with either a **Wayland** (`Sway` + `Foot`) or **X11** (`ratpoison` +
`xterm`) display stack depending on hardware capabilities.
Buildroot is pinned as a Git submodule; generated images and downloads are
not committed.

See [DESIGN.md](DESIGN.md) for the design decisions and their reasons.

The Wayland image includes a browser (`Cog` + `WPE WebKit`) for future AI-agent
access to web pages; agent integration is not yet implemented. Cards remain
text-based.

### Persistent cards

A **card** is a TUI app inside a fullscreen terminal launched and managed by
`card-launcher` (e.g., the factory `CardDeck-TUI` `tmux` card, `[ Open btop ]` /
`b`, and `Alt+Enter` shell cards). Open cards, their order, and their working
directories are persisted under `/var/lib/carddeck/` and automatically restored
in the background after reboot (keeping `CardDeck-Launcher` focused). If a TUI
app crashes or fails to start, its card stays open with error output until you
press `Enter` to restart or `Alt+Q` to close it. Windows opened directly by
third-party CLI commands or AI agents are unmanaged windows, not cards.

## Terminal fonts

Both Wayland (`foot`) and X11 (`xterm`) targets use **Terminus** at its native
16-pixel bitmap size, with scalable **Noto Sans Mono** as a fallback for
additional Latin characters and **GNU Unifont** as a 16-pixel bitmap fallback
for Chinese, Japanese, Korean, and other BMP text. Run `cat /etc/motd` to test
multilingual rendering.

Unifont's included bitmap covers the Basic Multilingual Plane; it does not
provide every supplementary character or locale-specific CJK glyph variant.
Font coverage alone does not provide an input method for these languages.

## Hardware targets

| Target | Display stack | Defconfig | Status |
| --- | --- | --- | --- |
| x86-64 QEMU | Wayland (`Sway` + `Foot`) | `carddeck_x86_64_defconfig` | Supported |
| Lemote YeeLoong 8089 (Loongson-2F) | X11 2D EXA (`Xorg` + `siliconmotion` + `ratpoison` + `xterm`) | `carddeck_yeeloong_8089_defconfig` | Supported |

## Overlay layering

Overlays are split into three layers, listed in order in `BR2_ROOTFS_OVERLAY`:

1. `board/carddeck/overlay/` — Shared CardDeck configuration (locale, base `tmux.conf`).
2. `board/carddeck/wayland/overlay/` **or** `board/carddeck/x11/overlay/` — Display-stack configuration (`Sway`/`Foot`/`carddeck-osd` vs `ratpoison`/`xterm`/`libinput`/`xclip` hooks/`S42carddeck`).
3. `board/carddeck/<target>/overlay/` — Board-specific files (`fstab`, display driver config, session autostart, bootloader scripts, patches).

## Adding a hardware target

1. Identify the exact board and its boot medium. Start with a compatible
   Buildroot board configuration if one exists, and consult the hardware
   vendor's kernel, device-tree, firmware, and boot documentation.
2. Create `configs/carddeck_<target>_defconfig` and place any additional board
   files in `board/carddeck/<target>/`. Reuse upstream Buildroot support where
   appropriate; put additional kernel configuration, patches, device trees,
   firmware configuration, overlays, and image scripts in this external tree
   rather than modifying the submodule. Pin compatible sources and verify
   source hashes and licensing.
3. Enable the CardDeck packages and configure `BR2_ROOTFS_OVERLAY` with:
   - `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/overlay`
   - `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/wayland/overlay` or `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/x11/overlay`
   - `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/<target>/overlay`
   Use `$(BR2_EXTERNAL_CARDDECK_PATH)` for paths into this tree.
4. Configure and build using a separate Buildroot output directory. Review
   kernel and graphics support, display orientation, keyboard mappings, session
   startup, bootloader, firmware, storage layout, and networking. Keep cards
   text-based and preserve card switching (`F8`/`F9`, `Alt+Tab`/`Alt+Shift+Tab`)
   and the 2-second OSD.
5. Before flashing, back up device data and confirm the boot medium and
   destination. Boot-test the image on the actual device: check the display,
   input, card switching, OSD, monitor, networking, sound, power, and battery
   reporting where applicable. A successful build alone does not establish
   hardware support.

Use a separate Buildroot output directory per target. Never rebuild a filesystem
image while a guest or device is using it.

```sh
make -C buildroot O="$PWD/output/<target>" BR2_EXTERNAL="$PWD" carddeck_<target>_defconfig
make -C buildroot O="$PWD/output/<target>"
```

## Building for QEMU (x86-64, Wayland)

Initialize the submodule and build from the project root:

```sh
git submodule update --init
make -C buildroot O="$PWD/output/qemu-x86_64" BR2_EXTERNAL="$PWD" carddeck_x86_64_defconfig
make -C buildroot O="$PWD/output/qemu-x86_64"
```

Run the launcher and container host-side tests with:

```sh
python3 -m unittest discover -s package/card-launcher/tests
```

Rebuilding the filesystem image recreates `output/images/rootfs.ext2`; save
guest data and shut down QEMU before doing so. Run the image with
`board/carddeck/qemu-x86_64/run-qemu.sh`.

## Building for Lemote YeeLoong 8089 (Loongson-2F, X11 2D EXA)

```sh
make -C buildroot O="$PWD/output/yeeloong-8089" BR2_EXTERNAL="$PWD" carddeck_yeeloong_8089_defconfig
make -C buildroot O="$PWD/output/yeeloong-8089"
```

This builds a MIPS64el N64 hard-float image compiled with
`-march=loongson2f -mtune=loongson2f -Wa,-mfix-loongson2f-nop`, Linux 6.18 LTS
(`lemote2f_defconfig` + `linux-yeeloong.fragment`), PMON-bootable `vmlinuz` and
`vmlinux` ELFs, `rootfs.tar.gz`, and a dual-boot `boot.cfg` example under
`output/yeeloong-8089/images/`.
