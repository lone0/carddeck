---
name: loongson-2f-qemu
description: Build or use an external graphical QEMU runner for Loongson 2F when developing or testing a CardDeck target.
---

# Loongson 2F QEMU runner

QEMU is an external runner, not a CardDeck component. The existing experiment
boots a reference Buildroot guest, not CardDeck; do not infer CardDeck or real
hardware support from it. Keep runner builds and guest disks isolated from
CardDeck source, generated images, and running guests.

## Reference materials

On the original host, the detailed guide is
`/mnt/storage/loongson-zero/loongson2f/AGENTS-2F-QEMU.md`; the exported
patches and their README are under
`/mnt/storage/loongson-zero/loongson2f/export/`. These are host-local paths,
not repository dependencies. The previously tested graphical runner is at
`output/qemu-loongson2f/run-qemu.sh` on that host; its snapshot-mode disk
discards guest changes on exit.

## CPU and kernel

- Loongson 2F implements MIPS III plus specific extensions, not general
  MIPS64r1 or MIPS IV. Use hard-float code compiled for `-march=loongson2f`.
- The reference uses QEMU 11.0.0 with the exported 2F CPU patch, and
  `-M malta -cpu Loongson-2F`. The patch adds missing `.g` arithmetic and
  private three-operand FMA decoding. Do not enable all of MIPS IV or
  Loongson 3's LEXT for 2F.
- Linux 6.18.7 needs the exported Malta patch to permit
  `CONFIG_CPU_LOONGSON2F`; a configuration fragment alone cannot enable
  the hidden dependency. Use a single-CPU kernel, verify 64-bit MIPS III
  output and the 16 KiB page configuration.
- When using Buildroot's global patch directory, host QEMU patches belong
  under `qemu/`, not `host-qemu/`. After changing a patch, rebuild the
  affected package from a clean source extraction.

## Graphics and verification

The tested runner used an SDL host display, Cirrus VGA, a guest kernel with
`CONFIG_FB_CIRRUS=y` and `CONFIG_FRAMEBUFFER_CONSOLE=y`, and a getty on
`tty1`. The reference serial-only kernel detected `/dev/fb0` but did not
initialize a visible display until a mode was set. Do not mistake a
framebuffer console for a working Wayland/Sway CardDeck session.

Use an isolated disk copy or QEMU snapshot mode for disposable tests. Check
that the guest reaches login, `/proc/cpuinfo` reports Loongson 2 and
`mips1 mips2 mips3`, the framebuffer displays output, and keyboard input
works. For CPU model changes, also run the positive and negative instruction
tests described in the reference guide. Preserve the existing guest and data
when rebuilding or testing.
