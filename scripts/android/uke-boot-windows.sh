#!/system/bin/sh
# SPDX-License-Identifier: MIT
# One-click switch from rooted Android (Slot A) to Windows 11 WoA (Slot B) on Xiaomi Pad 7 (uke).
set -e

BOOT_B="/dev/block/by-name/boot_b"
if [ ! -e "$BOOT_B" ]; then
    echo "ERROR: $BOOT_B not found"
    exit 1
fi

# Verify boot_b starts with ANDROID! magic and holds a small UEFI payload (< 16 MB kernel),
# refusing to switch if boot_b still holds an uninitialized or 35 MB Android kernel.
MAGIC=$(dd if="$BOOT_B" bs=8 count=1 2>/dev/null)
if [ "$MAGIC" != "ANDROID!" ]; then
    echo "ERROR: boot_b does not contain a valid ANDROID! boot image"
    exit 1
fi

KSIZE=$(dd if="$BOOT_B" bs=1 skip=8 count=4 2>/dev/null | od -An -tu4 | tr -d ' ')
if [ -z "$KSIZE" ] || [ "$KSIZE" -le 0 ] || [ "$KSIZE" -ge 16777216 ]; then
    echo "ERROR: boot_b kernel_size=$KSIZE does not look like Mu-Silicium UEFI (<16MB); aborting!"
    exit 1
fi

echo "Verified boot_b UEFI payload (kernel_size=${KSIZE} B). Switching active slot to B (1)..."
SWITCHED=0
if service check android.hardware.boot.IBootControl/default 2>/dev/null | grep -q "found"; then
    # AIDL android.hardware.boot.IBootControl transaction 9 = setActiveBootSlot(int slot)
    if service call android.hardware.boot.IBootControl/default 9 i32 1 | grep -q "00000000"; then
        SWITCHED=1
    fi
fi
if [ "$SWITCHED" -eq 0 ]; then
    if command -v qbootctl >/dev/null 2>&1; then
        qbootctl -s b
        SWITCHED=1
    elif command -v bootctl >/dev/null 2>&1; then
        bootctl set-active-boot-slot 1
        SWITCHED=1
    fi
fi

if [ "$SWITCHED" -eq 0 ]; then
    echo "ERROR: Failed to switch active slot via IBootControl/qbootctl/bootctl"
    exit 1
fi

echo "Slot B active. Rebooting into Windows 11..."
sync
svc power reboot || reboot
