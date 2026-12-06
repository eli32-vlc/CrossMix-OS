#!/bin/sh
if [ -n "$2" ]; then
    return
fi

rom_path_after_roms=${ROM_REAL_PATH#*/Roms/}
case "$rom_path_after_roms" in
*/*/*)
    ROM_DIRECTORY=${ROM_REAL_PATH%/*}
    first_subdir=${rom_path_after_roms%%/*}
    SPOOFING_DIRECTORY="/tmp/folderspoof/$ROM_FILENAME_NOEXT/$first_subdir"

    echo "Subdirectory from $first_subdir detected !"

    mkdir -p "$SPOOFING_DIRECTORY"
    mount -o bind "$ROM_DIRECTORY" "$SPOOFING_DIRECTORY"

    "$0" "$SPOOFING_DIRECTORY/$ROM_FILENAME" "alreadydone"
    launcher_status=$?
    if umount "$SPOOFING_DIRECTORY"; then
        rmdir "$SPOOFING_DIRECTORY" "/tmp/folderspoof/$ROM_FILENAME_NOEXT"
    fi
    exit $launcher_status
    ;;
esac
