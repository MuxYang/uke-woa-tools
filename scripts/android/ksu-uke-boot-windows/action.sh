#!/system/bin/sh
# SPDX-License-Identifier: MIT
# KernelSU / Magisk Manager Action button: one-tap reboot into Windows 11 (Slot B).
MODDIR="${0%/*}"
exec /system/bin/sh "$MODDIR/uke-boot-windows.sh"
