#!/usr/bin/env bash
# Copy a boot.img to the logged-in board at 1.5 Mbaud, install it on the
# card's FAT partition and reboot into it.
# usage: install-kernel.sh boot.img   (PORT=/dev/ttyACM0)
set -e
export PORT=${PORT:-/dev/ttyACM0}
T=$(dirname "$0")
python3 "$T/serial-push.py" "$1" /tmp/boot.img || true
sleep 2; "$T/serial-sh.sh" "" 2 >/dev/null
"$T/serial-sh.sh" "md5sum /tmp/boot.img && mkdir -p /mnt/b && mount -t vfat /dev/mmcblk0p1 /mnt/b && cp /tmp/boot.img /mnt/b/boot.img && sync && md5sum /mnt/b/boot.img && umount /mnt/b && echo INSTALL_OK" 25 | grep -a "boot.img\|INSTALL_OK"
md5sum "$1"
"$T/serial-sh.sh" reboot 45 | grep -a "login:"
