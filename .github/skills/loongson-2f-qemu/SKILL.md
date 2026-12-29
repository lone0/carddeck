---
name: loongson-2f-qemu
description: Build and run the graphical Loongson-2F QEMU (Malta + patched QEMU 11.0.0) target for CardDeck development when physical Lemote YeeLoong 8089 hardware is offline.
---

# Loongson-2F QEMU runner

CardDeck includes a reproducible, in-repo graphical Loongson-2F QEMU target
(`configs/carddeck_qemu_loongson2f_defconfig`) that runs the exact same
MIPS64el N64 `-march=loongson2f` X11 CardDeck userspace (`Xorg` + `fbdev` +
`ratpoison` + `xterm` + `card-launcher` + `btop` + `fcitx5` + `rime` +
`edbrowse`) as the Lemote YeeLoong 8089 when physical hardware is offline.

Do not conflate QEMU Malta verification with real YeeLoong 8089 hardware
support (which uses SM712 2D EXA, RTL8187B Wi-Fi, PMON, and YeeLoong EC/battery
hardware); always verify hardware-specific changes on the real device too.

## In-repo components

- Defconfig: `configs/carddeck_qemu_loongson2f_defconfig`
- Patches (applied via `BR2_GLOBAL_PATCH_DIR`):
  - `board/carddeck/qemu-loongson2f/patches/qemu/0001-target-mips-loongson2f-arithmetic-and-fma.patch`
    — enables Loongson-2F `.g` integer arithmetic (`decode_loong_ext`) and
    private 3-operand FMA (`madd`/`msub`/`nmadd`/`nmsub` for `.s`/`.d`/`.ps` in
    `SPECIAL2`) for `INSN_LOONGSON2F` without enabling MIPS-IV or Loongson-3
    `ASE_LEXT`.
  - `board/carddeck/qemu-loongson2f/patches/linux/0001-mips-malta-allow-cpu-loongson2f.patch`
    — selects `SYS_HAS_CPU_LOONGSON2F` on `CONFIG_MIPS_MALTA`.
- Kernel fragment: `board/carddeck/qemu-loongson2f/linux-qemu-loongson2f.fragment`
  (single-CPU, 64-bit MIPS-III, 16 KiB pages, `CONFIG_CPU_LOONGSON2F_WORKAROUNDS=y`,
  `CONFIG_DRM_BOCHS=y` + `CONFIG_DRM_FBDEV_EMULATION=y` + `CONFIG_FB_CIRRUS=y`,
  `CONFIG_FRAMEBUFFER_CONSOLE=y`).
- Overlay & scripts: `board/carddeck/qemu-loongson2f/{overlay,post-build.sh,run-qemu.sh}`
- ISA test: `board/carddeck/qemu-loongson2f/tests/test_loongson2f_isa.c`
  (verifies all 12 `.g` integer ops and 8 3-operand FMA ops pass, while
  MIPS64r2 `seb`, MIPS-IV 4-operand `madd.d`, and Loongson-3 `gsldxc1` trap
  with `SIGILL`).

## Build & run

Use a separate Buildroot output directory on a case-sensitive Linux filesystem
(never overwrite a disk used by a running guest):

```sh
make -C buildroot O="$OUT" BR2_EXTERNAL="$PWD" carddeck_qemu_loongson2f_defconfig
make -C buildroot O="$OUT"
```

When modifying a patch under `board/carddeck/qemu-loongson2f/patches/qemu/`
(note: directory name is `qemu/`, not `host-qemu/`) or `patches/linux/`, run
`host-qemu-dirclean` / `linux-dirclean` before rebuilding so patches reapply
cleanly.

Launch graphical CardDeck (`bochs` 1024×600 by default, or `CARDDECK_VGA=cirrus`
for 1024×768×16; VNC on `:1` / port `5901` with password `yeeloong` by default,
or `CARDDECK_DISPLAY=gtk` on desktop Linux; SSH forwarded on `localhost:2222`;
set `CARDDECK_SNAPSHOT=1` for disposable runs). Persistent cards (`/var/lib/carddeck`),
Rime data, and `/root` live on a separate ext4 data disk (`data/qemu-loongson2f.ext4`,
mounted by `S00carddeck-data`) so rebuilding `rootfs.ext2` never overwrites user cards:

```sh
CARDDECK_CREATE_DATA_DISK=1 CARDDECK_LOONGSON2F_OUT="$OUT" \
  board/carddeck/qemu-loongson2f/run-qemu.sh
```

On macOS with Lima, connect Screen Sharing to `vnc://127.0.0.1:5901` (password
`yeeloong`) and SSH via `ssh -p 2222 root@127.0.0.1` (password `yeeloong`).
