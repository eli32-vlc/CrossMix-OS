#ifndef DATA_H
#define DATA_H

#include <stddef.h>

typedef struct {
    char *label;   /* shown name */
    char *dir;     /* Emus/<name> */
    char *name;    /* <name> */
    char *launch;  /* absolute launch script */
    char *rompath; /* absolute ROM folder */
    char *imgpath; /* absolute box art folder */
    char *icon;    /* absolute icon path */
    char *exts;    /* "|gba|zip|" */
    int count;
    int ncores;    /* launchlist entries */
    char **core_name, **core_launch;
} Emu;

typedef struct {
    char *label;
    char *sublabel;
    char *path;    /* absolute ROM path, folder path or app dir */
    char *launch;  /* absolute launch script */
    char *img;     /* absolute image path (may not exist) */
    int is_dir;
    int icon;      /* IconId + 1 for settings rows, 0 = none */
} Item;

typedef struct {
    Item *v;
    int n, cap;
} ItemList;

typedef struct {
    Emu *v;
    int n;
} EmuList;

/* asprintf that exits on allocation failure. */
char *strfmt(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *sd_root(void);
char *sd_path(const char *path);
int ext_ok(const char *exts, const char *name);

void emus_load(EmuList *out);
void emus_free(EmuList *l);
const Emu *emu_for_rom(const EmuList *l, const char *rompath);

void items_free(ItemList *l);
void roms_load(const Emu *e, const char *folder, ItemList *out);
void recents_load(const EmuList *emus, ItemList *out);
void favourites_load(const EmuList *emus, ItemList *out);
void apps_load(ItemList *out);

/* Every ROM of every system, for search. */
void roms_index(const EmuList *emus, ItemList *out);

/* favourite2.json: 1 when added, 0 when removed, -1 on error. */
int favourite_toggle(const Item *it);

/* Per-game emulator choice (System/etc/launcher_cores.json), stored by launchlist name. NULL = default. */
const char *core_get(const char *rompath);
int core_set(const char *rompath, const char *name);
/* Index into e->core_name of the game's choice, -1 = default. */
int core_index(const Emu *e, const char *rompath);

/* Uses the per-game emulator choice when there is one. */
int launch_rom(const Emu *e, const Item *it);
/* Seconds played, from System/etc/sleek_playtime.log. */
long playtime_get(const char *rompath);
/* Logs the game session that the last ROM launch started, if any. */
void playtime_close_session(void);
int launch_app(const Item *it);
int scraper_get(const char *key, char *out, size_t n);
int scraper_set(const char *key, const char *value);
int resume_pending(void);
/* An app launched from here asked the stock menu to open one of its lists. */

/* System Tools menu (Apps/SystemTools/Menu) shown natively. */
char *tools_root(void);
void tools_load(const char *folder, ItemList *out);
int launch_tool(const char *script, const char *arg);

#endif
