#!/bin/sh

# ======================================================
# Examples of use:
# ======================================================
# button_state.sh MENU || echo "Button MENU pressed"
# button_state.sh MENU && echo "Button MENU not pressed"
# ======================================================
# ./button_state.sh A
# button_state_status=$?
# if [ $button_state_status -eq 10 ]; then
    # echo "The button is currently pressed."
# elif [ $button_state_status -eq 0 ]; then
    # echo "The button is currently released."
# else
    # echo "Error determining button state."
# fi
# ======================================================

# Can also be sourced to define the button_state function:
# . /mnt/SDCARD/System/usr/trimui/scripts/button_state.sh
# button_state A
# ======================================================

button_state() {
    if [ "$#" -lt 1 ]; then
        echo "Usage: button_state.sh [BUTTON]"
        echo "Example: button_state.sh A"
        return 1
    fi

    button_state_name="$1"

    # Input device location
    button_state_device="/dev/input/event3"

    # Button mapping table
    case $button_state_name in
        A) button_state_type="1" ; button_state_code="305" ;;
        B) button_state_type="1" ; button_state_code="304" ;;
        X) button_state_type="1" ; button_state_code="308" ;;
        Y) button_state_type="1" ; button_state_code="307" ;;
        L) button_state_type="1" ; button_state_code="310" ;;
        R) button_state_type="1" ; button_state_code="311" ;;
        SELECT) button_state_type="1" ; button_state_code="314" ;;
        START) button_state_type="1" ; button_state_code="315" ;;
        MENU) button_state_type="1" ; button_state_code="316" ;;
        FN) button_state_type="5" ; button_state_code="1" ;;
        *) echo "Button not found"; return 1 ;;
    esac

    # Debug: Display the corresponding button
    echo "Button: $button_state_name"

    # Use evtest --query to query the current state of the button
    /mnt/SDCARD/System/usr/trimui/scripts/evtest --query "$button_state_device" "$button_state_type" "$button_state_code"

    # Store the exit code of evtest
    button_state_status=$?

    # Check the exit code and display an appropriate message
    if [ $button_state_status -eq 10 ]; then
        echo "$button_state_name is currently active."
    elif [ $button_state_status -eq 0 ]; then
        echo "$button_state_name is currently inactive."
    else
        echo "Error querying $button_state_name."
    fi

    return $button_state_status
}

case "$0" in
*button_state.sh)
    button_state "$@"
    exit $?
    ;;
esac
