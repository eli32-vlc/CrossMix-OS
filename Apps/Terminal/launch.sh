#!/bin/bash

# Fix slowdown caused by moded inputd
touch /var/trimui_inputd/sticks_disabled

progdir=$(dirname "$0")
if [ "$#" -gt 0 ]; then
  "$progdir/Terminal" "$@"
else
  cd "$progdir"
  ./Terminal
fi

rm -f /var/trimui_inputd/sticks_disabled
