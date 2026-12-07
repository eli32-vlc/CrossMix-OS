#!/bin/sh
# CrossMix OS Sleek: one-time removal of stock-menu content the Sleek launcher does not use.
# Only the named CrossMix folders and files below are removed; Roms, saves, BIOS and settings are never touched.

SD=/mnt/SDCARD
MARKER="$SD/System/updates/.sleek_cleanup_1"
[ -f "$MARKER" ] && exit 0
[ -f "$SD/System/usr/trimui/sleek-version.txt" ] || exit 0

echo "Running $0"

for t in "BlazeWind" "Burst!" "Chilltro" "Cozy" "Epic Noir" "Fallout - Pipboy" "Greys-Dark" "PSP" "Pokedex - Blue" \
    "Retro Genesis" "Simple Blue" "TRIMUI Blue" "TRIMUI Energy" "TRIMUI HeyDW White" "TRIMUI Retro" "TRIMUI YaHei" "Windows95"; do
    rm -rf "$SD/Themes/$t"
    rm -rf "$SD/trimui/res/crossmix-os/theme_$t"
done
for i in "BlazeWind" "Burst! (Centered)" "Burst! (Tiles)" "Burst!" "Cozy" "Epic Noir (Controllers)" "Epic Noir (Tile images)" \
    "Fallout - Pipboy" "Greys-Dark" "Pokedex (Flow)" "Pokedex (Grid)" "Windows95" "XMB Automatic"; do
    rm -rf "$SD/Icons/$i"
done
rm -rf "$SD/Backgrounds"
rm -rf "$SD/Best/Free Games Collection"
rmdir "$SD/Best" 2>/dev/null

# Systems and apps that used a removed icon pack go back to the Default icons.
for c in "$SD"/Emus/*/config.json "$SD"/Apps/*/config.json; do
    [ -f "$c" ] || continue
    p=$(sed -n 's/.*"icon"[[:space:]]*:[[:space:]]*"\(\/mnt\/SDCARD\/Icons\/[^"]*\)".*/\1/p' "$c" | head -n 1)
    [ -n "$p" ] || continue
    [ -f "$SD${p#/mnt/SDCARD}" ] && continue
    d=$(dirname "$c")
    n=$(basename "$d")
    kind=$(basename "$(dirname "$d")")
    icon="/mnt/SDCARD/Icons/Default/$kind/$n.png"
    if [ ! -f "$SD/Icons/Default/$kind/$n.png" ]; then
        [ "$kind" = Apps ] && [ -f "$d/icon.png" ] || continue
        icon="/mnt/SDCARD/Apps/$n/icon.png"
    fi
    sed -i "s#\"$p\"#\"$icon\"#" "$c"
done

rm -rf "$SD/Apps/OTA-update" "$SD/Apps/user_guide"
for f in themepack_apply.sh crossmix_update.sh ota_update.sh update_ota_release.sh update_notification.sh; do
    rm -f "$SD/System/usr/trimui/scripts/$f"
done
rm -f "$SD/Apps/Terminal/SimpleTerminal" "$SD/Apps/Terminal/TermSP" \
    "$SD/Apps/Terminal/lib/libsdlfox.so" "$SD/Apps/Terminal/lib/libvterm.so.0" \
    "$SD/Apps/Terminal/resources/Hack-Bold.ttf" "$SD/Apps/Terminal/resources/Hack-Regular.ttf"

MENU="$SD/Apps/SystemTools/Menu"
for base in "$MENU" "$MENU/Imgs" "$MENU/Imgs_CrossMix - Refreshed"; do
    for n in "$base"/THEME* "$base"/"ADVANCED SETTINGS"* "$base"/SOUND* \
        "$base"/"USER INTERFACE##BEST SECTION"* "$base"/"USER INTERFACE##CHECK UPDATE"* "$base"/"Check Update"*; do
        [ -e "$n" ] && rm -rf "$n"
    done
done
rm -f "$MENU"/Menu_cache*.db
find "$SD/Apps/PortMaster/PortMaster/themes" -name "*Zone.Identifier" -exec rm -f {} \; 2>/dev/null

if [ -x /usr/trimui/bin/systemval ]; then
    theme=$(/usr/trimui/bin/systemval theme 2>/dev/null)
    [ -d "$theme" ] || /usr/trimui/bin/systemval theme "$SD/Themes/CrossMix - OS/"
fi

json="$SD/System/etc/crossmix.json"
if [ -f "$json" ] && [ -x "$SD/System/bin/jq" ] && "$SD/System/bin/jq" '. += {"CHECK UPDATE": 0, "THEME PACK": "CrossMix - OS", "EMULATOR ICONS": "Default", "APP ICONS": "Default", "ICONS": "Default", "BACKGROUNDS": "Default"} | .HAPTICS //= 1' "$json" >/tmp/sleek_cfg.json; then
    mv /tmp/sleek_cfg.json "$json"
elif [ -f "$json" ]; then
    sed -i -e 's/"CHECK UPDATE": *1/"CHECK UPDATE": 0/' \
        -e 's/"\(EMULATOR ICONS\|APP ICONS\|ICONS\|BACKGROUNDS\)": *"[^"]*"/"\1": "Default"/' \
        -e 's/"THEME PACK": *"[^"]*"/"THEME PACK": "CrossMix - OS"/' "$json"
fi

sync
for left in "$SD/Themes/Greys-Dark" "$SD/Icons/Greys-Dark" "$SD/Backgrounds" "$SD/Best" "$SD/Apps/OTA-update"; do
    if [ -e "$left" ]; then
        echo "Could not remove $left, will retry next boot"
        exit 1
    fi
done
touch "$MARKER"
echo "Done!"
