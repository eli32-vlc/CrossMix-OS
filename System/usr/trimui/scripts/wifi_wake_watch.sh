#!/bin/sh
# keymon restarts Wi-Fi on every wake. When the Wi-Fi chip has not come back
# from suspend yet, that restart fails and Wi-Fi stays off until it is toggled.
# After each wake, give keymon time, then cycle Wi-Fi if it is on but not connected.

MARK=/tmp/wakeup_from_suspend
REQ=/tmp/system

mtime() { stat -c %Y "$MARK" 2>/dev/null || echo 0; }

connected() {
	wpa_cli -p /etc/wifi/sockets -i wlan0 status 2>/dev/null | grep -q "^wpa_state=COMPLETED" &&
		ip addr show wlan0 2>/dev/null | grep -q "inet "
}

wait_request() {
	n=0
	while [ -e "$REQ/$1" ] && [ $n -lt 20 ]; do
		sleep 1
		n=$((n + 1))
	done
}

last=$(mtime)
while sleep 5; do
	now=$(mtime)
	[ "$now" = "$last" ] && continue
	last=$now
	sleep 20
	[ "$(/usr/trimui/bin/systemval wifi)" = "1" ] || continue
	for try in 1 2; do
		connected && break
		[ -e "$REQ/wifi_turn_on" ] || [ -e "$REQ/wifi_turn_off" ] && break
		touch "$REQ/wifi_turn_off"
		wait_request wifi_turn_off
		touch "$REQ/wifi_turn_on"
		wait_request wifi_turn_on
		sleep 15
	done
done
