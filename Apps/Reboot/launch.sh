#!/bin/sh

if [[ $EUID -ne 0 ]]; then
   exit 1
fi

Shutdown_Screen="/mnt/SDCARD/trimui/res/crossmix-os/reboot.png"
Shutdown_Text=" "

/mnt/SDCARD/System/usr/trimui/scripts/infoscreen.sh -i "$Shutdown_Screen" -m "$Shutdown_Text" -fs 100

sync
# Short Vibration
echo -n 1 >/sys/class/gpio/gpio227/value
sleep 0.1
echo -n 0 >/sys/class/gpio/gpio227/value
sleep 0.3

/mnt/SDCARD/System/bin/shutdown -r
