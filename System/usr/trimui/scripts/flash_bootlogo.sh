#!/bin/sh
# Writes the Sleek boot logo (black) to the firmware boot partition.
export LD_LIBRARY_PATH="/mnt/SDCARD/System/lib:/usr/trimui/lib:$LD_LIBRARY_PATH"
DIR=/mnt/SDCARD/System/usr/trimui/res/bootlogo
PART=/dev/mmcblk0p1
MNT=/mnt/emmcblk0p1
mkdir -p /mnt/SDCARD/System/logs
exec >>/mnt/SDCARD/System/logs/bootlogo.log 2>&1
date +'== %Y-%m-%d %H:%M:%S =='

read -r dev </etc/trimui_device.txt
res=1024x768
if [ "$dev" = tsp ]; then
    res=1280x720
    rev=$(grep DISTRIB_DESCRIPTION /etc/openwrt_release | cut -d . -f 3)
    # Hotfix 9 firmware has too little room on the boot partition.
    if [ "$rev" -gt 20240413 ] && [ "$rev" -lt 20250505 ]; then
        echo "firmware $rev: skipped"
        exit 0
    fi
fi
src="$DIR/sleek-$res.bmp"
[ "$(/mnt/SDCARD/System/bin/gm identify -format %m "$src")" = BMP ] || { echo "$src is not a BMP"; exit 1; }

mkdir -p $MNT
mount $PART $MNT || { echo "mount failed"; exit 1; }
cp "$src" $MNT/bootlogo.bmp
sync
rc=0
if cmp -s "$src" $MNT/bootlogo.bmp; then
    echo "flashed $src"
else
    echo "verify failed, restoring the default logo"
    rm -f $MNT/bootlogo.bmp
    [ -f "$DIR/default-$res.bmp" ] && cp "$DIR/default-$res.bmp" $MNT/bootlogo.bmp
    sync
    rc=1
fi
umount $MNT
rmdir $MNT
exit $rc
