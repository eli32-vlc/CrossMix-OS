#!/bin/sh

source /mnt/SDCARD/System/etc/ex_config

[ -d ~/.config/ ] || mkdir -p ~/.config/

# The firmware's udev rules never run input_id, so libinput (Weston ports) sees no input devices.
mkdir -p /tmp/run/udev/rules.d
echo 'SUBSYSTEM=="input", ENV{ID_INPUT}=="", IMPORT{builtin}="input_id"' >/tmp/run/udev/rules.d/60-input-id.rules
udevadm control --reload-rules
udevadm trigger --subsystem-match=input --action=change

# PortMaster scripts need GNU bash; the firmware links /bin/bash to busybox ash.
cmp -s /mnt/SDCARD/System/lib/libtinfo.so.6 /usr/lib/libtinfo.so.6 || cp /mnt/SDCARD/System/lib/libtinfo.so.6 /usr/lib/libtinfo.so.6
if ! cmp -s /mnt/SDCARD/System/bin/bash /usr/bin/bash; then
    cp /mnt/SDCARD/System/bin/bash /usr/bin/bash.new && chmod 755 /usr/bin/bash.new && mv /usr/bin/bash.new /usr/bin/bash || rm -f /usr/bin/bash.new
fi
if [ "$(readlink /bin/bash)" != /usr/bin/bash ] && /usr/bin/bash -c 'a=(x y); [ "${a[1]}" = y ]'; then
    ln -sf /usr/bin/bash /bin/bash
fi

/mnt/SDCARD/System/bin/ex_update.sh

if [[ "$NETWORK_SSH" == "Y" ]]; then
    mkdir -p /etc/dropbear

    # Currently broken
    nice -2 dropbear -R
fi

if [[ "$NETWORK_SFTPGO" == "Y" ]]; then
    mkdir -p /opt/sftpgo

    nice -2 /mnt/SDCARD/System/sftpgo/sftpgo serve -c /mnt/SDCARD/System/sftpgo/ --log-level error --log-file-path="" > /dev/null &
fi
