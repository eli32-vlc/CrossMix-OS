#!/bin/sh
# Menu + Start: close the game or app in front right away.
pgrep -f cmd_to_run.sh >/dev/null || exit 0
for p in $(pgrep -f force_exit.sh); do
    [ "$p" = $$ ] || exit 0
done
/usr/trimui/osd/show_default_msg_short.sh "Force App Exit" &
/mnt/SDCARD/System/usr/trimui/scripts/cmd_to_run_killer.sh 1
killall -9 weston Xwayland gptokeyb gptokeyb2 2>/dev/null
cat /dev/zero >/dev/fb0 2>/dev/null
