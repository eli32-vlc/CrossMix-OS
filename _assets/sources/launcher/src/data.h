#ifndef DATA_H
#define DATA_H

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
} Emu;

typedef struct {
    char *label;
    char *sublabel;
    char *path;    /* absolute ROM path, folder path or app dir */
    char *launch;  /* absolute launch script */
    char *img;     /* absolute image path (may not exist) */
    int is_dir;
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

void emus_load(EmuList *out);
void emus_free(EmuList *l);
const Emu *emu_for_rom(const EmuList *l, const char *rompath);

void items_free(ItemList *l);
void roms_load(const Emu *e, const char *folder, ItemList *out);
void recents_load(const EmuList *emus, ItemList *out);
void favourites_load(const EmuList *emus, ItemList *out);
void apps_load(ItemList *out);

int launch_rom(const Item *it);
int launch_app(const Item *it);
int request_classic_menu(void);
int launcher_enabled(void);
int resume_pending(void);

#endif
