#ifndef ICONS_H
#define ICONS_H
#include "gfx.h"

/* Every icon the launcher draws, as (id, Lucide name). make_icons.py renders
 * each one from the Lucide SVG at ICON_SM and ICON_LG pixels. */
#define ICON_LIST(X)                                                              \
    X(HISTORY, "history") X(STAR, "star") X(GAMEPAD_2, "gamepad-2")               \
    X(LAYOUT_GRID, "layout-grid") X(SETTINGS, "settings") X(SEARCH, "search")     \
    X(WIFI, "wifi") X(WIFI_HIGH, "wifi-high") X(WIFI_LOW, "wifi-low")             \
    X(WIFI_ZERO, "wifi-zero") X(WIFI_OFF, "wifi-off") X(BLUETOOTH, "bluetooth")   \
    X(BLUETOOTH_CONNECTED, "bluetooth-connected") X(BATTERY_FULL, "battery-full") \
    X(BATTERY_MEDIUM, "battery-medium") X(BATTERY_LOW, "battery-low")             \
    X(BATTERY_CHARGING, "battery-charging") X(SUN, "sun") X(SUN_DIM, "sun-dim")   \
    X(CONTRAST, "contrast") X(DROPLET, "droplet") X(MONITOR, "monitor")           \
    X(SLIDERS, "sliders-horizontal") X(WRENCH, "wrench") X(LOCK, "lock")          \
    X(CHECK, "check") X(CHEVRON_RIGHT, "chevron-right") X(DELETE, "delete")       \
    X(SHIFT, "arrow-big-up") X(ENTER, "corner-down-left") X(SPACE, "space")       \
    X(HEADPHONES, "headphones") X(SPEAKER, "speaker") X(SMARTPHONE, "smartphone") \
    X(KEYBOARD, "keyboard") X(MOUSE, "mouse") X(GAMEPAD, "gamepad")               \
    X(LAPTOP, "laptop") X(ACTIVITY, "activity") X(IMAGE, "image")                 \
    X(BOOK_OPEN, "book-open") X(BOOK_OPEN_TEXT, "book-open-text")                 \
    X(ERASER, "eraser") X(FOLDER, "folder") X(MUSIC, "music")                     \
    X(DOWNLOAD, "download") X(SAILBOAT, "sailboat") X(ROTATE_CCW, "rotate-ccw")   \
    X(IMAGE_DOWN, "image-down") X(VIDEO, "video") X(CAMERA, "camera")             \
    X(LIGHTBULB, "lightbulb") X(TERMINAL, "square-terminal") X(DICES, "dices")    \
    X(APP_WINDOW, "app-window") X(VOLUME, "volume-2") X(VIBRATE, "vibrate")       \
    X(KEYTONE, "keyboard-music") X(PALETTE, "palette") X(LANGUAGES, "languages")  \
    X(CLOCK, "clock") X(GLOBE, "globe") X(RADIO_TOWER, "radio-tower")             \
    X(KEY_ROUND, "key-round") X(INFO, "info") X(MOON, "moon") X(CPU, "cpu")       \
    X(MEMORY, "memory-stick") X(HARD_DRIVE, "hard-drive") X(TIMER, "timer")       \
    X(SCAN, "scan-search") X(JOYSTICK, "joystick") X(GAUGE, "gauge")              \
    X(CALENDAR, "calendar")

typedef enum {
#define ICON_ENUM(id, name) ICON_##id,
    ICON_LIST(ICON_ENUM)
#undef ICON_ENUM
    ICON_COUNT
} IconId;

#define ICON_SM 24   /* one Lucide unit = 1 px: strokes land on whole pixels */
#define ICON_LG 72   /* 3 px per unit */

int icons_init(SDL_Renderer *r, const char *dir);
void icons_quit(void);
/* Draws the icon at its native size (ICON_SM or ICON_LG) with its top-left at
 * the nearest whole pixel to (x, y), tinted with c. */
void draw_icon(IconId id, float x, float y, int size, Col c);
/* Lucide glyph for an app folder in Apps/ (see APP_ICONS in icons.c). */
IconId app_icon(const char *app_dir);
#endif
