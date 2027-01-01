# CardDeck

**A text-first, persistent-card Linux interface — built to keep terminal workflows focused and turn aging hardware back into fast, usable machines.**

CardDeck replaces overlapping desktop windows with **fullscreen, lifecycle-managed TUI cards** built on a minimal Buildroot Linux system. It runs identically across modern **Wayland** (`Sway` + `Foot`) and legacy **X11** (`ratpoison` + `xterm`), with zero background polling, reboot-surviving workspaces, and built-in self-service hooks for AI agents.

See [DESIGN.md](DESIGN.md) for detailed architectural decisions and trade-offs.

---

## Screenshots

Captured live at native `1024×600` on a **2009 Lemote YeeLoong 8089** (single-core 800 MHz MIPS64 Loongson-2F, 1 GiB RAM, 4 MiB SM712 GPU, Linux `6.18.66` LTS, X.Org 2D EXA, RTL8187B Wi-Fi):

| `CardDeck-Launcher` (live WiFi widget, auto-learned shortcuts & Open Cards) | `carddeck-wifi` (full-screen RF diagnostics, nearby APs & live charts) |
| --- | --- |
| ![CardDeck-Launcher on Lemote YeeLoong 8089](docs/images/launcher.png) | ![CardDeck WiFi Monitor card on Lemote YeeLoong 8089](docs/images/wifi-monitor.png) |

| `carddeck info`, 2-second OSD, and pixel-bitmap CJK (`Terminus` + `GNU Unifont`) | `btop` card (~166 MiB total RAM used across X.Org, Fcitx 5 + Rime, and 5 cards) |
| --- | --- |
| ![CardDeck CLI and multilingual bitmap rendering](docs/images/multilingual.png) | ![btop running inside a CardDeck card on YeeLoong 8089](docs/images/btop.png) |

---

## What CardDeck Does

- **Fullscreen persistent cards:** Every workspace is a single-focus terminal card managed by `card-launcher`. Switch with `F9`/`F8`, `Alt+Tab`/`Alt+Shift+Tab`, or click / press `1–9` from `CardDeck-Launcher`.
- **True reboot continuity:** Open cards, their exact order, live working directories (`cwd`), and per-card exported environment variables (encrypted on disk) are saved under `/var/lib/carddeck/` and restored automatically after reboot.
- **Smart TUI auto-resume & history hints:** Long-running interactive TUIs (PTY non-canonical mode, ≥ 15 s dwell) auto-resume after reboot with their exact `argv`, `cwd`, and environment. Shorter TUIs and CLI commands show a top-of-screen notice and are queued in bash history (`Up + Enter` to rerun).
- **Crash retention:** If a TUI crashes or exits non-zero, its card stays open with full error output (`Enter` restarts in place, `Alt+Q` closes).
- **Two-tier WiFi — everyday simplicity & technician diagnostics:** Built strictly on mainline Linux APIs (`wpa_supplicant` control socket, `nl80211`/`iw`, `sysfs`, `rfkill`, `getifaddrs`):
  - **Inline launcher widget & ephemeral pop-up (`[w] WiFi`):** Live signal bars, SSID, and IPv4/IPv6 on `CardDeck-Launcher` (zero polling when hidden) with an on-demand pop-up to scan, connect, add, edit, switch, or forget saved profiles (`/var/lib/carddeck/wpa_supplicant.conf`, `0600`).
  - **Long-lived WiFi monitor card (`[m] Monitor` / `carddeck-wifi`):** Full-screen responsive troubleshooting card with side-by-side framed panes (`Link & Radio PHY` from 802.11a/b/g through Wi-Fi 7 EHT/MLO up to 320 MHz; `Signal Quality, Error Statistics & Nearby APs` with co-channel count and `[s]` rescan) plus full-width multi-row throughput and auto-scaled signal history charts that keep sampling in the background even while hidden.
- **Self-adapting launcher (no eternal built-ins):** CardDeck has strictly two kinds of **Card Definitions** under `Launch`:
  - **User-defined (`~/.config/carddeck/cards.d/*.card`):** Created by the user or an AI agent (`carddeck defs define ...`); stay until removed.
  - **Auto-learned (`/var/lib/carddeck/shortcuts/<hash>/`):** Frequently used TUIs (≥ 2 qualifying runs) automatically appear as shortcuts with their saved `cwd`, `argv`, and encrypted environment, and fade out after 30 idle days. Fresh installs pre-learn `Shell` and `btop` once under the exact same lifecycle.
- **Agent-ready by design:** Ships `/usr/bin/carddeck` (`info`, `cards`, `defs`, `shortcuts`, `wifi`, `im`, `reload`, `docs` — with `--json` output) and a vendor-neutral system skill at `/usr/share/carddeck/skill/SKILL.md` (linked at `~/.agents/skills/carddeck`) so any AI agent running on the machine can inspect the system, analyze usage data, and define cards or customize user dotfiles safely.
- **Crisp multilingual text & Chinese input:** Native 16-pixel bitmap **Terminus** + **GNU Unifont** (with **Noto Sans Mono** fallback) and **Fcitx 5 + Rime** (`pinyin_simp`, toggled via `Ctrl+Space` or `Ctrl+Shift`) work out of the box.

## Why It Is Needed

Modern desktops and browser/Electron-heavy environments assume multi-core CPUs, gigabytes of RAM, and 3D GPUs — consigning 5-to-15-year-old laptops, netbooks, and SBCs to e-waste long before their keyboards, screens, or storage wear out. Meanwhile, raw Linux TTYs and hand-rolled tiling WMs lose context on every reboot and require endless dotfile maintenance.

With today's terminal-native tools and AI coding agents, a lightweight persistent TUI OS is not a downgrade — it is a calmer, faster computing environment.

**Proof of hardware revitalization:** CardDeck is not built only for Loongson hardware; the **2009 Lemote YeeLoong 8089** (single-core 800 MHz MIPS64 Loongson-2F, 1 GiB RAM, 4 MiB Silicon Motion SM712 2D GPU) is included as a real-world stress test showing how far old hardware can go. On that 17-year-old netbook, CardDeck boots Linux `6.18` LTS + X.Org 2D EXA + Fcitx 5 + Rime + persistent bash cards from a **71 MiB compressed rootfs** at **0.8% idle CPU** and **0 background wakeups** — using the exact same architecture that runs on modern **x86-64 Wayland**. Bringing modern Linux `6.18` and QEMU `11.0.0` cleanly onto this hardware also uncovered and fixed five real upstream Loongson-2F bugs, tracked in [docs/upstream-loongson2f-bugs.md](docs/upstream-loongson2f-bugs.md).

## How It Is Achieved

- **Minimal C11 lifecycle core (`package/card-launcher/`):** Two small, dependency-free C11 binaries — `card-launcher` (parent process of every managed card terminal) and `card-run` (per-card supervisor). Both are purely event-driven (`SIGCHLD`/`SIGUSR1`/`SIGUSR2` self-pipes + DECSET 1004 terminal focus pause) with zero background polling, atomic `tmp` + `fsync` + `rename` persistence, and built-in RFC 8439 ChaCha20 + HMAC-SHA256 encryption (`0600` `.key`) for per-card environments.
- **Display-stack abstraction (`/usr/bin/carddeck-wm`):** A thin POSIX shell adapter decouples card management from the window manager — `Sway` + `Foot` + `carddeck-osd` on Wayland, `ratpoison` + `xterm` on X11. Unmanaged windows opened directly by CLI tools or agents stay distinct from managed cards.
- **Three-layer Buildroot external tree:** `Buildroot 2026.11` is pinned as a Git submodule (`buildroot/`), and overlays compose cleanly as:
  1. `board/carddeck/overlay/` — Shared base (`carddeck` CLI, `card-env.bash`, locale, Fontconfig pixel-font rules, Fcitx 5 + Rime defaults, agent skill docs).
  2. `board/carddeck/wayland/overlay/` **or** `board/carddeck/x11/overlay/` — Display stack and `/usr/bin/carddeck-wm` adapter.
  3. `board/carddeck/<target>/overlay/` — Board-specific kernel fragments, GPU config, init/boot scripts, and patches.

*(Note: the Wayland `x86-64` image also bundles `Cog` + `WPE WebKit` for future headless/agent web access; cards themselves remain text-based.)*

---

## Hardware & Emulator Targets

| Target | Display stack | Defconfig | Role |
| --- | --- | --- | --- |
| x86-64 QEMU | Wayland (`Sway` + `Foot`) | `carddeck_x86_64_defconfig` | Reference modern Wayland target |
| Lemote YeeLoong 8089 (Loongson-2F) | X11 2D EXA (`Xorg` + `siliconmotion` + `ratpoison` + `xterm`) | `carddeck_yeeloong_8089_defconfig` | Legacy hardware revitalization proof (zero Mesa/Rust/systemd) |
| Loongson-2F QEMU (Malta) | X11 (`Xorg` + `modesetting` + `ratpoison` + `xterm`) | `carddeck_qemu_loongson2f_defconfig` | Offline MIPS64el / Loongson-2F dev & test runner |

## Runtime CLI & Customization (Human & Agent Reference)

Every image installs `/usr/bin/carddeck` and `/usr/share/carddeck/skill/SKILL.md` (symlinked at `~/.agents/skills/carddeck`):

| Task | Command / Path |
| --- | --- |
| Inspect stack, arch, cards, IME, override paths | `carddeck info` or `carddeck info --json` |
| List / open managed cards | `carddeck cards list` / `carddeck cards open --title Name -- <cmd>` |
| List / define / remove user Card Definitions | `carddeck defs list [--json]` / `carddeck defs define <id> --name <n> -- <cmd>` / `carddeck defs remove <id>` |
| Inspect / promote / forget learned shortcuts | `carddeck shortcuts list [--json]` / `carddeck shortcuts promote <id>` / `carddeck shortcuts forget <id>` |
| Inspect / configure WiFi or open RF monitor | `carddeck wifi status [--json]` / `carddeck wifi connect <ssid> [psk]` / `carddeck wifi monitor` |
| Check / toggle Fcitx 5 + Rime IME | `carddeck im status` / `carddeck im toggle` (hotkeys: `Ctrl+Space`, `Ctrl+Shift`; `Shift` toggles Chinese/ASCII) |
| Reload terminal resources or Fontconfig | `carddeck reload terminal` / `carddeck reload fonts` |
| Safe user config overrides | `~/.bashrc`, `~/.config/carddeck/cards.d/*.card`, `~/.Xresources` (X11), `~/.config/sway/local.conf` (Wayland), `~/.local/share/fcitx5/rime/` |

---

## Prerequisites & Build Environment

CardDeck builds with **Buildroot `2026.11`** (pinned in the `buildroot/` submodule). Buildroot requires a **Linux** host or Linux VM on a case-sensitive filesystem (`ext4`) — on macOS, build inside a Linux VM (e.g., Lima) with the Buildroot output directory `O=` on the VM's native `ext4` disk rather than a host mount.

Install standard Buildroot host tools (Debian/Ubuntu):

```sh
sudo apt-get update && sudo apt-get install -y \
  build-essential bc bison flex cpio unzip rsync zstd file wget perl gawk \
  patch diffutils python3 libssl-dev libelf-dev jq e2fsprogs
```

Initialize the pinned Buildroot submodule once after cloning:

```sh
git submodule update --init
```

All upstream sources are SHA-256 verified against each package's `.hash` file (`BR2_DOWNLOAD_FORCE_CHECK_HASHES=y`). Share `BR2_DL_DIR` and enable `BR2_CCACHE=y` across targets for fast incremental rebuilds:

```sh
make -C buildroot O="$OUT" BR2_EXTERNAL="$PWD" BR2_DL_DIR="$HOME/br2-dl" BR2_CCACHE=y
```

### Host-Side Tests & Defconfig Validation

See [TESTING.md](TESTING.md) for the full regression test plan, including
agent-orchestrated CLI, Wi-Fi, screenshot-verified graphical, physical-hardware,
and upstream bug-fix guard cases.

Run all host unit tests (requires Linux `/proc` for `card-launcher` / `card-run` tests):

```sh
python3 -m unittest discover -s package/card-launcher/tests -v
python3 -m unittest discover -s board/carddeck/qemu-x86_64/tests -v
python3 -m unittest discover -s board/carddeck/qemu-loongson2f/tests -v
```

Validate all defconfigs resolve cleanly with zero legacy symbols:

```sh
make -C buildroot O="/tmp/check-x86"  BR2_EXTERNAL="$PWD" carddeck_x86_64_defconfig
make -C buildroot O="/tmp/check-yl"   BR2_EXTERNAL="$PWD" carddeck_yeeloong_8089_defconfig
make -C buildroot O="/tmp/check-q2f"  BR2_EXTERNAL="$PWD" carddeck_qemu_loongson2f_defconfig
```

---

## Building & Running on QEMU (x86-64, Wayland)

Use a separate Buildroot output directory per target. Never rebuild a root filesystem image while a guest or device is using it.

```sh
make -C buildroot O="$PWD/output/qemu-x86_64" BR2_EXTERNAL="$PWD" carddeck_x86_64_defconfig
make -C buildroot O="$PWD/output/qemu-x86_64"
```

Generated images appear in `output/qemu-x86_64/images/` (`bzImage` and `rootfs.ext2`). On first launch, create the 1 GiB persistent ext4 data disk (`data/qemu-x86_64.ext4`, labeled `carddeck-data`, mounted for `/root`, `/home`, and `/var/lib`):

```sh
CARDDECK_CREATE_DATA_DISK=1 \
CARDDECK_IMAGE_DIR="$PWD/output/qemu-x86_64/images" \
  board/carddeck/qemu-x86_64/run-qemu.sh
```

Subsequent boots reuse the existing data disk automatically (preserving cards, learned shortcuts, encrypted env, and Rime dictionaries across rootfs rebuilds):

```sh
CARDDECK_IMAGE_DIR="$PWD/output/qemu-x86_64/images" \
  board/carddeck/qemu-x86_64/run-qemu.sh
```

Set `CARDDECK_DATA_DISK` to use another data disk path (must be `ext4` with label `carddeck-data`). `run-qemu.sh` requires host `blkid` (and `mke2fs` + `truncate` for initial creation) and defaults to `QEMU=$PWD/host-qemu/usr/bin/qemu-system-x86_64` (override with `QEMU=qemu-system-x86_64`).

## Building & Installing on Lemote YeeLoong 8089 (Loongson-2F, X11 2D EXA)

```sh
make -C buildroot O="$PWD/output/yeeloong-8089" BR2_EXTERNAL="$PWD" carddeck_yeeloong_8089_defconfig
make -C buildroot O="$PWD/output/yeeloong-8089"
```

Cross-compiles a MIPS64el N64 hard-float image with `-march=loongson2f -mtune=loongson2f -Wa,-mfix-loongson2f-nop` (zero Mesa, zero Rust, zero systemd), Linux `6.18.66` LTS (`lemote2f_defconfig` + `linux-yeeloong.fragment`), producing under `output/yeeloong-8089/images/`:
- `vmlinuz` / `vmlinux` — PMON-bootable kernel ELFs
- `rootfs.tar.gz` — complete root filesystem archive
- `boot.cfg.example` — dual-boot PMON menu template
- `SHA256SUMS` — image checksums

### Fresh Installation (PMON Dual-Boot)

Before flashing, back up `/boot/boot.cfg` and any existing OS partitions. Install CardDeck onto a dedicated `ext3` rootfs partition (e.g., `/dev/sda2`, preserving the factory OS partition and `/dev/sda3` swap):

1. Format and extract the rootfs partition (confirm the partition number first):
   ```sh
   mkfs.ext3 -L br-yeeloong /dev/sda2
   mkdir -p /mnt/carddeck && mount /dev/sda2 /mnt/carddeck
   tar --numeric-owner -xzpf rootfs.tar.gz -C /mnt/carddeck
   umount /mnt/carddeck
   ```
2. Copy the kernel to `/dev/sda1` (`wd0a`, `ext2` `/boot`):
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
4. Reboot and select the CardDeck entry in PMON. Default SSH login is `root` / `yeeloong` (change password or install SSH keys after first boot). On boot, `S42carddeck` starts X.Org (SM712 2D EXA), session `dbus-daemon` (`/run/user/0/bus`), `fcitx5` (Rime `pinyin_simp`), `ratpoison`, and `CardDeck-Launcher` (seeding `CardDeck-Shell` and pre-learned `Shell`/`btop` shortcuts on first boot).

### Incremental Rebuild & Live Smoke Checks on YeeLoong

Rebuild a single package and refresh `rootfs.tar.gz`:

```sh
make -C "$OUT" card-launcher-rebuild rootfs-tar
```

Runtime smoke checks on YeeLoong:
- Cards & WM: `LC_ALL=C DISPLAY=:0 ratpoison -c "windows %n%s %t"`
- 2D EXA health: `grep -c SMI_GEReset /tmp/Xorg.0.0.log` (expect `0`)
- Fcitx 5 + Rime: `carddeck im status` (`keyboard-us` / `rime`)
- Multilingual pixel fonts: `cat /etc/motd` and `fc-match -v "Unifont:pixelsize=16"`

## Building & Running Loongson-2F QEMU (Offline MIPS64el Development)

When physical YeeLoong hardware is offline, `carddeck_qemu_loongson2f_defconfig` builds a patched host QEMU `11.0.0` (`qemu-system-mips64el` with Loongson-2F `.g` integer ops, fixed signed `mod.g`, and private 3-operand FMA) plus a 64-bit 16 KiB-page Malta Linux `6.18.66` kernel and graphical CardDeck X11 `rootfs.ext2` with the exact same `-march=loongson2f` userspace ABI/ISA:

```sh
make -C buildroot O="$PWD/output/qemu-loongson2f" BR2_EXTERNAL="$PWD" carddeck_qemu_loongson2f_defconfig
make -C buildroot O="$PWD/output/qemu-loongson2f"
```

Patches under `board/carddeck/qemu-loongson2f/patches/` (`qemu/` and `linux/`) are applied automatically via `BR2_GLOBAL_PATCH_DIR`.

Launch graphical CardDeck (`1024x600` Bochs display, VNC `:1` / port `5901`, password `yeeloong`, SSH `localhost:2222`, password `yeeloong`; persistent 1 GiB `data/qemu-loongson2f.ext4` mounted at `/persist` by `S00carddeck-data`):

```sh
# First launch (creates data/qemu-loongson2f.ext4 once)
CARDDECK_CREATE_DATA_DISK=1 \
CARDDECK_LOONGSON2F_OUT="$PWD/output/qemu-loongson2f" \
  board/carddeck/qemu-loongson2f/run-qemu.sh

# Subsequent launches
CARDDECK_LOONGSON2F_OUT="$PWD/output/qemu-loongson2f" \
  board/carddeck/qemu-loongson2f/run-qemu.sh
```

Run `board/carddeck/qemu-loongson2f/tests/test_loongson2f_isa.c` inside the guest to verify positive (`.g` arithmetic + 3-operand FMA) and negative (`SIGILL` on MIPS64r2 / MIPS-IV / Loongson-3 LEXT) CPU behavior.

## Adding a Hardware Target

1. Identify the exact board and boot medium. Start from an upstream Buildroot defconfig if one exists, and check the board's kernel, device tree, firmware, and bootloader requirements.
2. Create `configs/carddeck_<target>_defconfig` and place board files in `board/carddeck/<target>/`. Keep all patches, fragments, overlays, and image scripts inside this external tree rather than modifying the `buildroot/` submodule. Pin sources and verify hashes/licenses.
3. Enable the CardDeck packages and set `BR2_ROOTFS_OVERLAY` to:
   - `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/overlay`
   - `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/wayland/overlay` or `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/x11/overlay`
   - `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/<target>/overlay`
4. Configure and build in a dedicated output directory. Keep cards text-based and preserve card switching (`F8`/`F9`, `Alt+Tab`/`Alt+Shift+Tab`) and the 2-second OSD.
5. Back up device data before flashing, then boot-test on the actual hardware: verify display, input, card switching, OSD, launcher, networking, power/idle behavior, and persistence.
