# CardDeck

CardDeck is a text-oriented interface made of fullscreen cards, built using
Buildroot, Wayland and Sway.
Buildroot is pinned as a Git submodule; generated images and downloads are
not committed.

See [DESIGN.md](DESIGN.md) for the design decisions and their reasons.

The current image includes a browser for future AI-agent access to web pages;
agent integration is not yet implemented. Cards remain text-based.

On the monitor card, click **Open btop** or press `b` to open the btop card.
Using the button again switches to the existing card instead of opening another.

## Terminal fonts

The current target uses Terminus at its native 16-pixel bitmap size, with
scalable Noto Sans Mono as a fallback for additional Latin characters and GNU
Unifont as a bitmap fallback for Chinese, Japanese, Korean, and other text.
For example, `cat /etc/motd` displays a multilingual welcome.
The Rime image also includes Unifont's scalable version for the candidate
popup, which cannot use the bitmap font.

Unifont's included bitmap covers the Basic Multilingual Plane; it does not
provide every supplementary character or locale-specific CJK glyph variant.
Font coverage alone does not provide an input method for these languages.

## Chinese input

The x86-64 image includes Fcitx 5 with Rime's simplified Chinese pinyin
schema. Press Ctrl+Space to switch between the US keyboard and Rime. Rime may
take some time to deploy its dictionary on first use; Shift switches its
Chinese and ASCII modes.

Rime stores learned words and its deployed data under
`/root/.local/share/fcitx5/rime` on the persistent data disk. Fcitx is built
with both Wayland and X11 support. XIM input has been
tested under XWayland. A standalone Xvfb test also opened an XIM context with
Fcitx, but complete text entry in a native X11 session has not yet been
tested. The GTK and Qt input modules are not included.

## Hardware targets

| Target | Defconfig | Status |
| --- | --- | --- |
| x86-64 QEMU | `carddeck_x86_64_defconfig` | Supported |

`board/carddeck/overlay` contains shared CardDeck configuration.
Target-specific files belong under `board/carddeck/<target>/`.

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
3. Enable the CardDeck packages and configure `BR2_ROOTFS_OVERLAY` with
   `$(BR2_EXTERNAL_CARDDECK_PATH)/board/carddeck/overlay` first, followed by
   the target overlay. Use `$(BR2_EXTERNAL_CARDDECK_PATH)` for paths into
   this tree. The shared configuration currently assumes root autologin on
   tty1, Sway, Foot, tmux, and F8/F9 keys; review and override assumptions
   that do not fit the target.
4. Configure and build using a separate Buildroot output directory. Review
   kernel and graphics support, display orientation, keyboard mappings, session
   startup, bootloader, firmware, storage layout, and networking. Keep cards
   text-based and preserve card switching and the OSD.
5. Before flashing, back up device data and confirm the boot medium and
   destination. Boot-test the image on the actual device: check the display,
   input, card switching, OSD, monitor, networking, sound, power, and battery
   reporting where applicable. A successful build alone does not establish
   hardware support.

Use a separate Buildroot output directory per target. Never rebuild a filesystem
image while a guest or device is using it.

For example, after replacing `<target>` with the new target name:

```sh
make -C buildroot O="$PWD/output/<target>" BR2_EXTERNAL="$PWD" carddeck_<target>_defconfig
make -C buildroot O="$PWD/output/<target>"
```

## Building for QEMU

Initialize the submodule and build from the project root:

```sh
git submodule update --init
make -C buildroot O="$PWD/output" BR2_EXTERNAL="$PWD" carddeck_x86_64_defconfig
make -C buildroot O="$PWD/output"
```

This target reuses Buildroot's `board/qemu` kernel configuration, patches, and
image scripts. Buildroot defaults to automatic package build parallelism;
adjust it for the available memory if needed.

The monitor's source is in `package/card-monitor/src`. After editing it, rebuild
the package and regenerate the image:

```sh
make -C buildroot O="$PWD/output" card-monitor-reconfigure
make -C buildroot O="$PWD/output"
```

Run the monitor's host-side tests with
`python3 -m unittest discover -s package/card-monitor/tests`.

Rebuilding the filesystem image recreates `output/images/rootfs.ext2`; shut
down QEMU before doing so and back up any data stored outside the persistent
locations described below. Run the image with
`board/carddeck/qemu-x86_64/run-qemu.sh`. The launcher uses KVM and defaults to
the QEMU binary and modules under `host-qemu/`, which are not included in the
repository. It requests a 1024×768 display and disables QEMU's zoom-to-fit;
host display scaling can still affect physical pixel mapping. To run an image
from a different directory without changing the default disk:

```sh
CARDDECK_IMAGE_DIR="$PWD/output/<target>/images" board/carddeck/qemu-x86_64/run-qemu.sh
```

### Persistent data

On first use, set `CARDDECK_CREATE_DATA_DISK=1` when launching QEMU to create
a separate 1 GiB ext4 data disk at `data/qemu-x86_64.ext4`. Later boots and
image upgrades reuse it; a missing disk is not silently recreated.

```sh
CARDDECK_CREATE_DATA_DISK=1 board/carddeck/qemu-x86_64/run-qemu.sh
```

Set `CARDDECK_DATA_DISK` to use a different file; an existing disk must have
the ext4 label `carddeck-data`. The launcher requires host `blkid`, and disk
creation also requires `mke2fs` and `truncate`. It never formats an existing
file. Shut down the guest before copying or backing up its data disk.

The disk holds `/root`, `/home`, and `/var/lib`, including normal per-user
settings and application service data. These directories are initialized from
the system image once; upgrades do not automatically add new image defaults
to an existing data disk, so packages must handle their own initialization
or migration. Files written elsewhere, including changes under
`/etc`, remain on the replaceable root disk and are not preserved by upgrades;
applications using other paths need explicit persistent storage. The data disk
is required at boot: a mount failure must not silently use temporary storage.
