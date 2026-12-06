#!/bin/sh

source /mnt/SDCARD/System/etc/ex_config

[ -d ~/.config/ ] || mkdir -p ~/.config/

# The firmware's udev rules never run input_id, so libinput (Weston ports) sees no input devices.
mkdir -p /tmp/run/udev/rules.d
echo 'SUBSYSTEM=="input", ENV{ID_INPUT}=="", IMPORT{builtin}="input_id"' >/tmp/run/udev/rules.d/60-input-id.rules
udevadm control --reload-rules
udevadm trigger --subsystem-match=input --action=change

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
