#!/usr/bin/env bash
set -euo pipefail

TARGET_DIR="$1"

# Allow root password login over SSH for initial deployment (user should change password / install keys)
SSHD_CFG="${TARGET_DIR}/etc/ssh/sshd_config"
if [ -f "${SSHD_CFG}" ]; then
    sed -i -E "s/^#?PermitRootLogin.*/PermitRootLogin yes/" "${SSHD_CFG}"
    grep -q "^PermitRootLogin" "${SSHD_CFG}" || echo "PermitRootLogin yes" >> "${SSHD_CFG}"
fi

# Add a second virtual console on tty2
INITTAB="${TARGET_DIR}/etc/inittab"
if [ -f "${INITTAB}" ] && ! grep -q "^tty2::" "${INITTAB}"; then
    echo "tty2::respawn:/sbin/getty -L tty2 0 vt100" >> "${INITTAB}"
fi
