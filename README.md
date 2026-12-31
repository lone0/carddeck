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
`card-launcher` (e.g., the factory `CardDeck-Shell` bash card, `[ Open btop ]` /
`b`, and `Alt+Enter` shell cards). `CardDeck-Launcher` shows a live **Open
Cards** list — click any card name or press `1–9` to jump directly to it. Open
cards, their order, their working directories, and their exported environment
variables (encrypted) are persisted under `/var/lib/carddeck/` and automatically
restored in the background after reboot (keeping `CardDeck-Launcher` focused).
If a TUI app crashes or fails to start, its card stays open with error output
until you press `Enter` to restart or `Alt+Q` to close it. Windows opened
directly by third-party CLI commands or AI agents are unmanaged windows, not
cards.

### Runtime self-service CLI & agent skill

Every CardDeck image ships `/usr/bin/carddeck` (`carddeck info [--json]`,
`carddeck cards`, `carddeck im`, `carddeck reload`, `carddeck docs`) and a
concise system skill at `/usr/share/carddeck/skill/SKILL.md` (linked at
`~/.agents/skills/carddeck`) so users and any AI agent they run on the machine
can inspect the active stack and customize `~/.bashrc`, `~/.Xresources`, or
`~/.config/sway/local.conf` without editing system defaults.

## Terminal fonts

Both Wayland (`foot`) and X11 (`xterm`) targets use **Terminus** at its native
16-pixel bitmap size, with scalable **Noto Sans Mono** as a fallback for
additional Latin characters and **GNU Unifont** as a 16-pixel bitmap fallback
for Chinese, Japanese, Korean, and other BMP text. Run `cat /etc/motd` to test
multilingual rendering.

Unifont's included bitmap covers the Basic Multilingual Plane; it does not
provide every supplementary character or locale-specific CJK glyph variant.
When Rime is enabled, scalable `unifont.otf` is also installed for the Pango
candidate popup.

## Chinese input (Fcitx 5 + Rime)

Both Wayland (`qemu-x86_64`) and X11 (`yeeloong-8089`) images include **Fcitx 5**
with **Rime**'s simplified Chinese pinyin schema (`pinyin_simp`), started
automatically with the display session. Press `Ctrl+Space` to toggle between the
US keyboard and Rime, and `Shift` to switch between Chinese and ASCII mode
within Rime. Rime deploys its dictionary on first use and stores learned words
under `/root/.local/share/fcitx5/rime`. GTK and Qt input modules are not
included.

## Hardware targets

| Target | Display stack | Defconfig | Status |
| --- | --- | --- | --- |
| x86-64 QEMU | Wayland (`Sway` + `Foot`) | `carddeck_x86_64_defconfig` | Supported |
| Lemote YeeLoong 8089 (Loongson-2F) | X11 2D EXA (`Xorg` + `siliconmotion` + `ratpoison` + `xterm`) | `carddeck_yeeloong_8089_defconfig` | Supported |
| Loongson-2F QEMU (Malta, offline dev runner) | X11 (`Xorg` + `modesetting`/`fbdev` + `ratpoison` + `xterm`) | `carddeck_qemu_loongson2f_defconfig` | Supported |

## Overlay layering

Overlays are split into three layers, listed in order in `BR2_ROOTFS_OVERLAY`:

1. `board/carddeck/overlay/` — Shared CardDeck configuration (`etc/locale.conf`, `etc/profile.d/00-locale.sh`, base `etc/tmux.conf`, `etc/motd`, `etc/fonts/conf.d/`, `etc/xdg/fcitx5/profile`).
2. `board/carddeck/wayland/overlay/` **or** `board/carddeck/x11/overlay/` — Display-stack configuration (`Sway`/`Foot`/`carddeck-osd`/`carddeck-wm` vs `ratpoison`/`xterm`/`carddeck-wm`/`libinput`/`xclip` hooks/`S42carddeck`/`.ebrc`).
3. `board/carddeck/<target>/overlay/` — Board-specific files (`fstab`, display driver config, session autostart, bootloader scripts, patches).

## Prerequisites & build environment

CardDeck is built with **Buildroot `2026.11`** (pinned in the `buildroot/`
submodule). Buildroot requires a **Linux** host or Linux VM on a case-sensitive
filesystem (ext4) — on macOS, run builds inside a Linux VM (e.g., Lima) with the
output directory `O=` on the VM's native ext4 disk rather than a host mount.

Install standard Buildroot host tools (Debian/Ubuntu example):

```sh
sudo apt-get update && sudo apt-get install -y \
  build-essential bc bison flex cpio unzip rsync zstd file wget perl gawk \
  patch diffutils python3 libssl-dev libelf-dev jq e2fsprogs
```

Initialize the pinned Buildroot submodule once after cloning:

```sh
git submodule update --init
```

All upstream sources (kernel, fonts, Fcitx 5, Rime, etc.) are downloaded during
the build and SHA-256 verified against each package's `.hash` file
(`BR2_DOWNLOAD_FORCE_CHECK_HASHES=y`). To speed up incremental and multi-target
builds, pass a shared `BR2_DL_DIR` and enable ccache (`BR2_CCACHE=y`):

```sh
make -C buildroot O="$OUT" BR2_EXTERNAL="$PWD" BR2_DL_DIR="$HOME/br2-dl" BR2_CCACHE=y
```

### Host-side tests & defconfig validation

See [TESTING.md](TESTING.md) for the full regression plan, including guest,
upgrade, graphical, and hardware cases.

Run all host unit tests (requires Linux `/proc` for `card-launcher` tests):

```sh
python3 -m unittest discover -s package/card-launcher/tests -v
python3 -m unittest discover -s board/carddeck/qemu-x86_64/tests -v
```

Validate defconfigs resolve cleanly with zero legacy symbols:

```sh
make -C buildroot O="/tmp/check-x86"  BR2_EXTERNAL="$PWD" carddeck_x86_64_defconfig
make -C buildroot O="/tmp/check-yl"   BR2_EXTERNAL="$PWD" carddeck_yeeloong_8089_defconfig
make -C buildroot O="/tmp/check-q2f"  BR2_EXTERNAL="$PWD" carddeck_qemu_loongson2f_defconfig
```

## Building & running on QEMU (x86-64, Wayland)

Use a separate Buildroot output directory per target. Never rebuild a filesystem
image while a guest or device is using it.

```sh
make -C buildroot O="$PWD/output/qemu-x86_64" BR2_EXTERNAL="$PWD" carddeck_x86_64_defconfig
make -C buildroot O="$PWD/output/qemu-x86_64"
```

Generated images appear in `output/qemu-x86_64/images/` (`bzImage` and
`rootfs.ext2`). Rebuilding recreates `rootfs.ext2`; shut down QEMU first and
back up any data stored outside the persistent data disk.

On first launch, create the 1 GiB persistent ext4 data disk
(`data/qemu-x86_64.ext4`, labeled `carddeck-data`, mounted for `/root`,
`/home`, and `/var/lib`):

```sh
CARDDECK_CREATE_DATA_DISK=1 \
CARDDECK_IMAGE_DIR="$PWD/output/qemu-x86_64/images" \
  board/carddeck/qemu-x86_64/run-qemu.sh
```

Subsequent boots reuse the existing disk automatically:

```sh
CARDDECK_IMAGE_DIR="$PWD/output/qemu-x86_64/images" \
  board/carddeck/qemu-x86_64/run-qemu.sh
```

Set `CARDDECK_DATA_DISK` to use a different data disk path (must be ext4 with
label `carddeck-data`). `run-qemu.sh` requires host `blkid` (and `mke2fs` +
`truncate` for initial creation) and defaults to `QEMU=$PWD/host-qemu/usr/bin/qemu-system-x86_64`
(override with `QEMU=qemu-system-x86_64`).

## Building & installing on Lemote YeeLoong 8089 (Loongson-2F, X11 2D EXA)

```sh
make -C buildroot O="$PWD/output/yeeloong-8089" BR2_EXTERNAL="$PWD" carddeck_yeeloong_8089_defconfig
make -C buildroot O="$PWD/output/yeeloong-8089"
```

This cross-compiles a MIPS64el N64 hard-float image with
`-march=loongson2f -mtune=loongson2f -Wa,-mfix-loongson2f-nop` (zero Mesa, zero
Rust, zero systemd), Linux `6.18.66` LTS (`lemote2f_defconfig` +
`linux-yeeloong.fragment`), and produces under `output/yeeloong-8089/images/`:
- `vmlinuz` / `vmlinux` — PMON-bootable kernel ELFs
- `rootfs.tar.gz` — complete root filesystem archive
- `boot.cfg.example` — dual-boot PMON menu template
- `SHA256SUMS` — image checksums

### Fresh installation on YeeLoong 8089 (PMON dual-boot)

Before flashing, back up `/boot/boot.cfg` and any existing OS partitions.
Install CardDeck onto a dedicated ext3 rootfs partition (e.g. `/dev/sda2`,
preserving the factory OS partition and `/dev/sda3` swap):

1. Format the dedicated rootfs partition (confirm the partition number first!):
   ```sh
   mkfs.ext3 -L br-yeeloong /dev/sda2
   mkdir -p /mnt/carddeck && mount /dev/sda2 /mnt/carddeck
   tar --numeric-owner -xzpf rootfs.tar.gz -C /mnt/carddeck
   umount /mnt/carddeck
   ```
2. Copy the kernel to `/dev/sda1` (`wd0a`, ext2 `/boot`):
   ```sh
   cp /boot/boot.cfg /boot/boot.cfg.bak
   cp vmlinuz /boot/vmlinuz-6.18-yeeloong
   ```
3. Add a PMON entry in `/boot/boot.cfg` (see `boot.cfg.example`):
   ```text
   title CardDeck X11 (Linux 6.18 LTS)
       kernel /dev/fs/ext2@wd0/vmlinuz-6.18-yeeloong
       args console=tty1 root=/dev/sda2 rootwait rw
   ```
4. Reboot and select the CardDeck entry in PMON. Default SSH login is
   `root` / `yeeloong` (change the password or install SSH keys after first
   boot). On boot, `S42carddeck` starts X.Org (SM712 2D EXA), session
   `dbus-daemon` (`/run/user/0/bus`), `fcitx5` (Rime `pinyin_simp`),
   `ratpoison`, and `CardDeck-Launcher` (which seeds `CardDeck-TUI` on first
   boot).

### Incremental package rebuild & update on YeeLoong

To rebuild a single package and refresh `rootfs.tar.gz` without a full rebuild:

```sh
make -C "$OUT" card-launcher-rebuild rootfs-tar
```

To hot-update a running YeeLoong over SSH (preserving `/var/lib/carddeck` and
`/root/.local/share/fcitx5/rime`), sync updated files from `$OUT/target/` (e.g.
with `rsync -rlptD --no-owner --no-group`) and restart the CardDeck session:

```sh
/etc/init.d/S42carddeck restart
```

### Runtime smoke checks on YeeLoong

- Cards & WM: `LC_ALL=C DISPLAY=:0 ratpoison -c "windows %n%s %t"`
- 2D EXA health: `grep -c SMI_GEReset /var/log/Xorg.0.0.log` (expect `0`)
- Fcitx 5 + Rime: `DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/0/bus fcitx5-remote -n` (`keyboard-us` / `rime`; toggle with `Ctrl+Space`)
- Multilingual fonts: `cat /etc/motd`

## Building & running Loongson-2F QEMU (offline YeeLoong development)

When physical Lemote YeeLoong 8089 hardware is offline, `carddeck_qemu_loongson2f_defconfig`
builds both a patched host QEMU `11.0.0` (`qemu-system-mips64el` with Loongson-2F
`.g` integer ops, fixed signed `mod.g`, and private 3-operand FMA) and a
single-CPU 64-bit 16 KiB-page Malta Linux `6.18.66` kernel + graphical CardDeck
X11 `rootfs.ext2` with the exact same `-march=loongson2f` userspace ABI/ISA:

```sh
make -C buildroot O="$PWD/output/qemu-loongson2f" BR2_EXTERNAL="$PWD" carddeck_qemu_loongson2f_defconfig
make -C buildroot O="$PWD/output/qemu-loongson2f"
```

Patches live in `board/carddeck/qemu-loongson2f/patches/` (`qemu/` for
`host-qemu`, `linux/` for the Malta kernel) and are applied automatically via
`BR2_GLOBAL_PATCH_DIR`.

Launch graphical CardDeck (`1024x600` Bochs display + VNC `:1` / port `5901`,
password `yeeloong`, SSH on `localhost:2222`, password `yeeloong`; set
`CARDDECK_VGA=cirrus` for Cirrus VGA, `CARDDECK_DISPLAY=gtk` on desktop Linux,
or `CARDDECK_SNAPSHOT=1` for disposable runs). Like `qemu-x86_64`, persistent
cards (`/var/lib/carddeck`), Rime user dictionaries, and `~/.bashrc` live on a
separate 1 GiB ext4 data disk (`data/qemu-loongson2f.ext4`, mounted by
`S00carddeck-data` at `/persist`) so rebuilding `rootfs.ext2` preserves all
user cards and settings:

```sh
# First launch (creates data/qemu-loongson2f.ext4 once)
CARDDECK_CREATE_DATA_DISK=1 \
CARDDECK_LOONGSON2F_OUT="$PWD/output/qemu-loongson2f" \
  board/carddeck/qemu-loongson2f/run-qemu.sh

# Subsequent launches (reuses existing data disk across rootfs rebuilds)
CARDDECK_LOONGSON2F_OUT="$PWD/output/qemu-loongson2f" \
  board/carddeck/qemu-loongson2f/run-qemu.sh
```

On macOS with Lima, open `vnc://127.0.0.1:5901` in Screen Sharing (password
`yeeloong`) for graphics and `ssh -p 2222 root@127.0.0.1` for shell access. Run
`board/carddeck/qemu-loongson2f/tests/test_loongson2f_isa.c` inside the guest to
verify positive (`.g` arithmetic + 3-operand FMA) and negative (`SIGILL` on
MIPS64r2 / MIPS-IV / Loongson-3 LEXT) CPU behavior.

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
   input, card switching, OSD, launcher, networking, sound, power, and battery
   reporting where applicable. A successful build alone does not establish
   hardware support.
