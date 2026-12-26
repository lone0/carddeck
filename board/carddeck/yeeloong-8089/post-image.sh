#!/usr/bin/env bash
set -euo pipefail

BINARIES_DIR="$1"
LINUX_DIR="$(ls -d "${BUILD_DIR}"/linux-* 2>/dev/null | grep -v linux-headers | head -n1 || true)"

if [ -n "${LINUX_DIR}" ] && [ -f "${LINUX_DIR}/Makefile" ]; then
    echo ">>> Building compressed PMON-bootable vmlinuz ELF..."
    CROSS_PREFIX="${HOST_DIR}/bin/mips64el-buildroot-linux-gnu-"
    make -C "${LINUX_DIR}" -j"$(nproc)" ARCH=mips CROSS_COMPILE="${CROSS_PREFIX}" vmlinuz
    if [ -f "${LINUX_DIR}/vmlinuz" ]; then
        cp -f "${LINUX_DIR}/vmlinuz" "${BINARIES_DIR}/vmlinuz"
    fi
    if [ -f "${BINARIES_DIR}/vmlinux" ]; then
        "${CROSS_PREFIX}strip" --strip-debug -o "${BINARIES_DIR}/vmlinux.stripped" "${BINARIES_DIR}/vmlinux"
    fi
fi

# Generate example dual-boot PMON boot.cfg snippet (non-destructive reference)
cat > "${BINARIES_DIR}/boot.cfg.yeeloong-dualboot.example" << "PMONEOF"
timeout 5
default 0
showmenu 1

title Cocreate Linux Desktop for Loongson (Original Debian 5.0)
	kernel /dev/fs/ext2@wd0e/boot/vmlinux
	args console=tty no_auto_cmd quiet root=/dev/hda5 machtype=yeeloong video=smifb:1024x600-16@60

title Buildroot Linux 6.18 LTS (Loongson-2F /dev/sda2)
	kernel /dev/fs/ext2@wd0a/vmlinuz-6.18-yeeloong
	args console=tty1 root=/dev/sda2 rootwait rw machtype=yeeloong video=smifb:1024x600-16@60
PMONEOF
