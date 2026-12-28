#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
QEMU=${QEMU:-"$ROOT/host-qemu/usr/bin/qemu-system-x86_64"}
IMAGE=${CARDDECK_IMAGE_DIR:-"$ROOT/output/images"}
DATA=${CARDDECK_DATA_DISK:-"$ROOT/data/qemu-x86_64.ext4"}
export QEMU_MODULE_DIR="$ROOT/host-qemu/usr/lib/x86_64-linux-gnu/qemu"

case "$DATA" in
  *,*) echo "Data disk path must not contain a comma" >&2; exit 1 ;;
esac
if [ ! -e "$DATA" ]; then
  if [ "${CARDDECK_CREATE_DATA_DISK:-0}" != 1 ]; then
    echo "Data disk not found: $DATA" >&2
    echo "Set CARDDECK_CREATE_DATA_DISK=1 to create a new disk." >&2
    exit 1
  fi
  mkdir -p "$(dirname -- "$DATA")"
  temp=$(mktemp "$DATA.XXXXXXXX")
  trap 'rm -f -- "$temp"' EXIT HUP INT TERM
  truncate -s 1G "$temp"
  mke2fs -q -t ext4 -F -L carddeck-data "$temp"
  if ! ln "$temp" "$DATA"; then
    test -f "$DATA" || exit 1
  fi
  rm -f -- "$temp"
  trap - EXIT HUP INT TERM
fi
test -f "$DATA" || { echo "Data disk is not a regular file: $DATA" >&2; exit 1; }
if [ "$DATA" -ef "$IMAGE/rootfs.ext2" ]; then
  echo "Data disk must not be the root filesystem image" >&2
  exit 1
fi
if [ "$(blkid -p -s TYPE -o value "$DATA" || :)" != ext4 ] ||
   [ "$(blkid -p -s LABEL -o value "$DATA" || :)" != carddeck-data ]; then
  echo "Data disk must be ext4 with label carddeck-data: $DATA" >&2
  exit 1
fi

exec "$QEMU" \
  -M pc \
  -accel kvm \
  -cpu host \
  -smp 4 \
  -m 2048 \
  -kernel "$IMAGE/bzImage" \
  -drive "file=$IMAGE/rootfs.ext2,if=virtio,format=raw" \
  -drive "file=$DATA,if=none,id=carddeck-data,format=raw" \
  -device ide-hd,drive=carddeck-data,serial=carddeck-data \
  -append "root=/dev/vda rw console=tty1 console=ttyS0" \
  -vga none \
  -device VGA,xres=1024,yres=768 \
  -device virtio-gpu-gl,xres=1024,yres=768 \
  -display gtk,gl=on,zoom-to-fit=off \
  -usb -device usb-tablet \
  -nic user,model=virtio \
  "$@"
