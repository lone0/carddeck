#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
OUT=${CARDDECK_LOONGSON2F_OUT:-"$ROOT/output/qemu-loongson2f"}
QEMU=${QEMU:-"$OUT/host/bin/qemu-system-mips64el"}
IMAGE=${CARDDECK_IMAGE_DIR:-"$OUT/images"}
DATA=${CARDDECK_DATA_DISK:-"$ROOT/data/qemu-loongson2f.ext4"}
SSH_PORT=${CARDDECK_SSH_PORT:-2222}
VNC_DISPLAY=${CARDDECK_VNC_DISPLAY:-:1}
VNC_PASSWORD=${CARDDECK_VNC_PASSWORD:-yeeloong}
VGA_MODE=${CARDDECK_VGA:-bochs}

if [ ! -x "$QEMU" ]; then
    echo "Patched Loongson-2F QEMU not found: $QEMU" >&2
    echo "Build carddeck_qemu_loongson2f_defconfig first or set QEMU=/path/to/qemu-system-mips64el" >&2
    exit 1
fi
if [ ! -f "$IMAGE/vmlinux" ] || [ ! -f "$IMAGE/rootfs.ext2" ]; then
    echo "Guest images not found under $IMAGE (need vmlinux and rootfs.ext2)" >&2
    exit 1
fi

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

case "$VGA_MODE" in
    cirrus)
        VGA_ARGS="-vga cirrus"
        VIDEO_APPEND="video=cirrusfb:1024x768-16@60"
        ;;
    bochs)
        VGA_ARGS="-vga none -device bochs-display,xres=1024,yres=600"
        VIDEO_APPEND=""
        ;;
    *)
        echo "Unsupported CARDDECK_VGA=$VGA_MODE (use bochs or cirrus)" >&2
        exit 1
        ;;
esac

if [ -n "${CARDDECK_DISPLAY:-}" ]; then
    DISPLAY_ARGS="-display $CARDDECK_DISPLAY"
elif [ "$VNC_PASSWORD" = "none" ]; then
    DISPLAY_ARGS="-vnc 0.0.0.0${VNC_DISPLAY}"
else
    DISPLAY_ARGS="-object secret,id=vncpass,data=${VNC_PASSWORD} -vnc 0.0.0.0${VNC_DISPLAY},password-secret=vncpass"
fi

SNAPSHOT_ARGS=""
if [ "${CARDDECK_SNAPSHOT:-0}" = "1" ]; then
    SNAPSHOT_ARGS="-snapshot"
fi

# shellcheck disable=SC2086
exec "$QEMU" \
    -M malta \
    -cpu Loongson-2F \
    -m 1024 \
    -kernel "$IMAGE/vmlinux" \
    -drive "file=$IMAGE/rootfs.ext2,if=ide,index=0,format=raw" \
    -drive "file=$DATA,if=ide,index=1,format=raw" \
    -append "root=/dev/sda rw rootwait console=tty1 console=ttyS0,115200 $VIDEO_APPEND" \
    $VGA_ARGS \
    $DISPLAY_ARGS \
    $SNAPSHOT_ARGS \
    -device pci-ohci \
    -device usb-tablet \
    -netdev "user,id=net0,hostfwd=tcp::${SSH_PORT}-:22" \
    -device "pcnet,netdev=net0" \
    -serial mon:stdio \
    "$@"
