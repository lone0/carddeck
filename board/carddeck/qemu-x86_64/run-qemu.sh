#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
QEMU=${QEMU:-"$ROOT/host-qemu/usr/bin/qemu-system-x86_64"}
IMAGE="$ROOT/output/images"
export QEMU_MODULE_DIR="$ROOT/host-qemu/usr/lib/x86_64-linux-gnu/qemu"

exec "$QEMU" \
  -M pc \
  -accel kvm \
  -cpu host \
  -smp 4 \
  -m 2048 \
  -kernel "$IMAGE/bzImage" \
  -drive "file=$IMAGE/rootfs.ext2,if=virtio,format=raw" \
  -append "root=/dev/vda rw console=tty1 console=ttyS0" \
  -device virtio-gpu-gl \
  -display gtk,gl=on \
  -usb -device usb-tablet \
  -nic user,model=virtio \
  "$@"
