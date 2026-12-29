#!/usr/bin/env bash
set -euo pipefail

TARGET_DIR="$1"

# Allow root password login over SSH for development & automated QEMU tests
SSHD_CFG="${TARGET_DIR}/etc/ssh/sshd_config"
if [ -f "${SSHD_CFG}" ]; then
    sed -i -E "s/^#?PermitRootLogin.*/PermitRootLogin yes/" "${SSHD_CFG}"
    grep -q "^PermitRootLogin" "${SSHD_CFG}" || echo "PermitRootLogin yes" >> "${SSHD_CFG}"
fi

# Add virtual console getty on tty1 alongside ttyS0 serial console
INITTAB="${TARGET_DIR}/etc/inittab"
if [ -f "${INITTAB}" ] && ! grep -q "^tty1::" "${INITTAB}"; then
    echo "tty1::respawn:/sbin/getty -L tty1 0 linux" >> "${INITTAB}"
fi
