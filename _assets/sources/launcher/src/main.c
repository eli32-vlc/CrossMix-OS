/* CrossMix OS Sleek launcher: an animated replacement for the TrimUI MainUI menu.
 *
 * runtrimui.sh runs /mnt/SDCARD/trimui/app/MainUI (this program) on every
 * pass of its loop. When the launcher is enabled it shows the menu, writes
 * /tmp/cmd_to_run.sh for the chosen game or app and exits; runtrimui.sh runs
 * that command and comes back here. When it is disabled, or a resume-at-boot
 * command is pending, it exits at once and trimui/app/preload.sh lets the
 * stock MainUI run. */
#define _GNU_SOURCE
#include "anim.h"
#include "data.h"
#include "gfx.h"
#include "icons.h"
#include "sysset.h"
#include "nas.h"
#include "input.h"

#include <SDL2/SDL.h>
#include "cJSON.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <sys/prctl.h>

#define W 1280
#define H 720
#define MARGIN 48
#define CONTENT_Y 168
#define CONTENT_H 482
#define ROW_H 64
#define GRID_COLS 5
#define CARD 196
#define GRID_PITCH_Y 250
#define ART_X 832
#define ART_W 400
#define MAX_DEPTH 16
#define CONT_H 112
#define CONT_GAP 24

static const Col C_BG = {0, 0, 0, 255};
static const Col C_CARD = {28, 28, 30, 255};
static const Col C_CARD_F = {58, 58, 60, 255};
static const Col C_ROW_F = {44, 44, 46, 255};
static const Col C_LABEL = {255, 255, 255, 255};
static const Col C_SECOND = {235, 235, 245, 153};
static const Col C_TER = {235, 235, 245, 92};
static const Col C_PILL = {242, 242, 247, 255};
static const Col C_PILL_TEXT = {0, 0, 0, 255};
static const Col C_TRACK = {28, 28, 30, 255};
static const Col C_STAR = {255, 214, 10, 255};
static const Col C_ACCENT = {10, 132, 255, 255};
static const Col C_SHEET = {28, 28, 30, 255};

enum { TAB_RECENTS, TAB_FAVS, TAB_GAMES, TAB_APPS, TAB_SETTINGS, TAB_COUNT };
static const char *TAB_NAMES[TAB_COUNT] = {"Recents", "Favorites", "Games", "Apps", "Settings"};
static const IconId TAB_ICONS[TAB_COUNT] = {ICON_HISTORY, ICON_STAR, ICON_GAMEPAD_2, ICON_LAYOUT_GRID, ICON_SETTINGS};
#define TAB_PAD 36
#define TAB_GAP 8
#define TAB_ICON_GAP 8

typedef struct {
    int n, focus;
    Spring fy, scroll;  /* in rows */
} List;

typedef struct {
    int n, focus;
    Spring scroll;      /* in rows */
    Spring *pop;        /* per cell: 0 = resting, 1 = focused */
} Grid;

typedef struct {
    const Emu *emu;
    char *folder, *title;
    ItemList items;
    List list;
} Level;

typedef struct {
    char *path;
    Spring a;
} Art;

static SDL_Renderer *R;
static EmuList emus;
static ItemList recents, favs, apps, settings;
static List l_recents, l_favs, l_settings;
static Grid g_games, g_apps;
static Level stack[MAX_DEPTH];
static int depth;
static Level tools[MAX_DEPTH];  /* System Tools folders on the Settings tab */
static int tdepth;
static int tab = TAB_GAMES;
static Spring pill_x, pill_w, content_a, content_x, fade;
static Art art_cur, art_prev;
static int exiting, dirty = 1;
static Spring cont_pop;     /* Continue card on the Games grid: 1 = focused */
static int sort_played;     /* game lists: most played first */

/* Boot intro, played once per boot. */
#define INTRO_FLAG "/tmp/sleek_intro_shown"
#define INTRO_MS 1700
#define INTRO_OUT_MS 1300
static int intro_on, intro_started;
static Uint32 intro_t0;
/* Boot animation: "MainUI --bootanim" draws the intro with a loading bar while
 * the boot scripts run; the real launcher stops it and finishes the intro. */
#define BOOT_PID "/tmp/sleek_bootanim.pid"
#define BOOT_PROGRESS "/tmp/sleek_boot_progress"
#define BOOT_DONE "/tmp/sleek_boot_done"
static int bootanim, intro_bar;
static char exit_title[256];
static char toast[160];
static Uint32 toast_until;
static float ga = 1, gx;   /* content alpha and x offset for the frame being drawn */

/* "Play with" sheet: pick the emulator for one game. */
static struct {
    int open;
    Item item;          /* borrowed from the list it was opened on */
    const Emu *emu;
    ItemList opts;      /* opts.v[0] is the system default */
    int current;
    List list;
    Spring y;           /* 0 hidden, 1 shown */
} sheet;

/* Search: on-screen keyboard on the right, results on the left. */
#define KB_COLS 10
typedef struct { const char *label; char ch; int row, col, span; const char *ins; } Key;
static Key keys[56];
static int nkeys, nkeys_base;   /* keys past nkeys_base only show while typing text, not searching */
#define KEY_MODE 1
static struct {
    int open, in_results, key, indexed;
    char q[64];
    ItemList index;     /* every ROM, owned */
    ItemList res;       /* items copied from index, not owned */
    List list;
    Spring a, kx, ky, kw;
} search;

/* Native Wi-Fi, Bluetooth and Display pages inside the Settings tab. */
enum { PAGE_NONE, PAGE_WIFI, PAGE_BT, PAGE_FORM };
static const char *PAGE_TITLES[] = {"", "Wi-Fi", "Bluetooth", ""};
static const char *DISP_NAMES[DISP_COUNT] = {"Brightness", "Color brightness", "Contrast", "Saturation"};
static const IconId DISP_ICONS[DISP_COUNT] = {ICON_SUN, ICON_SUN_DIM, ICON_CONTRAST, ICON_DROPLET};
static struct {
    int page, open;     /* page stays set while it slides out */
    int autoscan;       /* Bluetooth: scan once the manager is ready */
    List list;
    Spring a, toggle;
} pg;

/* Native settings pages and the Scraper and Boot Logo apps: rows of sliders,
 * switches, choices, single-choice pickers, links to sub-pages and actions. */
enum { R_SLIDER, R_SWITCH, R_CHOICE, R_INFO, R_PICK, R_LINK, R_ACTION };
enum { SRC_NONE, SRC_PREF, SRC_DISP, SRC_SCRAPER, SRC_FN, SRC_NAS };
enum { F_DISPLAY, F_SOUND, F_CONTROLS, F_TIME, F_TZ, F_HOTSPOT, F_SSH, F_ABOUT,
       F_LANG, F_SCRAPER, F_MEDIA, F_REGION, F_BOOTLOGO, F_NAS, F_NAS_SERVER, F_NAS_BROWSE, F_NAS_DEST, F_MAC };
static const char *FORM_TITLES[] = {"Display", "Sound", "Controls", "Date & Time", "Time Zone", "Hotspot",
                                    "SSH", "About", "Language", "Scraper", "Media Type", "Region",
                                    "Boot Logo", "NAS", "Server", "Browse", "Download To", "MAC Clone"};
static const int DIM_OPTS[] = {120, 300, 600, 900, 1800, DIM_NEVER};
static const char *const DIM_NAMES[] = {"2 minutes", "5 minutes", "10 minutes", "15 minutes", "30 minutes", "Never"};
typedef struct {
    int kind, src, id, icon;    /* icon: IconId + 1, 0 none */
    int v, lo, hi, step, checked;
    const int *opts;
    const char *const *optn;
    int nopts;
    char label[96], value[96];
    char *arg, *img;
    Spring s;
} Row;
static struct {
    int form, n, cap, art;
    char arg[1024];
    Row *v;
} fm;
static struct { int form, focus; char arg[1024]; } fstack[8];
static char fn_name[24][48], fn_file[24][64];
static int fn_n;
static int fdepth;
static void form_build(int keep);
static void form_open(int form, Uint32 now);

/* Wi-Fi password entry, sharing the search keyboard. */
static struct {
    int open, set, shown;   /* set: 1 lower case, 2 upper case, 3 symbols */
    int field, srv;         /* field >= 0: editing NAS server srv instead of Wi-Fi */
    int mac;                /* editing the Wi-Fi MAC clone */
    WifiNet net;
    char pw[256];
    Spring a;
} pw;

/* NAS browser: the listing cache, keyed by the browse form's "server|path" arg. */
static char nas_key[1024], nas_err[160];
static NasEntry *nas_ents;
static int nas_nents, nas_loaded;
static struct { int srv; char path[1024], name[256]; long long size; } nas_pick;
static const int NAS_TYPES[] = {NAS_WEBDAV, NAS_SMB};
static const char *const NAS_TYPE_NAMES[] = {"WebDAV", "SMB"};
static const char *const NAS_FIELDS[] = {"Name", "Address", "Username", "Password"};
static char sysmsg[160];

static void page_open(int page, Uint32 now);

/* ---------- small helpers ---------- */

static Col CA(Col c) { return col_alpha(c, ga); }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static void grid_init(Grid *g, int n)
{
    g->n = n;
    g->focus = 0;
    g->pop = calloc((size_t)(n > 0 ? n : 1), sizeof(Spring));
    if (n > 0)
        spring_snap(&g->pop[0], 1);
    spring_snap(&g->scroll, 0);
}

static void list_init(List *l, int n)
{
    memset(l, 0, sizeof *l);
    l->n = n;
}

static void list_follow(List *l, int vis)
{
    float top = l->scroll.target;
    if (l->focus < top + 1)
        top = (float)l->focus - 1;
    if (l->focus > top + vis - 2)
        top = (float)l->focus - vis + 2;
    spring_set(&l->scroll, clampf(top, 0, (float)(l->n > vis ? l->n - vis : 0)));
    spring_set(&l->fy, (float)l->focus);
}

static int has_continue(void) { return recents.n > 0; }

/* Height above the Games grid taken by the Continue card. */
static float grid_off(const Grid *g) { return g == &g_games && has_continue() ? CONT_H + CONT_GAP : 0; }

static void grid_follow(Grid *g)
{
    if (grid_off(g) > 0) {
        /* Pixel scroll, kept in rows: the card shifts every row down. */
        int row = g->focus / GRID_COLS;
        if (g->focus < 0 || row == 0) {
            spring_set(&g->scroll, 0);
            return;
        }
        float top = grid_off(g) + (float)row * GRID_PITCH_Y, bot = top + CARD + 44;
        float cur = g->scroll.target * GRID_PITCH_Y;
        if (top < cur) cur = top;
        if (bot > cur + CONTENT_H) cur = bot - CONTENT_H;
        spring_set(&g->scroll, cur / GRID_PITCH_Y);
        return;
    }
    int rows_vis = CONTENT_H / GRID_PITCH_Y + (CONTENT_H % GRID_PITCH_Y >= CARD ? 1 : 0);
    int row = g->focus / GRID_COLS;
    float top = g->scroll.target;
    if (row < top)
        top = (float)row;
    if (row > top + rows_vis - 1)
        top = (float)(row - rows_vis + 1);
    spring_set(&g->scroll, top);
}

static int list_move(List *l, int d, int vis)
{
    int f = l->focus + d;
    if (f < 0) f = 0;
    if (f >= l->n) f = l->n - 1;
    if (f == l->focus || l->n == 0)
        return 0;
    l->focus = f;
    list_follow(l, vis);
    return 1;
}

static int grid_move(Grid *g, int dx, int dy)
{
    if (g->n == 0)
        return 0;
    if (grid_off(g) > 0 && (g->focus < 0 || (dy < 0 && g->focus < GRID_COLS))) {
        int f = g->focus < 0 ? (dy > 0 ? 0 : -1) : -1;
        if (f == g->focus)
            return 0;
        if (g->focus >= 0) spring_set(&g->pop[g->focus], 0);
        if (f >= 0) spring_set(&g->pop[f], 1);
        spring_set(&cont_pop, f < 0);
        g->focus = f;
        grid_follow(g);
        return 1;
    }
    int col = g->focus % GRID_COLS, f = g->focus;
    if (dx < 0 && col > 0) f--;
    if (dx > 0 && col < GRID_COLS - 1 && f + 1 < g->n) f++;
    if (dy < 0 && f - GRID_COLS >= 0) f -= GRID_COLS;
    if (dy > 0) {
        if (f + GRID_COLS < g->n) f += GRID_COLS;
        else if (f / GRID_COLS < (g->n - 1) / GRID_COLS) f = g->n - 1;
    }
    if (f == g->focus)
        return 0;
    spring_set(&g->pop[g->focus], 0);
    spring_set(&g->pop[f], 1);
    g->focus = f;
    grid_follow(g);
    return 1;
}

static int list_vis(void) { return CONTENT_H / ROW_H; }

/* The Games grid starts on the Continue card when there is a last game. */
static void games_init(void)
{
    grid_init(&g_games, emus.n);
    spring_snap(&cont_pop, 0);
    if (has_continue() && emus.n > 0) {
        spring_snap(&g_games.pop[0], 0);
        spring_snap(&cont_pop, 1);
        g_games.focus = -1;
    }
}

static void fmt_played(long s, char *b, size_t n)
{
    if (s < 60) snprintf(b, n, "Played under a minute");
    else if (s < 3600) snprintf(b, n, "Played %ld min", s / 60);
    else if (s % 3600 / 60) snprintf(b, n, "Played %ld h %ld min", s / 3600, s % 3600 / 60);
    else snprintf(b, n, "Played %ld h", s / 3600);
}

static int item_name_cmp(const void *a, const void *b)
{
    const Item *x = a, *y = b;
    if (x->is_dir != y->is_dir)
        return y->is_dir - x->is_dir;
    return strcasecmp(x->label, y->label);
}

static int played_cmp(const void *a, const void *b)
{
    const Item *x = a, *y = b;
    if (x->is_dir != y->is_dir)
        return y->is_dir - x->is_dir;
    long px = x->is_dir ? 0 : playtime_get(x->path), py = y->is_dir ? 0 : playtime_get(y->path);
    if (px != py)
        return px < py ? 1 : -1;
    return strcasecmp(x->label, y->label);
}

static void items_sort(ItemList *items)
{
    qsort(items->v, (size_t)items->n, sizeof(Item), sort_played ? played_cmp : item_name_cmp);
}

static void show_toast(const char *msg, Uint32 now)
{
    snprintf(toast, sizeof toast, "%s", msg);
    toast_until = now + 3000;
    dirty = 1;
}

/* ---------- current view ---------- */

static List *cur_list(ItemList **items)
{
    switch (tab) {
    case TAB_RECENTS: *items = &recents; return &l_recents;
    case TAB_FAVS: *items = &favs; return &l_favs;
    case TAB_SETTINGS:
        if (tdepth > 0) {
            *items = &tools[tdepth - 1].items;
            return &tools[tdepth - 1].list;
        }
        *items = &settings;
        return &l_settings;
    case TAB_GAMES:
        if (depth > 0) {
            *items = &stack[depth - 1].items;
            return &stack[depth - 1].list;
        }
        return NULL;
    default: return NULL;
    }
}

static Grid *cur_grid(void)
{
    if (tab == TAB_GAMES && depth == 0) return &g_games;
    if (tab == TAB_APPS) return &g_apps;
    return NULL;
}

static void content_enter(int dir)
{
    content_x.x = 56.0f * (float)dir;
    content_x.v = 0;
    spring_set(&content_x, 0);
    content_a.x = 0;
    content_a.v = 0;
    spring_set(&content_a, 1);
}

static float tab_w(int i) { return (float)(text_width(F_TAB, TAB_NAMES[i]) + ICON_SM + TAB_ICON_GAP + TAB_PAD); }

static float tabs_total(void)
{
    float total = 0;
    for (int i = 0; i < TAB_COUNT; i++)
        total += tab_w(i) + (i ? TAB_GAP : 0);
    return total;
}

/* Left edge of the first tab. The tab bar is centred unless that would put
 * the R hint under the widest status cluster (clock, Wi-Fi, Bluetooth and
 * battery all showing); it then sits just left of that space, so it never
 * moves when an icon appears. */
static float tabs_x(void)
{
    float total = tabs_total();
    float status = text_width(F_SMALL, "100%") + 6 + ICON_SM + 16 + ICON_SM + 12 + ICON_SM + 16
                 + text_width(F_SMALL, "12:59 PM");
    float right = W - MARGIN - status - 16 - 36 - 12 - 6;
    float x = (W - total) / 2;
    return x + total > right ? right - total : x;
}

static void place_pill(void)
{
    float widths[TAB_COUNT];
    for (int i = 0; i < TAB_COUNT; i++)
        widths[i] = tab_w(i);
    float x = tabs_x();
    for (int i = 0; i < tab; i++)
        x += widths[i] + TAB_GAP;
    spring_set(&pill_x, x);
    spring_set(&pill_w, widths[tab]);
}

static void set_tab(int t)
{
    int dir = t > tab ? 1 : -1;
    tab = (t + TAB_COUNT) % TAB_COUNT;
    place_pill();
    content_enter(dir);
}

static void push_folder(const Emu *e, const char *folder, const char *title)
{
    if (depth >= MAX_DEPTH)
        return;
    Level *lv = &stack[depth++];
    memset(lv, 0, sizeof *lv);
    lv->emu = e;
    lv->folder = strdup(folder);
    lv->title = strdup(title);
    roms_load(e, folder, &lv->items);
    if (sort_played)
        items_sort(&lv->items);
    list_init(&lv->list, lv->items.n);
    content_enter(1);
}

static void pop_folder(void)
{
    if (depth == 0)
        return;
    Level *lv = &stack[--depth];
    items_free(&lv->items);
    free(lv->folder);
    free(lv->title);
    content_enter(-1);
}

static void start_exit(void)
{
    exiting = 1;
    spring_set(&fade, 0);
}

static void start_launch(const char *title)
{
    snprintf(exit_title, sizeof exit_title, "%s", title ? title : "");
    start_exit();
}

/* ---------- System Tools ---------- */

/* Folders open when a System Tools script ran, reopened on the next start. */
#define TOOLS_STATE "/tmp/crossmix_launcher_tools"

static void tools_push(const char *folder, const char *title, int focus)
{
    if (tdepth >= MAX_DEPTH)
        return;
    Level *lv = &tools[tdepth++];
    memset(lv, 0, sizeof *lv);
    lv->folder = strdup(folder);
    lv->title = strdup(title);
    tools_load(folder, &lv->items);
    list_init(&lv->list, lv->items.n);
    if (focus > 0 && focus < lv->items.n) {
        lv->list.focus = focus;
        list_follow(&lv->list, list_vis());
        spring_snap(&lv->list.fy, (float)focus);
    }
    content_enter(1);
}

static void tools_pop(void)
{
    if (tdepth == 0)
        return;
    Level *lv = &tools[--tdepth];
    items_free(&lv->items);
    free(lv->folder);
    free(lv->title);
    content_enter(-1);
}

static int tools_save(int extra_root)
{
    FILE *f = fopen(TOOLS_STATE, "w");
    if (!f) {
        fprintf(stderr, "launcher: cannot write %s: %s\n", TOOLS_STATE, strerror(errno));
        return -1;
    }
    if (extra_root) {
        char *root = tools_root();
        fprintf(f, "0\t%s\tSystem Tools\n", root);
        free(root);
    }
    for (int i = 0; i < tdepth; i++)
        fprintf(f, "%d\t%s\t%s\n", tools[i].list.focus, tools[i].folder, tools[i].title);
    return fclose(f) == 0 ? 0 : -1;
}

static void tools_restore(void)
{
    FILE *f = fopen(TOOLS_STATE, "r");
    if (!f)
        return;
    char line[2048];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        char *folder = strchr(line, '\t');
        char *title = folder ? strchr(folder + 1, '\t') : NULL;
        if (!title)
            continue;
        *folder++ = 0;
        *title++ = 0;
        tools_push(folder, title, atoi(line));
    }
    fclose(f);
    unlink(TOOLS_STATE);
    if (tdepth > 0)
        tab = TAB_SETTINGS;
}

static void open_tools(Uint32 now)
{
    while (tdepth > 0)
        tools_pop();
    char *root = tools_root();
    char *db = strfmt("%s/Menu_cache7.db", root);
    if (access(db, F_OK) == 0) {
        tools_push(root, "System Tools", 0);
    } else {
        /* First open: launch.sh builds the theme, icon and background lists. */
        char *dir = strdup(root);
        *strrchr(dir, '/') = 0;
        char *script = strfmt("%s/launch.sh", dir);
        if (tools_save(1) == 0 && launch_tool(script, "-lists") == 0)
            start_exit();
        else
            show_toast("Could not open System Tools", now);
        free(script);
        free(dir);
    }
    free(db);
    free(root);
}

static void run_tool(const Item *it, Uint32 now)
{
    if (tools_save(0) == 0 && launch_tool(it->path, NULL) == 0) {
        start_exit();
        return;
    }
    unlink(TOOLS_STATE);
    show_toast("Could not run this", now);
}

static void refresh_games(Uint32 now)
{
    while (depth > 0)
        pop_folder();
    emus_free(&emus);
    items_free(&recents);
    items_free(&favs);
    emus_load(&emus);
    recents_load(&emus, &recents);
    favourites_load(&emus, &favs);
    if (search.indexed) {
        items_free(&search.index);
        search.indexed = 0;
    }
    games_init();
    list_init(&l_recents, recents.n);
    list_init(&l_favs, favs.n);
    char msg[64];
    snprintf(msg, sizeof msg, "Found %d %s", emus.n, emus.n == 1 ? "system" : "systems");
    show_toast(msg, now);
}

static int is_system_tools(const Item *app)
{
    static const char suffix[] = "/Apps/SystemTools";
    size_t n = strlen(app->path), sn = sizeof suffix - 1;
    return n >= sn && !strcmp(app->path + n - sn, suffix);
}

static const struct { const char *path; int form; } SETTINGS_FORMS[] = {
    {"@display", F_DISPLAY}, {"@sound", F_SOUND}, {"@controls", F_CONTROLS},
    {"@lang", F_LANG}, {"@time", F_TIME}, {"@hotspot", F_HOTSPOT}, {"@ssh", F_SSH}, {"@mac", F_MAC}, {"@about", F_ABOUT}};

static void settings_page(const char *path, Uint32 now)
{
    if (!strcmp(path, "@wifi") || !strcmp(path, "@bt")) {
        page_open(path[1] == 'w' ? PAGE_WIFI : PAGE_BT, now);
        return;
    }
    for (size_t i = 0; i < sizeof SETTINGS_FORMS / sizeof SETTINGS_FORMS[0]; i++)
        if (!strcmp(path, SETTINGS_FORMS[i].path))
            form_open(SETTINGS_FORMS[i].form, now);
}

/* Apps with their own native screen instead of a launch script. */
static int app_form(const Item *it)
{
    const char *b = strrchr(it->path, '/');
    b = b ? b + 1 : it->path;
    return !strcmp(b, "Scraper") ? F_SCRAPER : !strcmp(b, "BootLogo") ? F_BOOTLOGO : !strcmp(b, "NAS") ? F_NAS : -1;
}

static void activate(Uint32 now)
{
    ItemList *items = NULL;
    List *l = cur_list(&items);
    if (l && items->n > 0) {
        Item *it = &items->v[l->focus];
        if (tab == TAB_SETTINGS && tdepth > 0) {
            if (it->is_dir)
                tools_push(it->path, it->label, 0);
            else
                run_tool(it, now);
        } else if (tab == TAB_SETTINGS && !strcmp(it->path, "@tools")) {
            open_tools(now);
        } else if (tab == TAB_SETTINGS && !strcmp(it->path, "@refresh")) {
            refresh_games(now);
        } else if (tab == TAB_SETTINGS && it->path[0] == '@') {
            settings_page(it->path, now);
        } else if (tab == TAB_SETTINGS) {
            if (it->launch && launch_app(it) == 0) start_launch(it->label);
            else show_toast("Could not open this", now);
        } else if (it->is_dir) {
            push_folder(stack[depth - 1].emu, it->path, it->label);
        } else if (launch_rom(emu_for_rom(&emus, it->path), it) == 0) {
            start_launch(it->label);
        } else {
            show_toast("Could not start the game", now);
        }
        return;
    }
    Grid *g = cur_grid();
    if (!g || g->n == 0)
        return;
    if (tab == TAB_GAMES && g->focus < 0) {
        const Item *it = &recents.v[0];
        if (launch_rom(emu_for_rom(&emus, it->path), it) == 0)
            start_launch(it->label);
        else
            show_toast("Could not start the game", now);
    } else if (tab == TAB_GAMES) {
        const Emu *e = &emus.v[g->focus];
        push_folder(e, e->rompath, e->label);
    } else if (is_system_tools(&apps.v[g->focus])) {
        set_tab(TAB_SETTINGS);
        open_tools(now);
    } else if (app_form(&apps.v[g->focus]) >= 0) {
        form_open(app_form(&apps.v[g->focus]), now);
    } else if (launch_app(&apps.v[g->focus]) == 0) {
        start_launch(apps.v[g->focus].label);
    } else {
        show_toast("Could not start the app", now);
    }
}

/* ---------- favourites, sheet, search ---------- */

static int is_fav(const char *path)
{
    for (int i = 0; i < favs.n; i++)
        if (!strcmp(favs.v[i].path, path))
            return 1;
    return 0;
}

static Item *focused_rom(void)
{
    ItemList *items = NULL;
    List *l;
    if (search.open) {
        if (!search.in_results || search.res.n == 0)
            return NULL;
        items = &search.res;
        l = &search.list;
    } else {
        l = cur_list(&items);
        if (!l || tab == TAB_SETTINGS || items->n == 0)
            return NULL;
    }
    Item *it = &items->v[l->focus];
    return it->is_dir ? NULL : it;
}

static void toggle_favourite(Uint32 now)
{
    Item *it = focused_rom();
    if (!it)
        return;
    int r = favourite_toggle(it);
    if (r < 0) {
        show_toast("Could not save favorites", now);
        return;
    }
    show_toast(r ? "Added to Favorites" : "Removed from Favorites", now);
    int focus = l_favs.focus;
    items_free(&favs);
    favourites_load(&emus, &favs);
    list_init(&l_favs, favs.n);
    l_favs.focus = focus < favs.n ? focus : favs.n > 0 ? favs.n - 1 : 0;
    list_follow(&l_favs, list_vis());
    spring_snap(&l_favs.fy, (float)l_favs.focus);
}

static void sheet_open(Uint32 now)
{
    Item *it = focused_rom();
    const Emu *e = it ? emu_for_rom(&emus, it->path) : NULL;
    if (!e || e->ncores == 0) {
        if (it)
            show_toast("This system has one emulator", now);
        return;
    }
    items_free(&sheet.opts);
    sheet.item = *it;
    sheet.emu = e;
    sheet.current = core_index(e, it->path) + 1;
    sheet.opts.cap = e->ncores + 1;
    sheet.opts.v = calloc((size_t)sheet.opts.cap, sizeof(Item));
    sheet.opts.v[sheet.opts.n++].label = strdup("Default");
    for (int i = 0; i < e->ncores; i++)
        sheet.opts.v[sheet.opts.n++].label = strdup(e->core_name[i]);
    list_init(&sheet.list, sheet.opts.n);
    sheet.list.focus = sheet.current;
    spring_snap(&sheet.list.fy, (float)sheet.current);
    list_follow(&sheet.list, 6);
    spring_snap(&sheet.list.scroll, sheet.list.scroll.target);
    sheet.open = 1;
    spring_set(&sheet.y, 1);
}

static void sheet_close(void) { spring_set(&sheet.y, 0); }

static void sheet_handle(Button b, Uint32 now)
{
    if (sheet.y.target == 0)
        return;
    switch (b) {
    case PAD_UP: list_move(&sheet.list, -1, 6); break;
    case PAD_DOWN: list_move(&sheet.list, 1, 6); break;
    case PAD_B: case PAD_X: sheet_close(); break;
    case PAD_A: {
        int i = sheet.list.focus;
        if (core_set(sheet.item.path, i == 0 ? NULL : sheet.emu->core_name[i - 1]) != 0) {
            show_toast("Could not save the emulator choice", now);
            break;
        }
        if (launch_rom(sheet.emu, &sheet.item) == 0)
            start_launch(sheet.item.label);
        else
            show_toast("Could not start the game", now);
        sheet_close();
        return;
    }
    default: break;
    }
}

static char key_labels[36][2], key_mode[4] = "ABC";

/* QWERTY: 36 keys that change with the set (number row and letters), the rest fixed.
 * 0: search, 1-3: text entry lower case, upper case, symbols. */
static void keys_charset(int set)
{
    static const char *sets[] = {
        "1234567890QWERTYUIOPASDFGHJKLZXCVBNM",
        "1234567890qwertyuiopasdfghjklzxcvbnm",
        "1234567890QWERTYUIOPASDFGHJKLZXCVBNM",
        "1234567890!#$%^&*()?~`=+[]{};'\"<>,\\|",
    };
    for (int i = 0; i < 36; i++) {
        key_labels[i][0] = sets[set][i];
        keys[i].ch = key_labels[i][0];
    }
    snprintf(key_mode, sizeof key_mode, "%s", set == 1 ? "ABC" : set == 2 ? "#+=" : "abc");
}

static void keys_build(void)
{
    static const int row_start[] = {0, 10, 20, 29, 36};
    for (int r = 0; r < 4; r++)
        for (int i = row_start[r]; i < row_start[r + 1]; i++)
            keys[nkeys++] = (Key){key_labels[i], 0, r, i - row_start[r], 1, NULL};
    keys_charset(0);
    static const struct { char ch; int row, col; } fixed[] = {
        {':', 2, 9}, {'.', 3, 7}, {'/', 3, 8}, {'@', 3, 9}, {'-', 4, 2}, {'_', 4, 7},
    };
    static char fixed_labels[6][2];
    for (int i = 0; i < 6; i++) {
        fixed_labels[i][0] = fixed[i].ch;
        keys[nkeys++] = (Key){fixed_labels[i], fixed[i].ch, fixed[i].row, fixed[i].col, 1, NULL};
    }
    keys[nkeys++] = (Key){"Space", ' ', 4, 3, 4, NULL};
    keys[nkeys++] = (Key){"", '\b', 4, 8, 2, NULL};
    nkeys_base = nkeys;
    keys[nkeys++] = (Key){key_mode, KEY_MODE, 4, 0, 2, NULL};
    keys[nkeys++] = (Key){"https://", 0, 5, 0, 3, "https://"};
    keys[nkeys++] = (Key){"smb://", 0, 5, 3, 2, "smb://"};
    keys[nkeys++] = (Key){"192.168.", 0, 5, 5, 3, "192.168."};
    keys[nkeys++] = (Key){".local", 0, 5, 8, 2, ".local"};
}

static int keys_shown(void) { return pw.open ? nkeys : nkeys_base; }

static int str_has(const char *hay, const char *needle, size_t n)
{
    for (; *hay; hay++)
        if (!strncasecmp(hay, needle, n))
            return 1;
    return 0;
}

/* Every space-separated word of the query must appear in the name. */
static int search_match(const char *label)
{
    const char *w = search.q;
    while (*w) {
        while (*w == ' ') w++;
        size_t n = strcspn(w, " ");
        if (n && !str_has(label, w, n))
            return 0;
        w += n;
    }
    return 1;
}

static void search_run(void)
{
    search.res.n = 0;
    if (search.q[strspn(search.q, " ")]) {
        for (int i = 0; i < search.index.n; i++) {
            if (!search_match(search.index.v[i].label))
                continue;
            if (search.res.n == search.res.cap) {
                search.res.cap = search.res.cap ? search.res.cap * 2 : 64;
                search.res.v = realloc(search.res.v, sizeof(Item) * (size_t)search.res.cap);
            }
            search.res.v[search.res.n++] = search.index.v[i];
        }
    }
    list_init(&search.list, search.res.n);
    if (!search.res.n)
        search.in_results = 0;
}

static void key_place(void)
{
    const Key *k = &keys[search.key];
    spring_set(&search.kx, (float)k->col);
    spring_set(&search.ky, (float)k->row);
    spring_set(&search.kw, (float)k->span);
}

static void search_open(Uint32 now)
{
    if (!search.indexed) {
        roms_index(&emus, &search.index);
        search.indexed = 1;
    }
    search.open = 1;
    search.in_results = 0;
    spring_set(&search.a, 1);
    key_place();
    spring_snap(&search.kx, search.kx.target);
    spring_snap(&search.ky, search.ky.target);
    spring_snap(&search.kw, search.kw.target);
    search_run();
}

static void search_close(void) { spring_set(&search.a, 0); }

static int key_at(int row, int col)
{
    for (int i = 0; i < keys_shown(); i++)
        if (keys[i].row == row && col >= keys[i].col && col < keys[i].col + keys[i].span)
            return i;
    return -1;
}

static int key_move(int dx, int dy)
{
    const Key *k = &keys[search.key];
    int row = k->row, col = k->col;
    if (dx < 0) col = k->col - 1;
    if (dx > 0) col = k->col + k->span;
    if (dy) {
        row += dy;
        col = (int)(search.kx.target + 0.5f);
    }
    if (col < 0) {
        if (!pw.open && search.res.n > 0) {
            search.in_results = 1;
            return 1;
        }
        return 0;
    }
    if (col >= KB_COLS || row < 0) return 0;
    int i = key_at(row, col);
    if (i < 0) return 0;
    search.key = i;
    key_place();
    return 1;
}

static void search_type(char ch)
{
    size_t n = strlen(search.q);
    if (ch == '\b') {
        if (n) search.q[n - 1] = 0;
    } else if (n + 1 < sizeof search.q) {
        search.q[n] = ch;
        search.q[n + 1] = 0;
    }
    search_run();
}

static void search_handle(Button b, Uint32 now)
{
    if (search.a.target == 0)
        return;
    if (b == PAD_SELECT) {
        search_close();
        return;
    }
    if (search.in_results) {
        switch (b) {
        case PAD_UP: list_move(&search.list, -1, list_vis()); break;
        case PAD_DOWN: list_move(&search.list, 1, list_vis()); break;
        case PAD_RIGHT: case PAD_B: search.in_results = 0; break;
        case PAD_Y: toggle_favourite(now); break;
        case PAD_X: sheet_open(now); break;
        case PAD_A:
            if (launch_rom(emu_for_rom(&emus, search.res.v[search.list.focus].path), &search.res.v[search.list.focus]) == 0) start_launch(search.res.v[search.list.focus].label);
            else show_toast("Could not start the game", now);
            break;
        default: break;
        }
    } else {
        switch (b) {
        case PAD_UP: key_move(0, -1); break;
        case PAD_DOWN: key_move(0, 1); break;
        case PAD_LEFT: key_move(-1, 0); break;
        case PAD_RIGHT: key_move(1, 0); break;
        case PAD_A: if (keys[search.key].ch) search_type(keys[search.key].ch); break;
        case PAD_X: search_type('\b'); break;
        case PAD_Y: search_type(' '); break;
        case PAD_B:
            if (search.q[0]) { search_type('\b'); }
            else search_close();
            break;
        case PAD_START:
            if (search.res.n) { search.in_results = 1; }
            break;
        default: break;
        }
    }
}

/* ---------- native settings ---------- */

static void set_sub(Item *it, const char *s)
{
    free(it->sublabel);
    it->sublabel = strdup(s);
}

static const BtDev *bt_connected(void)
{
    for (int i = 0; i < sys.ndevs; i++)
        if (sys.devs[i].connected)
            return &sys.devs[i];
    return NULL;
}

static int wifi_connected(void) { return !strcmp(sys.wifi_state, "COMPLETED"); }

static void settings_refresh(void)
{
    for (int i = 0; i < settings.n; i++) {
        Item *it = &settings.v[i];
        if (!strcmp(it->path, "@wifi")) {
            set_sub(it, !sys.wifi_on ? "Off" : wifi_connected() ? sys.wifi_ssid : "Not connected");
        } else if (!strcmp(it->path, "@bt")) {
            const BtDev *d = bt_connected();
            set_sub(it, !sys.bt_on ? "Off" : d ? d->name : "On");
        } else if (!strcmp(it->path, "@hotspot")) {
            set_sub(it, sys.pref[PREF_HOSTAP] ? "On" : "Off");
        } else if (!strcmp(it->path, "@ssh")) {
            set_sub(it, sys.pref[PREF_SSH] ? "On" : "Off");
        }
    }
}

static int page_rows(void)
{
    switch (pg.page) {
    case PAGE_WIFI: return 1 + (sys.wifi_on ? sys.nnets : 0);
    case PAGE_BT: return 1 + (sys.bt_on ? sys.ndevs : 0);
    case PAGE_FORM: return fm.n;
    default: return 0;
    }
}

/* Identity of the focused row, so focus stays on it when the list re-sorts. */
static void page_key(char *k, size_t n)
{
    int f = pg.list.focus - 1;
    k[0] = 0;
    if (pg.page == PAGE_WIFI && f >= 0 && f < sys.nnets) snprintf(k, n, "%s", sys.nets[f].ssid);
    if (pg.page == PAGE_BT && f >= 0 && f < sys.ndevs) snprintf(k, n, "%s", sys.devs[f].addr);
}

static void page_sync(const char *key)
{
    settings_refresh();
    if (!pg.page)
        return;
    if (pg.page == PAGE_FORM)
        form_build(1);
    pg.list.n = page_rows();
    if (key[0]) {
        int nr = pg.page == PAGE_WIFI ? sys.nnets : sys.ndevs;
        for (int i = 0; i < nr; i++)
            if (!strcmp(pg.page == PAGE_WIFI ? sys.nets[i].ssid : sys.devs[i].addr, key))
                pg.list.focus = i + 1;
    }
    if (pg.list.focus >= pg.list.n)
        pg.list.focus = pg.list.n - 1;
    list_follow(&pg.list, list_vis());
    spring_set(&pg.toggle, (float)(pg.page == PAGE_WIFI ? sys.wifi_on : sys.bt_on));
    if (pg.open && pg.page == PAGE_BT && pg.autoscan && sys.bt_ready) {
        pg.autoscan = 0;
        if (bt_scan(1, sysmsg, sizeof sysmsg) != 0)
            show_toast(sysmsg, SDL_GetTicks());
    }
}

static void sys_result(int r, Uint32 now)
{
    if (r != 0)
        show_toast(sysmsg, now);
}

static void page_open(int page, Uint32 now)
{
    pg.page = page;
    pg.open = 1;
    list_init(&pg.list, page_rows());
    spring_set(&pg.a, 1);
    spring_snap(&pg.toggle, (float)(page == PAGE_WIFI ? sys.wifi_on : sys.bt_on));
    if (page == PAGE_WIFI && sys.wifi_ready)
        sys_result(wifi_scan(sysmsg, sizeof sysmsg), now);
    pg.autoscan = page == PAGE_BT;
    page_sync("");
}

static void page_close(Uint32 now)
{
    if (pg.page == PAGE_BT && sys.bt_scanning)
        sys_result(bt_scan(0, sysmsg, sizeof sysmsg), now);
    pg.open = 0;
    spring_set(&pg.a, 0);
}

static void pw_show(void)
{
    pw.open = 1;
    pw.set = 1;
    keys_charset(1);
    search.key = 10;
    key_place();
    spring_snap(&search.kx, search.kx.target);
    spring_snap(&search.ky, search.ky.target);
    spring_snap(&search.kw, search.kw.target);
    spring_set(&pw.a, 1);
}

static void pw_open(const WifiNet *net)
{
    pw.field = -1;
    pw.mac = 0;
    pw.net = *net;
    pw.pw[0] = 0;
    pw.shown = 0;
    pw_show();
}

static char *nas_field(NasServer *s, int field, size_t *cap)
{
    switch (field) {
    case 0: *cap = sizeof s->name; return s->name;
    case 1: *cap = sizeof s->addr; return s->addr;
    case 2: *cap = sizeof s->user; return s->user;
    default: *cap = sizeof s->pass; return s->pass;
    }
}

static void nas_edit_open(int srv, int field)
{
    if (srv < 0 || srv >= nas_n)
        return;
    size_t cap;
    memset(&pw.net, 0, sizeof pw.net);
    pw.field = field;
    pw.mac = 0;
    pw.srv = srv;
    snprintf(pw.pw, sizeof pw.pw, "%s", nas_field(&nas[srv], field, &cap));
    pw.shown = field != 3;
    pw_show();
}

static void mac_edit_open(void)
{
    memset(&pw.net, 0, sizeof pw.net);
    pw.field = -1;
    pw.mac = 1;
    pw.shown = 1;
    char cur[32];
    if (!wifi_mac_cloned(cur, sizeof cur))
        cur[0] = 0;
    snprintf(pw.pw, sizeof pw.pw, "%s", cur);
    pw_show();
}

static void pw_close(void) { spring_set(&pw.a, 0); }

static void pw_handle(Button b, Uint32 now)
{
    if (pw.a.target == 0)
        return;
    size_t n = strlen(pw.pw);
    switch (b) {
    case PAD_UP: key_move(0, -1); break;
    case PAD_DOWN: key_move(0, 1); break;
    case PAD_LEFT: key_move(-1, 0); break;
    case PAD_RIGHT: key_move(1, 0); break;
    case PAD_A: {
        const Key *k = &keys[search.key];
        char ch = k->ch;
        if (k->ins) {
            size_t m = strlen(k->ins);
            if (n + m < sizeof pw.pw)
                memcpy(pw.pw + n, k->ins, m + 1);
        } else if (ch == KEY_MODE) {
            pw.set = pw.set % 3 + 1;
            keys_charset(pw.set);
        } else if (ch == '\b') {
            if (n) pw.pw[n - 1] = 0;
        } else if (ch && n + 1 < sizeof pw.pw) {
            pw.pw[n] = ch;
            pw.pw[n + 1] = 0;
        }
        break;
    }
    case PAD_X: if (n) pw.pw[n - 1] = 0; break;
    case PAD_Y: pw.set = pw.set % 3 + 1; keys_charset(pw.set); break;
    case PAD_SELECT: pw.shown = !pw.shown; break;
    case PAD_B: pw_close(); break;
    case PAD_START:
        if (pw.mac) {
            if (wifi_mac_set(pw.pw, sysmsg, sizeof sysmsg) == 0) {
                pw_close();
                show_toast("Wi-Fi is reconnecting with the new MAC", now);
                form_build(1);
            } else {
                show_toast(sysmsg, now);
            }
        } else if (pw.field >= 0) {
            size_t cap;
            char *dst = nas_field(&nas[pw.srv], pw.field, &cap);
            snprintf(dst, cap, "%s", pw.pw);
            if (pw.field == 0 && !dst[0])
                snprintf(dst, cap, "Server %d", pw.srv + 1);
            nas_key[0] = 0;
            if (nas_save() != 0)
                show_toast("Could not save the server list", now);
            pw_close();
            form_build(1);
        } else if (n < 8 || n > 63) {
            show_toast("Wi-Fi passwords are 8 to 63 characters", now);
        } else if (wifi_join(&pw.net, pw.pw, sysmsg, sizeof sysmsg) == 0) {
            pw_close();
        } else {
            show_toast(sysmsg, now);
        }
        break;
    default: break;
    }
}


/* ---------- native settings pages ---------- */

static Row *row_add(int kind, int icon, const char *label)
{
    if (fm.n == fm.cap) {
        fm.cap = fm.cap ? fm.cap * 2 : 16;
        fm.v = realloc(fm.v, sizeof(Row) * (size_t)fm.cap);
    }
    Row *r = &fm.v[fm.n++];
    memset(r, 0, sizeof *r);
    r->kind = kind;
    r->icon = icon;
    snprintf(r->label, sizeof r->label, "%s", label);
    return r;
}

static Row *row_pref(int kind, int icon, const char *label, int id, int step)
{
    Row *r = row_add(kind, icon, label);
    r->src = SRC_PREF;
    r->id = id;
    r->v = sys.pref[id];
    r->lo = PREF_MIN[id];
    r->hi = PREF_MAX[id];
    r->step = step;
    return r;
}

static Row *row_info(int icon, const char *label, const char *value)
{
    Row *r = row_add(R_INFO, icon, label);
    snprintf(r->value, sizeof r->value, "%.95s", value);
    return r;
}

static void rows_free(void)
{
    for (int i = 0; i < fm.n; i++) {
        free(fm.v[i].arg);
        free(fm.v[i].img);
    }
    fm.n = 0;
}

static int name_cmp(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

/* Sorted entry names of a folder, skipping dot files; dirs_only: 1 folders, 0 files, -1 both. */
static int dir_names(const char *dir, int dirs_only, char ***out)
{
    *out = NULL;
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int n = 0, cap = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.')
            continue;
        if (dirs_only >= 0) {
            char *p = strfmt("%s/%s", dir, de->d_name);
            struct stat st;
            int isdir = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
            free(p);
            if (isdir != dirs_only)
                continue;
        }
        if (n == cap) {
            cap = cap ? cap * 2 : 32;
            *out = realloc(*out, sizeof(char *) * (size_t)cap);
        }
        (*out)[n++] = strdup(de->d_name);
    }
    closedir(d);
    if (n)
        qsort(*out, (size_t)n, sizeof(char *), name_cmp);
    return n;
}

static void names_free(char **v, int n)
{
    for (int i = 0; i < n; i++)
        free(v[i]);
    free(v);
}

static int ends_with(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && !strcmp(s + a - b, suf);
}

static char *json_file_str(const char *path, const char *key)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    char buf[8192];
    size_t len = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[len] = 0;
    cJSON *j = cJSON_Parse(buf);
    cJSON *v = cJSON_GetObjectItem(j, key);
    char *s = cJSON_IsString(v) ? strdup(v->valuestring) : NULL;
    cJSON_Delete(j);
    return s;
}

#define SCRAPER_MENU "Apps/Scraper/Menu"

static void build_time(void)
{
    row_pref(R_SWITCH, ICON_CLOCK + 1, "24-hour clock", PREF_CLOCK24, 1);
    row_pref(R_SWITCH, ICON_GLOBE + 1, "Network time", PREF_NTP, 1);
    Row *r = row_add(R_LINK, ICON_CALENDAR + 1, "Time zone");
    snprintf(r->value, sizeof r->value, "%s", sys.tz[0] ? sys.tz : "UTC");
    r->id = F_TZ;
    r->arg = strdup("");
}

static void build_tz(void)
{
    char *dir = strfmt("%s/%s", sys_path("/usr/share/zoneinfo"), fm.arg);
    char **v;
    int n = dir_names(dir, -1, &v);
    for (int i = 0; i < n; i++) {
        /* Region folders and zone files start upper case; posix/, right/ and the tables don't. */
        if (!isupper((unsigned char)v[i][0]) || strchr(v[i], '.'))
            continue;
        char *rel = fm.arg[0] ? strfmt("%s/%s", fm.arg, v[i]) : strdup(v[i]);
        char *p = strfmt("%s/%s", dir, v[i]);
        struct stat st;
        int isdir = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
        free(p);
        Row *r = row_add(isdir ? R_LINK : R_PICK, 0, v[i]);
        for (char *c = r->label; *c; c++)
            if (*c == '_') *c = ' ';
        r->id = F_TZ;
        r->arg = rel;
        r->checked = !isdir && !strcmp(rel, sys.tz);
    }
    names_free(v, n);
    free(dir);
}

static void build_lang(void)
{
    const char *dir = sys_path("/usr/trimui/res/lang");
    char **v;
    int n = dir_names(dir, 0, &v);
    for (int i = 0; i < n; i++) {
        if (!ends_with(v[i], ".lang"))
            continue;
        char *p = strfmt("%s/%s", dir, v[i]);
        char *name = json_file_str(p, "lang");
        free(p);
        /* The UI font has no CJK glyphs: name those languages in English. */
        static const char *const CJK[][2] = {{"ch.lang", "Chinese (Simplified)"}, {"cht.lang", "Chinese (Traditional)"},
                                             {"jp.lang", "Japanese"}, {"ko.lang", "Korean"}};
        for (size_t k = 0; k < sizeof CJK / sizeof CJK[0]; k++)
            if (!strcmp(v[i], CJK[k][0])) {
                free(name);
                name = strdup(CJK[k][1]);
            }
        Row *r = row_add(R_PICK, 0, name ? name : v[i]);
        r->arg = strdup(v[i]);
        r->checked = !strcmp(v[i], sys.lang);
        free(name);
    }
    names_free(v, n);
}

static void build_scraper(void)
{
    char cur[64], *dir, **v;
    Row *r = row_add(R_ACTION, ICON_SCAN + 1, "Scrape all");
    r->arg = strfmt("%s/" SCRAPER_MENU "/\xC2\xB0 Scrape all.launch", sd_root());
    scraper_get("Screenscraper_MediaType", cur, sizeof cur);
    r = row_add(R_LINK, ICON_IMAGE + 1, "Media type");
    r->id = F_MEDIA;
    snprintf(r->value, sizeof r->value, "%s", cur);
    dir = strfmt("%s/" SCRAPER_MENU "/Configuration##Media Type (value)", sd_root());
    int n = dir_names(dir, 0, &v);
    for (int i = 0; i < n; i++) {
        char *o = strchr(v[i], '('), *c = strrchr(v[i], ')');
        if (!strncmp(v[i], cur, strlen(cur)) && v[i][strlen(cur)] == ' ' && o && c > o)
            snprintf(r->value, sizeof r->value, "%.*s", (int)(c - o - 1), o + 1);
    }
    names_free(v, n);
    free(dir);
    scraper_get("Screenscraper_Region", cur, sizeof cur);
    r = row_add(R_LINK, ICON_GLOBE + 1, "Region");
    r->id = F_REGION;
    snprintf(r->value, sizeof r->value, "%s", cur);
    dir = strfmt("%s/" SCRAPER_MENU, sd_root());
    char **cont;
    int nc = dir_names(dir, 1, &cont);
    for (int k = 0; k < nc; k++) {
        if (strncmp(cont[k], "Region (value)##", 16))
            continue;
        char *sub = strfmt("%s/%s", dir, cont[k]);
        n = dir_names(sub, 0, &v);
        for (int i = 0; i < n; i++) {
            char *sep = strstr(v[i], " - ");
            if (sep && (size_t)(sep - v[i]) == strlen(cur) && !strncmp(v[i], cur, strlen(cur)))
                snprintf(r->value, sizeof r->value, "%.*s", (int)strcspn(sep + 3, "."), sep + 3);
        }
        names_free(v, n);
        free(sub);
    }
    names_free(cont, nc);
    free(dir);
    scraper_get("ScrapeInBackground", cur, sizeof cur);
    r = row_add(R_SWITCH, ICON_MOON + 1, "Scrape in background");
    r->src = SRC_SCRAPER;
    r->v = !strcmp(cur, "true");
    r->hi = 1;
    for (int i = 0; i < emus.n; i++) {
        const Emu *e = &emus.v[i];
        r = row_add(R_ACTION, ICON_GAMEPAD_2 + 1, e->label);
        r->arg = strdup(e->name);
        snprintf(r->value, sizeof r->value, "%d %s", e->count, e->count == 1 ? "game" : "games");
    }
}

static void build_media(void)
{
    char cur[64], **v;
    scraper_get("Screenscraper_MediaType", cur, sizeof cur);
    char *dir = strfmt("%s/" SCRAPER_MENU "/Configuration##Media Type (value)", sd_root());
    int n = dir_names(dir, 0, &v);
    for (int i = 0; i < n; i++) {
        char *o = strchr(v[i], '('), *c = strrchr(v[i], ')');
        if (!ends_with(v[i], ".sh") || !o || c < o)
            continue;
        char label[96];
        snprintf(label, sizeof label, "%.*s", (int)(c - o - 1), o + 1);
        Row *r = row_add(R_PICK, 0, label);
        r->arg = strndup(v[i], strcspn(v[i], " "));
        r->checked = !strcmp(r->arg, cur);
    }
    names_free(v, n);
    free(dir);
}

static int row_cmp(const void *a, const void *b) { return strcasecmp(((const Row *)a)->label, ((const Row *)b)->label); }

static void build_region(void)
{
    char cur[64], **cont, **v;
    scraper_get("Screenscraper_Region", cur, sizeof cur);
    char *dir = strfmt("%s/" SCRAPER_MENU, sd_root());
    int nc = dir_names(dir, 1, &cont);
    for (int k = 0; k < nc; k++) {
        if (strncmp(cont[k], "Region (value)##", 16))
            continue;
        char *sub = strfmt("%s/%s", dir, cont[k]);
        int n = dir_names(sub, 0, &v);
        for (int i = 0; i < n; i++) {
            char *sep = strstr(v[i], " - ");
            if (!sep || !ends_with(v[i], ".sh"))
                continue;
            char label[96];
            snprintf(label, sizeof label, "%.*s", (int)strcspn(sep + 3, "."), sep + 3);
            Row *r = row_add(R_PICK, 0, label);
            r->arg = strndup(v[i], (size_t)(sep - v[i]));
            r->checked = !strcmp(r->arg, cur);
        }
        names_free(v, n);
        free(sub);
    }
    names_free(cont, nc);
    free(dir);
    qsort(fm.v, (size_t)fm.n, sizeof(Row), row_cmp);
}

static void build_bootlogo(void)
{
    char *dir = strfmt("%s/Apps/BootLogo/Images_1280x720", sd_root()), **v;
    int n = dir_names(dir, 0, &v);
    for (int i = 0; i < n; i++) {
        if (!ends_with(v[i], ".bmp"))
            continue;
        char label[96];
        snprintf(label, sizeof label, "%.*s", (int)(strlen(v[i]) - 4), v[i]);
        Row *r = row_add(R_PICK, 0, !strncmp(label, "- ", 2) ? label + 2 : label);
        r->arg = strfmt("%s/%s", dir, v[i]);
        char *thumb = strfmt("%s/Apps/BootLogo/Thumbnails/%s.png", sd_root(), label);
        if (access(thumb, R_OK) == 0) {
            r->img = thumb;
        } else {
            free(thumb);
            r->img = strdup(r->arg);
        }
    }
    names_free(v, n);
    free(dir);
}

static const char *nas_arg_path(const char *arg, int *srv)
{
    *srv = atoi(arg);
    const char *p = strchr(arg, '|');
    return p ? p + 1 : "";
}

static void fmt_size(long long b, char *out, size_t n)
{
    if (b >= 1LL << 30) snprintf(out, n, "%.1f GB", (double)b / (1 << 30));
    else if (b >= 1LL << 20) snprintf(out, n, "%.0f MB", (double)b / (1 << 20));
    else if (b >= 1024) snprintf(out, n, "%.0f KB", (double)b / 1024);
    else snprintf(out, n, "%lld B", b);
}

static int nas_ent_cmp(const void *a, const void *b)
{
    const NasEntry *x = a, *y = b;
    if (x->dir != y->dir)
        return y->dir - x->dir;
    return strcasecmp(x->name, y->name);
}

static void build_nas(void)
{
    if (!nas_loaded) {
        nas_load();
        nas_loaded = 1;
    }
    for (int i = 0; i < nas_n; i++) {
        Row *r = row_add(R_LINK, ICON_HARD_DRIVE + 1, nas[i].name[0] ? nas[i].name : "Server");
        r->id = F_NAS_SERVER;
        r->arg = strfmt("%d", i);
        snprintf(r->value, sizeof r->value, "%s", NAS_TYPE_NAMES[nas[i].type == NAS_SMB]);
    }
    Row *r = row_add(R_ACTION, ICON_HARD_DRIVE + 1, "Add server");
    r->arg = strdup("@nasadd");
    NasJob j[6];
    int nj = nas_jobs(j, 6);
    for (int i = 0; i < nj; i++) {
        char v[96], a[32], b[32];
        fmt_size(j[i].done, a, sizeof a);
        fmt_size(j[i].size, b, sizeof b);
        if (j[i].state == 1) snprintf(v, sizeof v, "Done");
        else if (j[i].state == 2) snprintf(v, sizeof v, "Failed");
        else if (j[i].size > 0) snprintf(v, sizeof v, "%d%% of %s", (int)(j[i].done * 100 / j[i].size), b);
        else snprintf(v, sizeof v, "%s so far", a);
        row_info(ICON_DOWNLOAD + 1, j[i].name, v);
    }
}

static void build_nas_server(void)
{
    int s = atoi(fm.arg);
    if (s < 0 || s >= nas_n)
        return;
    NasServer *v = &nas[s];
    Row *r = row_add(R_LINK, ICON_FOLDER + 1, "Browse");
    r->id = F_NAS_BROWSE;
    r->arg = strfmt("%d|", s);
    r = row_add(R_CHOICE, ICON_SLIDERS + 1, "Protocol");
    r->src = SRC_NAS;
    r->id = s;
    r->v = v->type;
    r->opts = NAS_TYPES;
    r->optn = NAS_TYPE_NAMES;
    r->nopts = 2;
    static const IconId icons[] = {ICON_HARD_DRIVE, ICON_GLOBE, ICON_KEY_ROUND, ICON_LOCK};
    for (int f = 0; f < 4; f++) {
        r = row_add(R_ACTION, icons[f] + 1, NAS_FIELDS[f]);
        r->arg = strdup("@nasf");
        r->id = f;
        size_t cap;
        const char *val = nas_field(v, f, &cap);
        snprintf(r->value, sizeof r->value, "%.95s", !val[0] ? (f == 3 ? "None" : "Not set") : f == 3 ? "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2" : val);
    }
    r = row_add(R_ACTION, ICON_DELETE + 1, "Delete server");
    r->arg = strdup("@nasdel");
}

static void build_nas_browse(void)
{
    int s;
    const char *path = nas_arg_path(fm.arg, &s);
    if (s < 0 || s >= nas_n)
        return;
    if (strcmp(nas_key, fm.arg)) {
        free(nas_ents);
        nas_ents = NULL;
        nas_err[0] = 0;
        snprintf(nas_key, sizeof nas_key, "%s", fm.arg);
        nas_nents = nas_list(&nas[s], path, &nas_ents, nas_err, sizeof nas_err);
        if (nas_nents < 0) {
            nas_nents = 0;
            nas_key[0] = 0;   /* try again next time */
        } else {
            qsort(nas_ents, (size_t)nas_nents, sizeof *nas_ents, nas_ent_cmp);
        }
    }
    if (nas_err[0])
        row_info(ICON_INFO + 1, nas_err, "");
    for (int i = 0; i < nas_nents; i++) {
        const NasEntry *e = &nas_ents[i];
        Row *r;
        if (e->dir) {
            r = row_add(R_LINK, ICON_FOLDER + 1, e->name);
            r->id = F_NAS_BROWSE;
            r->arg = strfmt("%d|%s%s%s", s, path, path[0] ? "/" : "", e->name);
        } else {
            r = row_add(R_ACTION, ICON_DOWNLOAD + 1, e->name);
            r->arg = strdup("@nasget");
            r->id = i;
            fmt_size(e->size, r->value, sizeof r->value);
        }
    }
}

/* Systems that list this file; ones named like the remote folder come first. */
static void build_nas_dest(void)
{
    char parent[256] = "";
    const char *sl = strrchr(nas_pick.path, '/');
    if (sl) {
        const char *ps = sl;
        while (ps > nas_pick.path && ps[-1] != '/')
            ps--;
        snprintf(parent, sizeof parent, "%.*s", (int)(sl - ps), ps);
    }
    for (int pass = 0; pass < 3; pass++) {
        if (pass == 2 && fm.n > 0)
            break;   /* every system only when none lists this file type */
        for (int i = 0; i < emus.n; i++) {
            const Emu *e = &emus.v[i];
            if (!e->rompath)
                continue;
            const char *b = strrchr(e->rompath, '/');
            b = b ? b + 1 : e->rompath;
            int named = parent[0] && !strcasecmp(b, parent);
            int fits = e->exts && strcmp(e->exts, "||") && ext_ok(e->exts, nas_pick.name);
            if ((pass == 0 && !(fits && named)) || (pass == 1 && !(fits && !named)))
                continue;
            Row *r = row_add(R_PICK, ICON_GAMEPAD_2 + 1, e->label);
            r->arg = strdup(e->rompath);
            snprintf(r->value, sizeof r->value, "%.95s", b);
        }
    }
}

static void form_build(int keep)
{
    int old_n = fm.n;
    Spring old[64];
    for (int i = 0; i < old_n && i < 64; i++)
        old[i] = fm.v[i].s;
    rows_free();
    fm.art = fm.form == F_BOOTLOGO;
    switch (fm.form) {
    case F_DISPLAY:
        for (int i = 0; i < DISP_COUNT; i++) {
            Row *r = row_add(R_SLIDER, DISP_ICONS[i] + 1, DISP_NAMES[i]);
            r->src = SRC_DISP;
            r->id = i;
            r->v = sys.disp[i];
            r->lo = DISP_MIN[i];
            r->hi = DISP_MAX[i];
            r->step = 1;
        }
        {
            Row *r = row_pref(R_CHOICE, ICON_MOON + 1, "Sleep", PREF_DIMTIME, 1);
            r->opts = DIM_OPTS;
            r->optn = DIM_NAMES;
            r->nopts = (int)(sizeof DIM_OPTS / sizeof DIM_OPTS[0]);
        }
        row_pref(R_SWITCH, ICON_LIGHTBULB + 1, "LED", PREF_LED_ON, 1);
        if (sys.pref[PREF_LED_ON])
            row_pref(R_SLIDER, ICON_SUN + 1, "LED brightness", PREF_LED, 1);
        break;
    case F_SOUND:
        row_pref(R_SLIDER, ICON_VOLUME + 1, "Volume", PREF_VOLUME, 1);
        row_pref(R_SLIDER, ICON_VIBRATE + 1, "Rumble", PREF_RUMBLE, 1);
        row_pref(R_SWITCH, ICON_KEYTONE + 1, "Key tone", PREF_KEYTONE, 1);
        row_pref(R_SWITCH, ICON_VIBRATE + 1, "Haptics", PREF_HAPTICS, 1);
        break;
    case F_CONTROLS:
        row_pref(R_SLIDER, ICON_JOYSTICK + 1, "Stick dead zone", PREF_DEADZONE, 5);
        row_pref(R_SLIDER, ICON_GAUGE + 1, "Stick sensitivity", PREF_SENSITIVITY, 10);
        {
            int on[24];
            fn_n = fn_actions(fn_name, fn_file, on, 24);
            for (int i = 0; i < fn_n; i++) {
                char label[96];
                snprintf(label, sizeof label, "FN switch: %.47s", fn_name[i]);
                Row *r = row_add(R_SWITCH, ICON_KEYBOARD + 1, label);
                r->src = SRC_FN;
                r->id = i;
                r->v = on[i];
                r->hi = 1;
                r->step = 1;
            }
        }
        break;
    case F_NAS: build_nas(); break;
    case F_NAS_SERVER: build_nas_server(); break;
    case F_NAS_BROWSE: build_nas_browse(); break;
    case F_NAS_DEST: build_nas_dest(); break;
    case F_TIME: build_time(); break;
    case F_TZ: build_tz(); break;
    case F_HOTSPOT: {
        row_pref(R_SWITCH, ICON_RADIO_TOWER + 1, "Hotspot", PREF_HOSTAP, 1);
        char ssid[64], psk[64];
        hostap_info(ssid, sizeof ssid, psk, sizeof psk);
        row_info(ICON_WIFI + 1, "Network", ssid);
        row_info(ICON_KEY_ROUND + 1, "Password", psk);
        if (sys.pref[PREF_HOSTAP])
            row_info(ICON_GLOBE + 1, "IP address", "192.168.0.18");
        break;
    }
    case F_SSH:
        row_pref(R_SWITCH, ICON_TERMINAL + 1, "SSH", PREF_SSH, 1);
        if (sys.pref[PREF_SSH])
            row_info(ICON_GLOBE + 1, "Address", wifi_connected() ? sys.wifi_ip : "Not connected");
        {
            char pw[64];
            ssh_root_password(pw, sizeof pw);
            row_info(ICON_LOCK + 1, "Root password", pw);
            if (strcmp(pw, "1234")) {
                Row *r = row_add(R_ACTION, ICON_KEY_ROUND + 1, "Set root password to 1234");
                r->arg = strdup("@rootpw");
            }
        }
        break;
    case F_MAC: {
        char cur[32], cl[32];
        wifi_mac(cur, sizeof cur);
        int on = wifi_mac_cloned(cl, sizeof cl);
        row_info(ICON_WIFI + 1, "Current MAC", cur[0] ? cur : "Unavailable");
        row_info(ICON_INFO + 1, "Status", on ? "Cloned" : "Real MAC");
        Row *r = row_add(R_ACTION, ICON_KEY_ROUND + 1, on ? "Change cloned MAC" : "Clone a MAC");
        r->arg = strdup("@maccl");
        if (on) {
            r = row_add(R_ACTION, ICON_ROTATE_CCW + 1, "Restore real MAC");
            r->arg = strdup("@macrestore");
        }
        break;
    }
    case F_ABOUT: {
        char label[12][32], value[12][96];
        static const IconId icons[] = {ICON_INFO, ICON_INFO, ICON_INFO, ICON_SMARTPHONE, ICON_INFO, ICON_CPU, ICON_MEMORY, ICON_HARD_DRIVE, ICON_WIFI, ICON_TERMINAL};
        int n = sys_about(label, value, 12);
        for (int i = 0; i < n; i++)
            row_info(i < (int)(sizeof icons / sizeof icons[0]) ? (int)icons[i] + 1 : 0, label[i], value[i]);
        break;
    }
    case F_LANG: build_lang(); break;
    case F_SCRAPER: build_scraper(); break;
    case F_MEDIA: build_media(); break;
    case F_REGION: build_region(); break;
    case F_BOOTLOGO: build_bootlogo(); break;
    default: break;
    }
    for (int i = 0; i < fm.n; i++) {
        Row *r = &fm.v[i];
        float t = r->kind == R_SWITCH ? (float)r->v : (float)r->v;
        if (keep && fm.n == old_n && i < 64) {
            r->s = old[i];
            spring_set(&r->s, t);
        } else {
            spring_snap(&r->s, t);
        }
    }
    pg.list.n = fm.n;
    if (pg.list.focus >= fm.n)
        pg.list.focus = fm.n > 0 ? fm.n - 1 : 0;
    list_follow(&pg.list, list_vis());
}

static void form_enter(int form, const char *arg, int focus)
{
    fm.form = form;
    snprintf(fm.arg, sizeof fm.arg, "%s", arg ? arg : "");
    fm.n = 0;
    form_build(0);
    list_init(&pg.list, fm.n);
    pg.list.focus = focus >= 0 && focus < fm.n ? focus : 0;
    for (int i = 0; focus < 0 && i < fm.n; i++)
        if (fm.v[i].checked)
            pg.list.focus = i;
    list_follow(&pg.list, list_vis());
    spring_snap(&pg.list.fy, (float)pg.list.focus);
    spring_snap(&pg.list.scroll, pg.list.scroll.target);
}

static void page_open(int page, Uint32 now);

static void form_open(int form, Uint32 now)
{
    fdepth = 0;
    page_open(PAGE_FORM, now);
    form_enter(form, "", -1);
}

static void form_push(int form, const char *arg)
{
    if (fdepth < (int)(sizeof fstack / sizeof fstack[0])) {
        fstack[fdepth].form = fm.form;
        fstack[fdepth].focus = pg.list.focus;
        snprintf(fstack[fdepth].arg, sizeof fstack[fdepth].arg, "%s", fm.arg);
        fdepth++;
    }
    form_enter(form, arg, -1);
}

static int form_pop(void)
{
    if (fdepth == 0)
        return 0;
    fdepth--;
    form_enter(fstack[fdepth].form, fstack[fdepth].arg, fstack[fdepth].focus);
    return 1;
}

static int row_apply(Row *r, int v)
{
    int rc = 0;
    char b[8];
    switch (r->src) {
    case SRC_PREF:
        rc = pref_set(r->id, v, sysmsg, sizeof sysmsg);
        if (rc == 0 && r->id == PREF_DEADZONE)
            input_set_deadzone(v);
        break;
    case SRC_DISP:
        rc = disp_set(r->id, v, sysmsg, sizeof sysmsg);
        break;
    case SRC_NAS:
        nas[r->id].type = v;
        nas_key[0] = 0;
        if ((rc = nas_save()) != 0)
            snprintf(sysmsg, sizeof sysmsg, "Could not save the server list");
        break;
    case SRC_FN:
        rc = r->id < fn_n ? fn_set(fn_file[r->id], v, sysmsg, sizeof sysmsg) : -1;
        break;
    case SRC_SCRAPER:
        snprintf(b, sizeof b, "%s", v ? "true" : "false");
        if ((rc = scraper_set("ScrapeInBackground", b)) != 0)
            snprintf(sysmsg, sizeof sysmsg, "Could not save the scraper settings");
        break;
    default: break;
    }
    return rc;
}

static void row_pick(Row *r, Uint32 now)
{
    int rc = 0;
    switch (fm.form) {
    case F_TZ: rc = tz_set(r->arg, sysmsg, sizeof sysmsg); break;
    case F_LANG: rc = lang_set(r->arg, sysmsg, sizeof sysmsg); break;
    case F_MEDIA: case F_REGION:
        rc = scraper_set(fm.form == F_MEDIA ? "Screenscraper_MediaType" : "Screenscraper_Region", r->arg);
        if (rc != 0)
            snprintf(sysmsg, sizeof sysmsg, "Could not save the scraper settings");
        break;
    case F_NAS_DEST: {
        char *dest = strfmt("%s/%s", r->arg, nas_pick.name);
        struct stat sb;
        if (stat(dest, &sb) == 0) {
            snprintf(sysmsg, sizeof sysmsg, "%.100s is already in that folder", nas_pick.name);
            rc = -1;
        } else {
            mkdir(r->arg, 0755);
            rc = nas_download(&nas[nas_pick.srv], nas_pick.path, nas_pick.size, dest, sysmsg, sizeof sysmsg);
        }
        free(dest);
        if (rc == 0) {
            snprintf(sysmsg, sizeof sysmsg, "Downloading %.120s", nas_pick.name);
            show_toast(sysmsg, now);
            form_pop();
            form_build(1);
            return;
        }
        break;
    }
    case F_BOOTLOGO: {
        char *script = strfmt("%s/Emus/_BootLogo/launch.sh", sd_root());
        rc = launch_tool(script, r->arg);
        free(script);
        if (rc == 0) {
            start_exit();
            return;
        }
        snprintf(sysmsg, sizeof sysmsg, "Could not start flashing");
        break;
    }
    default: break;
    }
    if (rc != 0) {
        show_toast(sysmsg, now);
        return;
    }
    if (fm.form == F_TZ || fm.form == F_MEDIA || fm.form == F_REGION) {
        form_pop();
        if (fm.form == F_TZ)
            while (form_pop() && fm.form == F_TZ) {}
        form_build(1);
    } else {
        form_build(1);
    }
}

static void nas_action(const Row *r, Uint32 now)
{
    static Uint32 del_armed;
    int s = atoi(fm.arg);
    if (!strcmp(r->arg, "@nasadd")) {
        if (nas_n >= NAS_MAX) {
            show_toast("You can add up to 16 servers", now);
            return;
        }
        NasServer *v = &nas[nas_n];
        memset(v, 0, sizeof *v);
        v->type = NAS_WEBDAV;
        snprintf(v->name, sizeof v->name, "Server %d", nas_n + 1);
        nas_n++;
        if (nas_save() != 0)
            show_toast("Could not save the server list", now);
        char a[16];
        snprintf(a, sizeof a, "%d", nas_n - 1);
        form_push(F_NAS_SERVER, a);
    } else if (!strcmp(r->arg, "@nasf")) {
        nas_edit_open(s, r->id);
    } else if (!strcmp(r->arg, "@nasdel")) {
        if (s < 0 || s >= nas_n)
            return;
        if (!del_armed || now - del_armed > 3000) {
            del_armed = now;
            show_toast("Press A again to delete this server", now);
            return;
        }
        del_armed = 0;
        memmove(&nas[s], &nas[s + 1], sizeof nas[0] * (size_t)(nas_n - s - 1));
        nas_n--;
        nas_key[0] = 0;
        if (nas_save() != 0)
            show_toast("Could not save the server list", now);
        form_pop();
        form_build(1);
    } else if (!strcmp(r->arg, "@nasget") && r->id < nas_nents) {
        const char *path = nas_arg_path(fm.arg, &nas_pick.srv);
        const NasEntry *e = &nas_ents[r->id];
        snprintf(nas_pick.path, sizeof nas_pick.path, "%s%s%s", path, path[0] ? "/" : "", e->name);
        snprintf(nas_pick.name, sizeof nas_pick.name, "%s", e->name);
        nas_pick.size = e->size;
        form_push(F_NAS_DEST, "");
    }
}

static void form_handle(Button b, Uint32 now)
{
    if (fm.n == 0 && b != PAD_B && b != PAD_L && b != PAD_R)
        return;
    int f = pg.list.focus;
    Row *r = fm.n ? &fm.v[f] : NULL;
    switch (b) {
    case PAD_UP: list_move(&pg.list, -1, list_vis()); break;
    case PAD_DOWN: list_move(&pg.list, 1, list_vis()); break;
    case PAD_B:
        if (!form_pop())
            page_close(now);
        break;
    case PAD_L: case PAD_R:
        page_close(now);
        set_tab(tab + (b == PAD_R ? 1 : -1));
        break;
    case PAD_LEFT: case PAD_RIGHT: {
        int d = b == PAD_RIGHT ? 1 : -1, v;
        if (r->kind == R_SLIDER) {
            v = r->v + d * r->step;
            v = v < r->lo ? r->lo : v > r->hi ? r->hi : v;
        } else if (r->kind == R_SWITCH) {
            v = d > 0;
        } else if (r->kind == R_CHOICE) {
            int k = 0;
            while (k < r->nopts && r->opts[k] != r->v) k++;
            k = k >= r->nopts ? 0 : k + d;
            if (k < 0 || k >= r->nopts)
                break;
            v = r->opts[k];
        } else {
            break;
        }
        if (v != r->v) {
            if (row_apply(r, v) != 0)
                show_toast(sysmsg, now);
            form_build(1);
        }
        break;
    }
    case PAD_A:
        if (r->kind == R_SWITCH) {
            if (row_apply(r, !r->v) != 0)
                show_toast(sysmsg, now);
            form_build(1);
        } else if (r->kind == R_CHOICE) {
            int k = 0;
            while (k < r->nopts && r->opts[k] != r->v) k++;
            if (row_apply(r, r->opts[(k + 1) % r->nopts]) != 0)
                show_toast(sysmsg, now);
            form_build(1);
        } else if (r->kind == R_PICK) {
            if (!r->checked || fm.form == F_BOOTLOGO)
                row_pick(r, now);
        } else if (r->kind == R_LINK) {
            form_push(r->id, r->arg);
        } else if (r->kind == R_ACTION && r->arg && !strcmp(r->arg, "@rootpw")) {
            if (ssh_set_root_password(sysmsg, sizeof sysmsg) != 0)
                show_toast(sysmsg, now);
            else
                show_toast("Root password is now 1234", now);
            form_build(1);
        } else if (r->kind == R_ACTION && r->arg && !strcmp(r->arg, "@maccl")) {
            mac_edit_open();
        } else if (r->kind == R_ACTION && r->arg && !strcmp(r->arg, "@macrestore")) {
            if (wifi_mac_restore(sysmsg, sizeof sysmsg) != 0)
                show_toast(sysmsg, now);
            else
                show_toast("Wi-Fi is reconnecting with the real MAC", now);
            form_build(1);
        } else if (r->kind == R_ACTION && r->arg && !strncmp(r->arg, "@nas", 4)) {
            nas_action(r, now);
        } else if (r->kind == R_ACTION) {
            char *script = strfmt("%s/Emus/_Scraper/screenscraper.sh", sd_root());
            int rc = launch_tool(script, r->arg);
            free(script);
            if (rc == 0)
                start_exit();
            else
                show_toast("Could not start scraping", now);
        }
        break;
    default: break;
    }
}

static void page_handle(Button b, Uint32 now)
{
    if (pg.page == PAGE_FORM) {
        form_handle(b, now);
        return;
    }
    int f = pg.list.focus;
    switch (b) {
    case PAD_UP: list_move(&pg.list, -1, list_vis()); break;
    case PAD_DOWN: list_move(&pg.list, 1, list_vis()); break;
    case PAD_B: page_close(now); break;
    case PAD_L: case PAD_R:
        page_close(now);
        set_tab(tab + (b == PAD_R ? 1 : -1));
        break;
    case PAD_LEFT: case PAD_RIGHT:
        break;
    case PAD_Y:
        if (pg.page == PAGE_WIFI && sys.wifi_ready)
            sys_result(wifi_scan(sysmsg, sizeof sysmsg), now);
        else if (pg.page == PAGE_BT && sys.bt_ready)
            sys_result(bt_scan(!sys.bt_scanning, sysmsg, sizeof sysmsg), now);
        break;
    case PAD_X:
        if (pg.page == PAGE_WIFI && f > 0 && sys.nets[f - 1].saved)
            sys_result(wifi_forget(&sys.nets[f - 1], sysmsg, sizeof sysmsg), now);
        else if (pg.page == PAGE_BT && f > 0 && sys.devs[f - 1].paired)
            sys_result(bt_forget(&sys.devs[f - 1], sysmsg, sizeof sysmsg), now);
        page_sync("");
        break;
    case PAD_A:
        if (f == 0) {
            if (pg.page == PAGE_WIFI)
                sys_result(wifi_set_enabled(!sys.wifi_on, sysmsg, sizeof sysmsg), now);
            else {
                pg.autoscan = !sys.bt_on;
                sys_result(bt_set_enabled(!sys.bt_on, sysmsg, sizeof sysmsg), now);
            }
            page_sync("");
        } else if (pg.page == PAGE_WIFI) {
            const WifiNet *net = &sys.nets[f - 1];
            if (net->current)
                break;
            if (net->secure && !net->saved)
                pw_open(net);
            else
                sys_result(wifi_join(net, NULL, sysmsg, sizeof sysmsg), now);
        } else if (!sys.devs[f - 1].connected) {
            sys_result(bt_connect(&sys.devs[f - 1], sysmsg, sizeof sysmsg), now);
        }
        break;
    default: break;
    }
}

/* Once a second: announces finished downloads and refreshes the NAS page. */
static void nas_tick(Uint32 now)
{
    static Uint32 last;
    static char old[64][32];
    static int nold, primed;
    if (now - last < 1000)
        return;
    last = now;
    NasJob j[32];
    int n = nas_jobs(j, 32), running = 0;
    for (int i = 0; i < n; i++) {
        if (j[i].state == 0) {
            running = 1;
            continue;
        }
        int known = 0;
        for (int k = 0; k < nold && !known; k++)
            known = !strcmp(old[k], j[i].id);
        if (known)
            continue;
        if (nold < 64)
            snprintf(old[nold++], sizeof old[0], "%s", j[i].id);
        if (primed) {
            snprintf(sysmsg, sizeof sysmsg, j[i].state == 1 ? "Downloaded %.120s" : "Download failed: %.110s", j[i].name);
            show_toast(sysmsg, now);
            sysmsg[0] = 0;
            running = 1;
        }
    }
    primed = 1;
    if (running && pg.page == PAGE_FORM && fm.form == F_NAS && !pw.open) {
        form_build(1);
        dirty = 1;
    }
}

/* Reads whatever the settings backends have sent; never blocks. */
static void sys_pump(struct pollfd *pf, int n, Uint32 now)
{
    char key[64];
    page_key(key, sizeof key);
    if (sys_dispatch(pf, n, sysmsg, sizeof sysmsg)) {
        page_sync(key);
        dirty = 1;
    }
    if (sysmsg[0])
        show_toast(sysmsg, now);
}

static void handle(Button b, Uint32 now)
{
    if (exiting)
        return;
    dirty = 1;
    if (sheet.open) {
        sheet_handle(b, now);
        return;
    }
    if (search.open) {
        search_handle(b, now);
        return;
    }
    if (pw.open) {
        pw_handle(b, now);
        return;
    }
    if (pg.open) {
        page_handle(b, now);
        return;
    }
    ItemList *items = NULL;
    List *l = cur_list(&items);
    Grid *g = cur_grid();
    switch (b) {
    case PAD_L: set_tab(tab - 1); break;
    case PAD_R: set_tab(tab + 1); break;
    case PAD_UP:
        l ? list_move(l, -1, list_vis()) : g ? grid_move(g, 0, -1) : 0;
        break;
    case PAD_DOWN:
        l ? list_move(l, 1, list_vis()) : g ? grid_move(g, 0, 1) : 0;
        break;
    case PAD_LEFT:
        l ? list_move(l, -list_vis() + 1, list_vis()) : g ? grid_move(g, -1, 0) : 0;
        break;
    case PAD_RIGHT:
        l ? list_move(l, list_vis() - 1, list_vis()) : g ? grid_move(g, 1, 0) : 0;
        break;
    case PAD_A: activate(now); break;
    case PAD_Y: toggle_favourite(now); break;
    case PAD_X: sheet_open(now); break;
    case PAD_SELECT: search_open(now); break;
    case PAD_START:
        if (tab == TAB_GAMES && depth > 0) {
            Level *lv = &stack[depth - 1];
            const char *cur = lv->items.n ? lv->items.v[lv->list.focus].path : NULL;
            sort_played = !sort_played;
            items_sort(&lv->items);
            for (int i = 0; cur && i < lv->items.n; i++)
                if (lv->items.v[i].path == cur)
                    lv->list.focus = i;
            list_follow(&lv->list, list_vis());
            show_toast(sort_played ? "Sorted by most played" : "Sorted by name", now);
        }
        break;
    case PAD_B:
        if (tab == TAB_GAMES && depth > 0)
            pop_folder();
        else if (tab == TAB_SETTINGS && tdepth > 0)
            tools_pop();
        break;
    default: break;
    }
    dirty = 1;
}

/* ---------- drawing ---------- */

static const char *item_art(const Item *it)
{
    ImgState st;
    int w, h;
    if (it->img) {
        image_get(it->img, &w, &h, &st);
        if (st != IMG_MISSING)
            return it->img;
    }
    const Emu *e = emu_for_rom(&emus, it->path);
    return e ? e->icon : NULL;
}

static void art_show(const char *path)
{
    if ((!path && !art_cur.path) || (path && art_cur.path && !strcmp(path, art_cur.path)))
        return;
    free(art_prev.path);
    art_prev = art_cur;
    spring_set(&art_prev.a, 0);
    art_cur.path = path ? strdup(path) : NULL;
    spring_snap(&art_cur.a, 0);
    spring_set(&art_cur.a, 1);
}

static void draw_art_layer(Art *a, SDL_FRect box)
{
    if (!a->path || a->a.x <= 0)
        return;
    ImgState st;
    int w, h;
    SDL_Texture *t = image_get(a->path, &w, &h, &st);
    if (st == IMG_PENDING && a == &art_cur)
        spring_snap(&a->a, 0);  /* start the fade once the picture is there */
    if (st == IMG_PENDING && a == &art_cur)
        spring_set(&a->a, 1);
    if (t)
        draw_image_fit(t, w, h, box, a->a.x * ga);
}

static void draw_art_panel(const Item *it)
{
    SDL_FRect box = {ART_X + gx, CONTENT_Y, ART_W, ART_W - 64};
    fill_rrect(box.x, box.y, box.w, box.h, 24, CA(C_CARD));
    SDL_FRect inner = {box.x + 20, box.y + 20, box.w - 40, box.h - 40};
    art_show(it ? item_art(it) : NULL);
    draw_art_layer(&art_prev, inner);
    draw_art_layer(&art_cur, inner);
    if (!it)
        return;
    draw_text(F_BODY_BOLD, it->label, box.x + 4, box.y + box.h + 20, CA(C_LABEL), ALIGN_LEFT, ART_W - 8);
    float y = box.y + box.h + 58;
    if (it->sublabel && *it->sublabel) {
        draw_text(F_SMALL, it->sublabel, box.x + 4, y, CA(C_SECOND), ALIGN_LEFT, ART_W - 8);
        y += font_height(F_SMALL) + 6;
    }
    long played = it->is_dir || tab == TAB_SETTINGS ? 0 : playtime_get(it->path);
    if (played > 0) {
        char b[48];
        fmt_played(played, b, sizeof b);
        draw_text(F_SMALL, b, box.x + 4, y, CA(C_TER), ALIGN_LEFT, ART_W - 8);
    }
}

static void draw_list(List *l, const ItemList *items, float w, int with_art)
{
    float x = MARGIN + gx;
    int vis = list_vis();
    SDL_Rect clip = {0, CONTENT_Y - 8, W, CONTENT_H + 16};
    SDL_RenderSetClipRect(R, &clip);
    float hy = CONTENT_Y + (l->fy.x - l->scroll.x) * ROW_H;
    if (items->n > 0)
        fill_rrect(x, hy + 4, w, ROW_H - 8, 16, CA(C_ROW_F));
    int first = (int)l->scroll.x;
    for (int i = first; i < items->n && i <= first + vis + 1; i++) {
        const Item *it = &items->v[i];
        float y = CONTENT_Y + (i - l->scroll.x) * ROW_H;
        float near = clampf(1 - fabsf((float)i - l->fy.x), 0, 1);
        Col c = col_mix(C_SECOND, C_LABEL, near);
        float text_w = w - 40, right = x + w - 20;
        if (!it->is_dir && is_fav(it->path)) {
            draw_icon(ICON_STAR, right - ICON_SM, y + (ROW_H - ICON_SM) / 2.0f, ICON_SM, CA(C_STAR));
            right -= 30;
            text_w -= 30;
        }
        if (it->is_dir) {
            draw_icon(ICON_CHEVRON_RIGHT, x + w - 16 - ICON_SM, y + (ROW_H - ICON_SM) / 2.0f, ICON_SM, CA(C_TER));
            text_w -= 30;
        } else if (it->sublabel && !with_art) {
            int sw = text_width(F_SMALL, it->sublabel);
            draw_text(F_SMALL, it->sublabel, right, y + (ROW_H - font_height(F_SMALL)) / 2.0f, CA(C_TER), ALIGN_RIGHT, 0);
            text_w -= sw + 24;
        }
        float tx = x + 20;
        if (it->icon) {
            draw_icon((IconId)(it->icon - 1), tx, y + (ROW_H - ICON_SM) / 2.0f, ICON_SM, CA(c));
            tx += ICON_SM + 16;
            text_w -= ICON_SM + 16;
        }
        draw_text(F_BODY, it->label, tx, y + (ROW_H - font_height(F_BODY)) / 2.0f, CA(c), ALIGN_LEFT, (int)text_w);
    }
    SDL_RenderSetClipRect(R, NULL);
}

static void draw_card(Grid *g, int i, const char *label, const char *icon, int glyph)
{
    const float pitch_x = (W - 2.0f * MARGIN) / GRID_COLS;
    int row = i / GRID_COLS, col = i % GRID_COLS;
    float p = g->pop[i].x;
    float s = 1 + 0.08f * p;
    float size = CARD * s;
    float cx = MARGIN + gx + col * pitch_x + pitch_x / 2;
    float cy = CONTENT_Y + grid_off(g) + (row - g->scroll.x) * GRID_PITCH_Y + CARD / 2.0f;
    fill_rrect(cx - size / 2, cy - size / 2, size, size, 32 * s, CA(col_mix(C_CARD, C_CARD_F, clampf(p, 0, 1))));
    Col c = col_mix(C_SECOND, C_LABEL, clampf(p, 0, 1));
    ImgState st = IMG_READY;
    int w = 0, h = 0;
    SDL_Texture *t = glyph >= 0 ? NULL : image_get(icon, &w, &h, &st);
    if (glyph >= 0) {
        draw_icon((IconId)glyph, cx - ICON_LG / 2.0f, cy - ICON_LG / 2.0f, ICON_LG, CA(c));
    } else if (t) {
        float in = size * 0.70f;
        SDL_FRect box = {cx - in / 2, cy - in / 2, in, in};
        draw_image_fit(t, w, h, box, ga);
    } else if (st == IMG_MISSING) {
        draw_text(F_BODY_BOLD, label, cx, cy - font_height(F_BODY_BOLD) / 2.0f, CA(C_SECOND), ALIGN_CENTER, (int)(size - 24));
    }
    draw_text(F_CARD, label, cx, cy + size / 2 + 10, CA(c), ALIGN_CENTER, (int)pitch_x - 12);
}

/* Last game: box art, name, system and play time. A starts it again. */
static void draw_continue(Grid *g)
{
    const Item *it = &recents.v[0];
    float p = clampf(cont_pop.x, 0, 1);
    float x = MARGIN + gx, y = CONTENT_Y - g->scroll.x * GRID_PITCH_Y, w = W - 2.0f * MARGIN;
    if (y + CONT_H < CONTENT_Y - 24)
        return;
    fill_rrect(x, y, w, CONT_H, 24, CA(col_mix(C_CARD, C_CARD_F, p)));
    float art = CONT_H - 24;
    SDL_FRect box = {x + 12, y + 12, art * 1.4f, art};
    const char *img = item_art(it);
    ImgState st;
    int iw = 0, ih = 0;
    SDL_Texture *t = img ? image_get(img, &iw, &ih, &st) : NULL;
    if (t)
        draw_image_fit(t, iw, ih, box, ga);
    else
        draw_icon(ICON_GAMEPAD_2, box.x + (box.w - ICON_LG) / 2, box.y + (box.h - ICON_LG) / 2, ICON_LG, CA(C_TER));
    float tx = box.x + box.w + 20, tw = w - (tx - x) - 140;
    float hs = (float)font_height(F_SMALL), hb = (float)font_height(F_BODY_BOLD);
    float ty = y + (CONT_H - hs * 2 - hb - 8) / 2;
    draw_text(F_SMALL, "Continue", tx, ty, CA(C_SECOND), ALIGN_LEFT, (int)tw);
    draw_text(F_BODY_BOLD, it->label, tx, ty + hs + 4, CA(C_LABEL), ALIGN_LEFT, (int)tw);
    char sub[160], played[48] = "";
    long secs = playtime_get(it->path);
    if (secs > 0)
        fmt_played(secs, played, sizeof played);
    snprintf(sub, sizeof sub, "%s%s%s", it->sublabel ? it->sublabel : "",
             it->sublabel && *played ? "  ·  " : "", played);
    draw_text(F_SMALL, sub, tx, ty + hs + hb + 8, CA(C_TER), ALIGN_LEFT, (int)tw);
    Col c = col_mix(C_SECOND, C_LABEL, p);
    draw_icon(ICON_CHEVRON_RIGHT, x + w - 24 - ICON_SM, y + (CONT_H - ICON_SM) / 2.0f, ICON_SM, CA(c));
}

static void draw_grid(Grid *g, int games)
{
    SDL_Rect clip = {0, CONTENT_Y - 24, W, CONTENT_H + 40};
    SDL_RenderSetClipRect(R, &clip);
    if (games && has_continue())
        draw_continue(g);
    int first = (int)g->scroll.x * GRID_COLS;
    int last = first + (CONTENT_H / GRID_PITCH_Y + 3) * GRID_COLS;
    for (int pass = 0; pass < 2; pass++)
        for (int i = first; i < g->n && i < last; i++) {
            /* The focused card is drawn last so its larger size overlaps neighbours. */
            if ((i == g->focus) != pass)
                continue;
            if (games)
                draw_card(g, i, emus.v[i].label, emus.v[i].icon, -1);
            else
                draw_card(g, i, apps.v[i].label, NULL, (int)app_icon(apps.v[i].path));
        }
    SDL_RenderSetClipRect(R, NULL);
}

static void draw_hint(float *x, const char *btn, const char *label)
{
    float lw = (float)text_width(F_SMALL, label);
    *x -= lw;
    draw_text(F_SMALL, label, *x, 676, CA(C_SECOND), ALIGN_LEFT, 0);
    float bw = (float)text_width(F_SMALL, btn) + 14;
    if (bw < 28) bw = 28;
    *x -= bw + 8;
    fill_rrect(*x, 676 + font_height(F_SMALL) / 2.0f - 14, bw, 28, 14, CA(C_CARD_F));
    draw_text(F_SMALL, btn, *x + bw / 2, 676, CA(C_LABEL), ALIGN_CENTER, 0);
    *x -= 28;
}

static void draw_status(void)
{
    char buf[48];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(buf, sizeof buf, sys.pref[PREF_CLOCK24] ? "%H:%M" : "%l:%M %p", &tm);
    if (buf[0] == ' ')
        memmove(buf, buf + 1, strlen(buf));
    float x = W - MARGIN;
    FILE *f = fopen("/sys/class/power_supply/axp2202-battery/capacity", "r");
    int cap = -1;
    if (f) {
        if (fscanf(f, "%d", &cap) != 1)
            cap = -1;
        fclose(f);
    }
    float iy = 48 - ICON_SM / 2.0f, ty = 48 - font_height(F_SMALL) / 2.0f;
    if (cap >= 0) {
        char st[16] = "";
        f = fopen("/sys/class/power_supply/axp2202-battery/status", "r");
        if (f) {
            if (!fgets(st, sizeof st, f))
                st[0] = 0;
            fclose(f);
        }
        IconId bi = !strncmp(st, "Charging", 8) ? ICON_BATTERY_CHARGING : cap >= 70 ? ICON_BATTERY_FULL
                  : cap >= 30 ? ICON_BATTERY_MEDIUM : ICON_BATTERY_LOW;
        char b[16];
        snprintf(b, sizeof b, "%d%%", cap);
        draw_text(F_SMALL, b, x, ty, C_SECOND, ALIGN_RIGHT, 0);
        x -= text_width(F_SMALL, b) + 6 + ICON_SM;
        draw_icon(bi, x, iy, ICON_SM, C_SECOND);
        x -= 16;
    }
    if (sys.bt_on) {
        int conn = 0;
        for (int i = 0; i < sys.ndevs; i++)
            conn |= sys.devs[i].connected;
        x -= ICON_SM;
        draw_icon(conn ? ICON_BLUETOOTH_CONNECTED : ICON_BLUETOOTH, x, iy, ICON_SM, C_SECOND);
        x -= 12;
    }
    if (sys.wifi_on) {
        x -= ICON_SM;
        draw_icon(sys.wifi_ip[0] ? ICON_WIFI : ICON_WIFI_ZERO, x, iy, ICON_SM, C_SECOND);
        x -= 16;
    }
    draw_text(F_SMALL, buf, x, ty, C_SECOND, ALIGN_RIGHT, 0);
}

static void draw_tabs(void)
{
    float total = tabs_total();
    float x = tabs_x(), x0 = x;
    fill_rrect(x - 6, 22, total + 12, 52, 26, C_TRACK);
    fill_rrect(pill_x.x, 28, pill_w.x, 40, 20, C_PILL);
    for (int i = 0; i < TAB_COUNT; i++) {
        float w = tab_w(i);
        /* Text over the moving pill turns dark as the pill passes under it. */
        float over = clampf(1 - fabsf((x - pill_x.x) / w), 0, 1);
        Col c = col_mix(C_SECOND, C_PILL_TEXT, over);
        float ix = x + TAB_PAD / 2.0f;
        draw_icon(TAB_ICONS[i], ix, 48 - ICON_SM / 2.0f, ICON_SM, c);
        draw_text(F_TAB, TAB_NAMES[i], ix + ICON_SM + TAB_ICON_GAP, 48 - font_height(F_TAB) / 2.0f, c, ALIGN_LEFT, 0);
        x += w + TAB_GAP;
    }
    /* Shoulder hints sit on either side of the tab bar, like the buttons. */
    float lx = x0 - 6 - 12 - 36, rx = x0 + total + 6 + 12;
    fill_rrect(lx, 30, 36, 36, 10, C_TRACK);
    draw_text(F_TAB, "L", lx + 18, 48 - font_height(F_TAB) / 2.0f, C_SECOND, ALIGN_CENTER, 0);
    fill_rrect(rx, 30, 36, 36, 10, C_TRACK);
    draw_text(F_TAB, "R", rx + 18, 48 - font_height(F_TAB) / 2.0f, C_SECOND, ALIGN_CENTER, 0);
}

static void draw_empty(const char *msg)
{
    draw_text(F_BODY, msg, W / 2.0f + gx, CONTENT_Y + CONTENT_H / 2.0f - 40, CA(C_SECOND), ALIGN_CENTER, 0);
}

static void rom_hints(float *hx)
{
    Item *it = focused_rom();
    if (!it)
        return;
    const Emu *e = emu_for_rom(&emus, it->path);
    if (e && e->ncores)
        draw_hint(hx, "X", "Play with");
    draw_hint(hx, "Y", is_fav(it->path) ? "Unfavorite" : "Favorite");
}

static void draw_sheet(void)
{
    float a = clampf(sheet.y.x, 0, 1);
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(R, 0, 0, 0, (Uint8)(a * 150));
    SDL_RenderFillRect(R, NULL);
    int vis = sheet.opts.n < 6 ? sheet.opts.n : 6;
    float h = 150 + vis * ROW_H, w = 640;
    float x = (W - w) / 2, y = H - (h + 24) * sheet.y.x;
    fill_rrect(x, y, w, h + 48, 32, C_SHEET);
    fill_rrect(x + w / 2 - 24, y + 10, 48, 5, 2.5f, C_CARD_F);
    draw_text(F_BODY_BOLD, "Play with", x + 32, y + 32, C_LABEL, ALIGN_LEFT, 0);
    draw_text(F_SMALL, sheet.item.label, x + 32, y + 72, C_SECOND, ALIGN_LEFT, (int)w - 64);
    float ly = y + 118;
    SDL_Rect clip = {(int)x, (int)ly, (int)w, vis * ROW_H};
    SDL_RenderSetClipRect(R, &clip);
    float hy = ly + (sheet.list.fy.x - sheet.list.scroll.x) * ROW_H;
    fill_rrect(x + 16, hy + 4, w - 32, ROW_H - 8, 16, C_ROW_F);
    for (int i = 0; i < sheet.opts.n; i++) {
        float ry = ly + (i - sheet.list.scroll.x) * ROW_H;
        float near = clampf(1 - fabsf((float)i - sheet.list.fy.x), 0, 1);
        float ty = ry + (ROW_H - font_height(F_BODY)) / 2.0f;
        draw_text(F_BODY, sheet.opts.v[i].label, x + 36, ty, col_mix(C_SECOND, C_LABEL, near), ALIGN_LEFT, (int)w - 120);
        if (i == sheet.current)
            draw_icon(ICON_CHECK, x + w - 36 - ICON_SM, ry + (ROW_H - ICON_SM) / 2.0f, ICON_SM, C_ACCENT);
    }
    SDL_RenderSetClipRect(R, NULL);
}

#define KEY 52
#define KEY_GAP 6
#define KB_X (W - MARGIN - KB_COLS * (KEY + KEY_GAP) + KEY_GAP)

static void draw_keyboard(int active)
{
    float kx0 = KB_X + gx, ky0 = 88;
    float hx = kx0 + search.kx.x * (KEY + KEY_GAP), hy = ky0 + search.ky.x * (KEY + KEY_GAP);
    float hw = search.kw.x * (KEY + KEY_GAP) - KEY_GAP;
    for (int i = 0; i < keys_shown(); i++) {
        const Key *k = &keys[i];
        float x = kx0 + k->col * (KEY + KEY_GAP), y = ky0 + k->row * (KEY + KEY_GAP);
        float w = k->span * (KEY + KEY_GAP) - KEY_GAP;
        fill_rrect(x, y, w, KEY, 12, CA(C_CARD));
    }
    if (active)
        fill_rrect(hx - 3, hy - 3, hw + 6, KEY + 6, 14, CA(C_PILL));
    for (int i = 0; i < keys_shown(); i++) {
        const Key *k = &keys[i];
        float x = kx0 + k->col * (KEY + KEY_GAP), y = ky0 + k->row * (KEY + KEY_GAP);
        float w = k->span * (KEY + KEY_GAP) - KEY_GAP;
        /* Text under the moving highlight turns dark as it passes. */
        float over = !active ? 0 : clampf(1 - fabsf(x - hx) / (KEY + KEY_GAP), 0, 1) * clampf(1 - fabsf(y - hy) / (KEY + KEY_GAP), 0, 1);
        Col c = CA(col_mix(C_LABEL, C_PILL_TEXT, over));
        if (k->ch == '\b')
            draw_icon(ICON_DELETE, x + (w - ICON_SM) / 2, y + (KEY - ICON_SM) / 2.0f, ICON_SM, c);
        else
            draw_text(F_TAB, k->label, x + w / 2, y + (KEY - font_height(F_TAB)) / 2.0f, c, ALIGN_CENTER, 0);
    }

}

static void draw_search(void)
{
    /* Query field */
    float fx = MARGIN + gx, fw = KB_X - MARGIN - 48;
    fill_rrect(fx, 88, fw, 52, 14, CA(C_CARD));
    if (search.q[0]) {
        draw_text(F_BODY, search.q, fx + 20, 114 - font_height(F_BODY) / 2.0f, CA(C_LABEL), ALIGN_LEFT, (int)fw - 60);
    } else {
        char ph[64];
        snprintf(ph, sizeof ph, "Search %d games", search.index.n);
        draw_text(F_BODY, ph, fx + 20, 114 - font_height(F_BODY) / 2.0f, CA(C_TER), ALIGN_LEFT, 0);
    }
    if (!search.in_results) {
        /* Caret: blinks off for the second half of each second. */
        float cx = fx + 20 + (search.q[0] ? text_width(F_BODY, search.q) + 2 : 0);
        if (SDL_GetTicks() % 1000 < 500)
            fill_rrect(cx, 100, 3, 28, 1.5f, CA(C_ACCENT));
    }
    if (search.q[0]) {
        char n[32];
        snprintf(n, sizeof n, "%d %s", search.res.n, search.res.n == 1 ? "result" : "results");
        draw_text(F_SMALL, n, fx + fw - 20, 114 - font_height(F_SMALL) / 2.0f, CA(C_SECOND), ALIGN_RIGHT, 0);
    }

    /* Results */
    if (search.res.n) {
        float sga = ga;
        if (!search.in_results)
            ga *= 0.55f;
        draw_list(&search.list, &search.res, fw, 0);
        ga = sga;
    } else if (search.q[0]) {
        draw_text(F_BODY, "No matches", fx + fw / 2, CONTENT_Y + 140, CA(C_SECOND), ALIGN_CENTER, 0);
    }

    if (search.in_results && search.res.n) {
        draw_art_panel(&search.res.v[search.list.focus]);
        goto hints;
    }

    draw_keyboard(!search.in_results);

hints:;

    float bx = W - MARGIN;
    if (search.in_results) {
        draw_hint(&bx, "B", "Keyboard");
        rom_hints(&bx);
        draw_hint(&bx, "A", "Play");
    } else {
        draw_hint(&bx, "SELECT", "Close");
        if (search.res.n)
            draw_hint(&bx, "START", "Results");
        draw_hint(&bx, "Y", "Space");
        draw_hint(&bx, "X", "Delete");
        draw_hint(&bx, "A", "Type");
    }
}

static const Col C_ON = {48, 209, 88, 255};

/* Switch: right edge x, vertical centre y, t 0 off .. 1 on. */
static void draw_switch(float x, float y, float t)
{
    const float w = 52, h = 32, k = 28;
    t = clampf(t, 0, 1);
    fill_rrect(x - w, y - h / 2, w, h, h / 2, CA(col_mix(C_CARD_F, C_ON, t)));
    fill_rrect(x - w + 2 + t * (w - h), y - k / 2, k, k, k / 2, CA(C_LABEL));
}

static IconId signal_icon(int dbm)
{
    return dbm >= -55 ? ICON_WIFI : dbm >= -67 ? ICON_WIFI_HIGH : dbm >= -78 ? ICON_WIFI_LOW : ICON_WIFI_ZERO;
}

static IconId bt_icon(const BtDev *d)
{
    if (d->audio) return ICON_HEADPHONES;
    if (!strcmp(d->icon, "input-keyboard")) return ICON_KEYBOARD;
    if (!strcmp(d->icon, "input-mouse")) return ICON_MOUSE;
    if (!strcmp(d->icon, "input-gaming")) return ICON_GAMEPAD;
    if (!strcmp(d->icon, "phone")) return ICON_SMARTPHONE;
    if (!strcmp(d->icon, "computer")) return ICON_LAPTOP;
    return ICON_BLUETOOTH;
}

static void draw_form(void)
{
    float x = MARGIN + gx, w = fm.art ? ART_X - MARGIN - 40 : W - 2.0f * MARGIN;
    int vis = list_vis();
    const char *title = FORM_TITLES[fm.form];
    char tz_title[256];
    if (fm.form == F_TZ && fm.arg[0]) {
        const char *s = strrchr(fm.arg, '/');
        snprintf(tz_title, sizeof tz_title, "%s", s ? s + 1 : fm.arg);
        for (char *c = tz_title; *c; c++)
            if (*c == '_') *c = ' ';
        title = tz_title;
    } else if (fm.form == F_NAS_SERVER || fm.form == F_NAS_BROWSE) {
        int s;
        const char *p = nas_arg_path(fm.arg, &s), *b = strrchr(p, '/');
        snprintf(tz_title, sizeof tz_title, "%s", p[0] ? (b ? b + 1 : p) : s >= 0 && s < nas_n ? nas[s].name : "NAS");
        title = tz_title;
    }
    draw_text(F_TITLE, title, x, 96, CA(C_LABEL), ALIGN_LEFT, 900);
    if (fm.n == 0) {
        draw_empty(fm.form == F_BOOTLOGO ? "No boot logos found" : fm.form == F_NAS_BROWSE ? "This folder is empty"
                   : fm.form == F_NAS_DEST ? "No game systems found" : "Nothing here");
    } else {
        SDL_Rect clip = {0, CONTENT_Y - 8, W, CONTENT_H + 16};
        SDL_RenderSetClipRect(R, &clip);
        float hy = CONTENT_Y + (pg.list.fy.x - pg.list.scroll.x) * ROW_H;
        fill_rrect(x, hy + 4, w, ROW_H - 8, 16, CA(C_ROW_F));
        int first = (int)pg.list.scroll.x;
        for (int i = first; i < fm.n && i <= first + vis + 1; i++) {
            const Row *r = &fm.v[i];
            float y = CONTENT_Y + (i - pg.list.scroll.x) * ROW_H, cy = y + ROW_H / 2.0f;
            float iy = cy - ICON_SM / 2.0f, ty = cy - font_height(F_BODY) / 2.0f, sy = cy - font_height(F_SMALL) / 2.0f;
            float near = clampf(1 - fabsf((float)i - pg.list.fy.x), 0, 1);
            Col c = CA(col_mix(C_SECOND, C_LABEL, near));
            float right = x + w - 20;
            char num[32];
            const char *detail = r->value;
            if (r->kind == R_SLIDER) {
                float frac = clampf((r->s.x - (float)r->lo) / (float)(r->hi - r->lo), 0, 1);
                int pct = r->src == SRC_PREF && (r->id == PREF_DEADZONE || r->id == PREF_SENSITIVITY);
                snprintf(num, sizeof num, pct ? "%d%%" : "%d", r->v);
                draw_text(F_BODY, num, right, ty, c, ALIGN_RIGHT, 0);
                float tw = 360, tx = right - 72 - tw;
                fill_rrect(tx, cy - 3, tw, 6, 3, CA(C_CARD_F));
                fill_rrect(tx, cy - 3, tw * frac, 6, 3, CA(C_ACCENT));
                fill_rrect(tx + tw * frac - 12, cy - 12, 24, 24, 12, CA(C_LABEL));
                right = tx - 24;
                detail = "";
            } else if (r->kind == R_SWITCH) {
                draw_switch(right, cy, r->s.x);
                right -= 52 + 24;
                detail = "";
            } else if (r->kind == R_CHOICE) {
                int k = 0;
                while (k < r->nopts && r->opts[k] != r->v) k++;
                detail = k < r->nopts ? r->optn[k] : "";
            } else if (r->kind == R_LINK) {
                draw_icon(ICON_CHEVRON_RIGHT, x + w - 16 - ICON_SM, iy, ICON_SM, CA(C_TER));
                right -= 30;
            } else if (r->kind == R_PICK && r->checked) {
                right -= ICON_SM;
                draw_icon(ICON_CHECK, right, iy, ICON_SM, CA(C_ACCENT));
                right -= 16;
            }
            if (detail[0]) {
                draw_text(F_SMALL, detail, right, sy, CA(r->kind == R_INFO ? C_SECOND : C_TER), ALIGN_RIGHT, (int)(w / 2));
                int dw = text_width(F_SMALL, detail);
                right -= (dw < w / 2 ? dw : w / 2) + 24;
            }
            float lx = x + 20;
            if (r->icon) {
                draw_icon((IconId)(r->icon - 1), lx, iy, ICON_SM, c);
                lx += ICON_SM + 16;
            }
            draw_text(F_BODY, r->label, lx, ty, c, ALIGN_LEFT, (int)(right - lx - 8));
        }
        SDL_RenderSetClipRect(R, NULL);
    }
    if (fm.art) {
        const Row *r = fm.n ? &fm.v[pg.list.focus] : NULL;
        SDL_FRect box = {ART_X + gx, CONTENT_Y, ART_W, ART_W - 64};
        fill_rrect(box.x, box.y, box.w, box.h, 24, CA(C_CARD));
        SDL_FRect inner = {box.x + 20, box.y + 20, box.w - 40, box.h - 40};
        art_show(r ? r->img : NULL);
        draw_art_layer(&art_prev, inner);
        draw_art_layer(&art_cur, inner);
        if (r)
            draw_text(F_BODY_BOLD, r->label, box.x + 4, box.y + box.h + 20, CA(C_LABEL), ALIGN_LEFT, ART_W - 8);
    }

    float hx = W - MARGIN;
    draw_hint(&hx, "B", "Back");
    if (fm.n == 0)
        return;
    const Row *r = &fm.v[pg.list.focus];
    switch (r->kind) {
    case R_SLIDER: draw_hint(&hx, "D-PAD", "Adjust"); break;
    case R_SWITCH: draw_hint(&hx, "A", r->v ? "Turn Off" : "Turn On"); break;
    case R_CHOICE: draw_hint(&hx, "A", "Change"); break;
    case R_LINK: draw_hint(&hx, "A", "Open"); break;
    case R_ACTION: {
        const char *a = r->arg ? r->arg : "";
        draw_hint(&hx, "A", !strcmp(a, "@rootpw") ? "Set" : !strcmp(a, "@nasget") ? "Download"
                            : !strcmp(a, "@nasf") ? "Edit" : !strcmp(a, "@nasdel") ? "Delete"
                            : !strcmp(a, "@nasadd") ? "Add" : "Scrape");
        break;
    }
    case R_PICK:
        if (fm.form == F_BOOTLOGO) draw_hint(&hx, "A", "Flash");
        else if (fm.form == F_NAS_DEST) draw_hint(&hx, "A", "Download Here");
        else if (!r->checked) draw_hint(&hx, "A", "Select");
        break;
    default: break;
    }
}

static void draw_page(void)
{
    if (pg.page == PAGE_FORM) {
        draw_form();
        return;
    }
    float x = MARGIN + gx, w = W - 2.0f * MARGIN;
    int vis = list_vis();
    draw_text(F_TITLE, PAGE_TITLES[pg.page], x, 96, CA(C_LABEL), ALIGN_LEFT, 900);
    const char *sub = "";
    if (pg.page == PAGE_WIFI)
        sub = sys.wifi_scanning ? "Scanning" : wifi_connected() ? sys.wifi_ip : "";
    else if (pg.page == PAGE_BT)
        sub = sys.bt_scanning ? "Scanning" : "";
    draw_text(F_SMALL, sub, W - MARGIN + gx, 114, CA(C_SECOND), ALIGN_RIGHT, 0);

    SDL_Rect clip = {0, CONTENT_Y - 8, W, CONTENT_H + 16};
    SDL_RenderSetClipRect(R, &clip);
    float hy = CONTENT_Y + (pg.list.fy.x - pg.list.scroll.x) * ROW_H;
    fill_rrect(x, hy + 4, w, ROW_H - 8, 16, CA(C_ROW_F));
    int first = (int)pg.list.scroll.x;
    for (int i = first; i < pg.list.n && i <= first + vis + 1; i++) {
        float y = CONTENT_Y + (i - pg.list.scroll.x) * ROW_H, cy = y + ROW_H / 2.0f;
        float iy = cy - ICON_SM / 2.0f, ty = cy - font_height(F_BODY) / 2.0f, sy = cy - font_height(F_SMALL) / 2.0f;
        float near = clampf(1 - fabsf((float)i - pg.list.fy.x), 0, 1);
        Col c = CA(col_mix(C_SECOND, C_LABEL, near));
        float right = x + w - 20;
        IconId icon;
        const char *label, *detail = "";
        if (i == 0) {
            draw_switch(right, cy, pg.toggle.x);
            icon = pg.page == PAGE_WIFI ? ICON_WIFI : ICON_BLUETOOTH;
            label = PAGE_TITLES[pg.page];
        } else if (pg.page == PAGE_WIFI) {
            const WifiNet *n = &sys.nets[i - 1];
            if (n->secure) {
                right -= ICON_SM;
                draw_icon(ICON_LOCK, right, iy, ICON_SM, CA(C_TER));
                right -= 16;
            }
            if (n->current) {
                right -= ICON_SM;
                draw_icon(ICON_CHECK, right, iy, ICON_SM, CA(C_ACCENT));
                right -= 16;
                detail = wifi_connected() ? "Connected" : sys.wifi_connecting ? "Connecting\xE2\x80\xA6" : "";
            } else if (n->saved) {
                detail = "Saved";
            }
            icon = signal_icon(n->signal);
            label = n->ssid[0] ? n->ssid : "Hidden network";
        } else {
            const BtDev *d = &sys.devs[i - 1];
            detail = !strcmp(sys.bt_busy, d->addr) ? "Connecting\xE2\x80\xA6" : d->connected ? "Connected" : d->paired ? "Paired" : "";
            if (d->connected) {
                right -= ICON_SM;
                draw_icon(ICON_CHECK, right, iy, ICON_SM, CA(C_ACCENT));
                right -= 16;
            }
            icon = bt_icon(d);
            label = d->name[0] ? d->name : d->addr;
        }
        if (detail[0]) {
            draw_text(F_SMALL, detail, right, sy, CA(C_TER), ALIGN_RIGHT, 0);
            right -= text_width(F_SMALL, detail) + 24;
        }
        draw_icon(icon, x + 20, iy, ICON_SM, c);
        draw_text(F_BODY, label, x + 20 + ICON_SM + 16, ty, c, ALIGN_LEFT, (int)(right - x - ICON_SM - 60));
    }
    SDL_RenderSetClipRect(R, NULL);

    float hx = W - MARGIN;
    int f = pg.list.focus;
    draw_hint(&hx, "B", "Back");
    int on = pg.page == PAGE_WIFI ? sys.wifi_on : sys.bt_on;
    if (on)
        draw_hint(&hx, "Y", pg.page == PAGE_BT && sys.bt_scanning ? "Stop" : "Scan");
    if (f > 0 && (pg.page == PAGE_WIFI ? sys.nets[f - 1].saved : sys.devs[f - 1].paired))
        draw_hint(&hx, "X", "Forget");
    if (f == 0)
        draw_hint(&hx, "A", on ? "Turn Off" : "Turn On");
    else if (pg.page == PAGE_WIFI ? !sys.nets[f - 1].current : !sys.devs[f - 1].connected)
        draw_hint(&hx, "A", pg.page == PAGE_WIFI ? "Join" : "Connect");
}

static void draw_password(void)
{
    float fx = MARGIN + gx, fw = KB_X - MARGIN - 48;
    fill_rrect(fx, 88, fw, 52, 14, CA(C_CARD));
    char shown[sizeof pw.pw * 3 + 1];
    size_t n = strlen(pw.pw);
    if (pw.shown) {
        snprintf(shown, sizeof shown, "%s", pw.pw);
    } else {
        for (size_t i = 0; i < n; i++)
            memcpy(shown + i * 3, "\xE2\x80\xA2", 3);
        shown[n * 3] = 0;
    }
    float ty = 114 - font_height(F_BODY) / 2.0f;
    /* Long text scrolls so the end being typed stays visible. */
    static char last[sizeof shown];
    static size_t skip;
    int maxw = (int)fw - 60;
    if (strcmp(last, shown)) {
        snprintf(last, sizeof last, "%s", shown);
        skip = 0;
        while (shown[skip] && text_width(F_BODY, shown + skip) > maxw) {
            skip++;
            while ((shown[skip] & 0xC0) == 0x80) skip++;
        }
    }
    const char *vis = shown + skip;
    if (n)
        draw_text(F_BODY, vis, fx + 20, ty, CA(C_LABEL), ALIGN_LEFT, maxw);
    else
        draw_text(F_BODY, pw.mac ? "AA:BB:CC:DD:EE:FF" : pw.field < 0 ? "Password" : pw.field == 1 ? (nas[pw.srv].type == NAS_SMB ? "192.168.1.10/share" : "https://nas.local:5006/roms")
                          : NAS_FIELDS[pw.field], fx + 20, ty, CA(C_TER), ALIGN_LEFT, 0);
    draw_text(F_SMALL, pw.mac ? "MAC address" : pw.field < 0 ? pw.net.ssid : NAS_FIELDS[pw.field], fx + fw - 20, 114 - font_height(F_SMALL) / 2.0f, CA(C_SECOND), ALIGN_RIGHT, (int)fw / 2);
    float cx = fx + 20 + (n ? text_width(F_BODY, vis) + 2 : 0);
    if (SDL_GetTicks() % 1000 < 500)
        fill_rrect(cx, 100, 3, 28, 1.5f, CA(C_ACCENT));
    draw_keyboard(1);
    float hx = W - MARGIN;
    draw_hint(&hx, "START", pw.field < 0 && !pw.mac ? "Join" : "Save");
    draw_hint(&hx, "SELECT", pw.shown ? "Hide" : "Show");
    draw_hint(&hx, "Y", pw.set == 1 ? "ABC" : pw.set == 2 ? "#+=" : "abc");
    draw_hint(&hx, "X", "Delete");
    draw_hint(&hx, "B", "Cancel");
}

static void render_main(void)
{
    if (pg.page) {
        float pa = clampf(pg.a.x, 0, 1), sga = ga, sgx = gx;
        if (pa < 1 && tab == TAB_SETTINGS) {
            ga = sga * (1 - pa);
            gx = sgx - 60 * pa;
            draw_text(F_TITLE, TAB_NAMES[tab], MARGIN + gx, 96, CA(C_LABEL), ALIGN_LEFT, 900);
            draw_list(&l_settings, &settings, W - 2 * MARGIN, 0);
        }
        ga = sga * pa;
        gx = sgx + 60 * (1 - pa);
        draw_page();
        ga = sga;
        gx = sgx;
        return;
    }
    ItemList *items = NULL;
    List *l = cur_list(&items);
    int in_tools = tab == TAB_SETTINGS && tdepth > 0;
    const char *title = tab == TAB_GAMES && depth > 0 ? stack[depth - 1].title
                        : in_tools ? tools[tdepth - 1].title : TAB_NAMES[tab];
    draw_text(F_TITLE, title, MARGIN + gx, 96, CA(C_LABEL), ALIGN_LEFT, 900);
    char sub[48] = "";
    if ((tab == TAB_GAMES && depth > 0) || in_tools)
        snprintf(sub, sizeof sub, "%d %s%s", items->n, items->n == 1 ? "item" : "items",
                 tab == TAB_GAMES && sort_played ? "  ·  Most played" : "");
    else if (tab == TAB_GAMES)
        snprintf(sub, sizeof sub, "%d %s", emus.n, emus.n == 1 ? "system" : "systems");
    draw_text(F_SMALL, sub, W - MARGIN + gx, 114, CA(C_SECOND), ALIGN_RIGHT, 0);

    float hx = W - MARGIN;
    if (l) {
        int art = tab != TAB_SETTINGS;
        if (items->n == 0)
            draw_empty(tab == TAB_RECENTS ? "No recent games yet" : tab == TAB_FAVS ? "No favorites yet" : "This folder is empty");
        else {
            draw_list(l, items, art ? ART_X - MARGIN - 40 : W - 2 * MARGIN, art);
            if (art)
                draw_art_panel(&items->v[l->focus]);
        }
        if ((tab == TAB_GAMES && depth > 0) || in_tools)
            draw_hint(&hx, "B", "Back");
        if (tab == TAB_GAMES && depth > 0)
            draw_hint(&hx, "START", "Sort");
        rom_hints(&hx);
        if (items->n > 0)
            draw_hint(&hx, "A", items->v[l->focus].is_dir || (tab == TAB_SETTINGS && !in_tools) ? "Open"
                                : in_tools ? "Run" : "Play");
    } else {
        Grid *g = cur_grid();
        if (g->n == 0)
            draw_empty(tab == TAB_GAMES ? "No games found in Roms" : "No apps found");
        else {
            draw_grid(g, tab == TAB_GAMES);
            draw_hint(&hx, "A", g->focus < 0 ? "Continue" : "Open");
        }
    }
    if (tab != TAB_SETTINGS)
        draw_hint(&hx, "SELECT", "Search");
}

/* Eight dots chasing round a ring; the last frame stays up while the game loads. */
static void draw_loading(Uint32 now, float a)
{
    const float cx = W / 2.0f, cy = H / 2.0f - 24, ring = 22, dot = 7;
    int head = (int)(now / 90) % 8;
    for (int i = 0; i < 8; i++) {
        float ang = (float)i * 6.2831853f / 8 - 1.5707963f;
        int age = (head - i + 8) % 8;
        Col c = col_alpha(C_LABEL, a * (1 - age * 0.11f));
        fill_rrect(cx + cosf(ang) * ring - dot / 2, cy + sinf(ang) * ring - dot / 2, dot, dot, dot / 2, c);
    }
    if (exit_title[0])
        draw_text(F_BODY_BOLD, exit_title, cx, cy + ring + 40, col_alpha(C_SECOND, a), ALIGN_CENTER, 900);
}

static float ease_out(float t)
{
    t = clampf(t, 0, 1);
    return 1 - (1 - t) * (1 - t) * (1 - t);
}

static void draw_intro_text(float a1, float a2, float out)
{
    const char *name = "CrossMix OS ", *accent = "Sleek";
    float w1 = (float)text_width(F_HERO, name), w2 = (float)text_width(F_HERO, accent);
    float x = (W - w1 - w2) / 2, y = H / 2.0f - 70 + 18 * (1 - a1);
    draw_text(F_HERO, name, x, y, col_alpha(C_LABEL, a1 * out), ALIGN_LEFT, W);
    draw_text(F_HERO, accent, x + w1, y, col_alpha(C_ACCENT, a1 * out), ALIGN_LEFT, W);
    draw_text(F_BODY, "by Zenith Rifle", W / 2.0f, H / 2.0f + 22 + 12 * (1 - a2),
              col_alpha(C_SECOND, a2 * out), ALIGN_CENTER, W);
}

static void draw_boot_bar(float v, float a)
{
    float w = 220, x = (W - w) / 2, y = H / 2.0f + 84;
    fill_rrect(x, y, w, 4, 2, col_alpha(C_SECOND, 0.3f * a));
    float fw = w * clampf(v, 0, 1);
    if (fw >= 4)
        fill_rrect(x, y, fw, 4, 2, col_alpha(C_ACCENT, a));
}

static void draw_intro(Uint32 now)
{
    float t = (float)(Sint32)(now - intro_t0);
    float out = 1 - ease_out((t - INTRO_OUT_MS) / (INTRO_MS - INTRO_OUT_MS));
    draw_intro_text(ease_out(t / 550), ease_out((t - 350) / 550), out);
    if (intro_bar)
        draw_boot_bar(1, out);
}

static int boot_alive(int pid)
{
    char path[64], st[256];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    size_t n = fread(st, 1, sizeof st - 1, f);
    fclose(f);
    st[n] = 0;
    char *c = strrchr(st, ')');
    return c && c[1] == ' ' && c[2] != 'Z';
}

/* Tell a running boot animation to finish and wait for it to let go of the
 * screen. Returns 1 if one was running. */
static __attribute__((unused)) int boot_handoff(void)
{
    FILE *f = fopen(BOOT_PID, "r");
    if (!f)
        return 0;
    int pid = 0;
    if (fscanf(f, "%d", &pid) != 1)
        pid = 0;
    fclose(f);
    f = fopen(BOOT_DONE, "w");
    if (f)
        fclose(f);
    int ran = pid > 0 && boot_alive(pid);
    for (int i = 0; ran && i < 150 && boot_alive(pid); i++)
        usleep(10000);
    if (ran && boot_alive(pid))
        kill(pid, SIGKILL);
    unlink(BOOT_PID);
    return ran;
}

static int run_bootanim(void)
{
    prctl(PR_SET_NAME, "sleek-boot", 0, 0, 0);
    FILE *f = fopen(BOOT_PID, "w");
    if (f) {
        fprintf(f, "%d\n", (int)getpid());
        fclose(f);
    }
    Uint32 t0 = SDL_GetTicks(), last = 0, done_at = 0;
    float target = 0.05f, v = 0;
    for (;;) {
        Uint32 now = SDL_GetTicks();
        SDL_Event e;
        while (SDL_PollEvent(&e))
            ;
        if (now - last >= 100) {
            last = now;
            char buf[16];
            FILE *p = fopen(BOOT_PROGRESS, "r");
            if (p) {
                if (fgets(buf, sizeof buf, p)) {
                    float n = clampf(atoi(buf) / 100.0f, 0, 1);
                    if (n > target)
                        target = n;
                }
                fclose(p);
            }
            if (!done_at && access(BOOT_DONE, F_OK) == 0)
                done_at = now;
        }
        /* Creep a little past the last step so the bar never looks stuck. */
        float goal = done_at ? 1 : target + 0.1f;
        if (!done_at && goal > 0.95f)
            goal = 0.95f;
        v += (goal - v) * (done_at ? 0.25f : 0.04f);
        float t = (float)(now - t0);
        SDL_SetRenderDrawColor(R, C_BG.r, C_BG.g, C_BG.b, 255);
        SDL_RenderClear(R);
        gfx_frame();
        draw_intro_text(ease_out(t / 550), ease_out((t - 350) / 550), 1);
        draw_boot_bar(v, ease_out((t - 450) / 400));
        SDL_RenderPresent(R);
        if ((done_at && (v > 0.995f || now - done_at > 600)) || now - t0 > 30000)
            break;
        SDL_Delay(4);
    }
    unlink(BOOT_PID);
    return 0;
}

static void render(Uint32 now)
{
    SDL_SetRenderDrawColor(R, C_BG.r, C_BG.g, C_BG.b, 255);
    SDL_RenderClear(R);
    gfx_frame();
    if (intro_on) {
        draw_intro(now);
        return;
    }
    draw_tabs();
    draw_status();

    float sa = search.open ? clampf(search.a.x, 0, 1) : 0;
    float pwa = pw.open ? clampf(pw.a.x, 0, 1) : 0;
    if (pwa > 0) {
        ga = pwa;
        gx = 40 * (1 - pwa);
        draw_password();
    }
    if (sa < 1 && pwa < 1) {
        ga = content_a.x * (1 - sa) * (1 - pwa);
        gx = content_x.x - 40 * sa;
        render_main();
    }
    if (sa > 0) {
        ga = sa;
        gx = 40 * (1 - sa);
        draw_search();
    }
    ga = 1;
    gx = 0;
    if (sheet.open)
        draw_sheet();
    if (toast[0] && (Sint32)(toast_until - now) > 0)
        draw_text(F_SMALL, toast, MARGIN, 676, C_LABEL, ALIGN_LEFT, 600);

    if (fade.x < 1) {
        SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(R, 0, 0, 0, (Uint8)((1 - clampf(fade.x, 0, 1)) * 255));
        SDL_RenderFillRect(R, NULL);
    }
    if (exiting)
        draw_loading(now, 1 - clampf(fade.x, 0, 1));
}

/* ---------- animation ---------- */

static int step_all(float dt)
{
    int moving = 0;
#define STEP(s, ...) do { if (spring_moving(s)) { spring_step(s, dt, __VA_ARGS__); moving = 1; } } while (0)
    STEP(&pill_x, SPRING_MOVE);
    STEP(&pill_w, SPRING_MOVE);
    STEP(&content_a, SPRING_FADE);
    STEP(&content_x, SPRING_MOVE);
    STEP(&fade, 0.14f, 1.0f);
    STEP(&art_cur.a, SPRING_FADE);
    STEP(&art_prev.a, SPRING_FADE);
    if (sheet.open) {
        STEP(&sheet.y, SPRING_MOVE);
        STEP(&sheet.list.fy, SPRING_MOVE);
        STEP(&sheet.list.scroll, SPRING_MOVE);
        if (sheet.y.target == 0 && !spring_moving(&sheet.y))
            sheet.open = 0;
    }
    if (search.open || pw.open) {
        /* The password sheet shares the search keyboard. */
        STEP(&search.kx, SPRING_MOVE);
        STEP(&search.ky, SPRING_MOVE);
        STEP(&search.kw, SPRING_MOVE);
    }
    if (search.open) {
        STEP(&search.a, SPRING_FADE);
        STEP(&search.list.fy, SPRING_MOVE);
        STEP(&search.list.scroll, SPRING_MOVE);
        if (search.a.target == 0 && !spring_moving(&search.a))
            search.open = 0;
    }
    if (pg.page) {
        STEP(&pg.a, SPRING_FADE);
        STEP(&pg.list.fy, SPRING_MOVE);
        STEP(&pg.list.scroll, SPRING_MOVE);
        STEP(&pg.toggle, SPRING_MOVE);
        if (pg.page == PAGE_FORM)
            for (int i = 0; i < fm.n; i++)
                STEP(&fm.v[i].s, SPRING_MOVE);
        if (!pg.open && !spring_moving(&pg.a))
            pg.page = PAGE_NONE;
    }
    if (pw.open) {
        STEP(&pw.a, SPRING_FADE);
        if (pw.a.target == 0 && !spring_moving(&pw.a)) {
            pw.open = 0;
            keys_charset(0);
        }
    }
    List *lists[] = {&l_recents, &l_favs, &l_settings, depth > 0 ? &stack[depth - 1].list : NULL,
                      tdepth > 0 ? &tools[tdepth - 1].list : NULL};
    for (size_t i = 0; i < sizeof lists / sizeof lists[0]; i++)
        if (lists[i]) {
            STEP(&lists[i]->fy, SPRING_MOVE);
            STEP(&lists[i]->scroll, SPRING_MOVE);
        }
    STEP(&cont_pop, SPRING_POP);
    Grid *grids[] = {&g_games, &g_apps};
    for (int k = 0; k < 2; k++) {
        STEP(&grids[k]->scroll, SPRING_MOVE);
        for (int i = 0; i < grids[k]->n; i++)
            STEP(&grids[k]->pop[i], SPRING_POP);
    }
#undef STEP
    return moving;
}

/* ---------- setup ---------- */

static Item *settings_add(const char *label, const char *path, IconId icon)
{
    if (settings.n == settings.cap) {
        settings.cap = settings.cap ? settings.cap * 2 : 8;
        settings.v = realloc(settings.v, sizeof(Item) * (size_t)settings.cap);
    }
    Item *it = &settings.v[settings.n++];
    memset(it, 0, sizeof *it);
    it->label = strdup(label);
    it->path = strdup(path);
    it->sublabel = strdup("");
    it->icon = (int)icon + 1;
    return it;
}

static void settings_build(void)
{
    memset(&settings, 0, sizeof settings);
    settings_add("Wi-Fi", "@wifi", ICON_WIFI);
    settings_add("Bluetooth", "@bt", ICON_BLUETOOTH);
    settings_add("Hotspot", "@hotspot", ICON_RADIO_TOWER);
    settings_add("SSH", "@ssh", ICON_TERMINAL);
    settings_add("MAC Clone", "@mac", ICON_WIFI);
    settings_add("Display", "@display", ICON_MONITOR);
    settings_add("Sound", "@sound", ICON_VOLUME);
    settings_add("Controls", "@controls", ICON_JOYSTICK);
    settings_add("Language", "@lang", ICON_LANGUAGES);
    settings_add("Date & Time", "@time", ICON_CLOCK);
    settings_add("About", "@about", ICON_INFO);
    char *menu = tools_root();
    if (access(menu, F_OK) == 0)
        settings_add("System Tools", "@tools", ICON_WRENCH);
    free(menu);
    settings_add("Refresh games", "@refresh", ICON_ROTATE_CCW);
    settings_refresh();
}

#ifdef LAUNCHER_DEV
typedef struct { int frame; Button b; } ScriptStep;
static Button parse_button(const char *s)
{
    static const char *names[PAD_COUNT] = {"", "UP", "DOWN", "LEFT", "RIGHT", "A", "B", "X", "Y", "L", "R", "START", "SELECT", "MENU"};
    for (int i = 1; i < PAD_COUNT; i++)
        if (!strcmp(s, names[i]))
            return (Button)i;
    return PAD_NONE;
}
#endif

int main(int argc, char **argv)
{
#ifdef LAUNCHER_DEV
    const char *script_path = NULL, *record_path = NULL;
    for (int i = 1; i + 1 < argc; i++) {
        if (!strcmp(argv[i], "--script")) script_path = argv[++i];
        else if (!strcmp(argv[i], "--record")) record_path = argv[++i];
    }
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--intro")) intro_on = 1;
        else if (!strcmp(argv[i], "--bootanim")) bootanim = 1;
        else if (!strcmp(argv[i], "--bootbar")) intro_on = intro_bar = 1;
    }
    if (!bootanim)
        playtime_close_session();
#else
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--bootanim")) bootanim = 1;
    if (!bootanim) {
        int handed = boot_handoff();
        playtime_close_session();
        if (resume_pending())
            return 0;
        if (access(INTRO_FLAG, F_OK) != 0) {
            FILE *f = fopen(INTRO_FLAG, "w");
            if (f) fclose(f);
            intro_on = 1;
            intro_bar = handed;
        }
    }
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "launcher: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
#ifdef LAUNCHER_DEV
    Uint32 wflags = 0;
#else
    Uint32 wflags = SDL_WINDOW_FULLSCREEN;
#endif
    SDL_Window *win = SDL_CreateWindow("CrossMix OS Sleek", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, wflags);
    R = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : NULL;
    if (!R) {
        fprintf(stderr, "launcher: no renderer: %s\n", SDL_GetError());
        return 1;
    }
    SDL_RenderSetLogicalSize(R, W, H);
    SDL_ShowCursor(SDL_DISABLE);

    char fontdir[1024];
    snprintf(fontdir, sizeof fontdir, "%s/System/resources/launcher", sd_root());
    if (gfx_init(R, fontdir) != 0)
        return 1;
    char icondir[1100];
    snprintf(icondir, sizeof icondir, "%s/icons", fontdir);
    if (icons_init(R, icondir) != 0)
        return 1;

    if (bootanim)
        return run_bootanim();

    /* First frame before the SD card scan so the screen is never stale. */
    SDL_SetRenderDrawColor(R, 0, 0, 0, 255);
    SDL_RenderClear(R);
    if (intro_bar) {
        gfx_frame();
        draw_intro_text(1, 1, 1);
        draw_boot_bar(1, 1);
    }
    SDL_RenderPresent(R);

    int evfd = input_open();
    sys_init();
    input_set_deadzone(sys.pref[PREF_DEADZONE]);
    emus_load(&emus);
    recents_load(&emus, &recents);
    favourites_load(&emus, &favs);
    apps_load(&apps);
    settings_build();
    keys_build();
    list_init(&l_recents, recents.n);
    list_init(&l_favs, favs.n);
    list_init(&l_settings, settings.n);
    games_init();
    grid_init(&g_apps, apps.n);
    tools_restore();

    place_pill();
    spring_snap(&pill_x, pill_x.target);
    spring_snap(&pill_w, pill_w.target);
    spring_snap(&content_a, 1);
    spring_snap(&content_x, 0);
    spring_snap(&fade, 0);
    spring_set(&fade, 1);

#ifdef LAUNCHER_DEV
    ScriptStep steps[512];
    int nsteps = 0, end_frame = -1, si = 0, frame = 0;
    FILE *rec = NULL;
    if (script_path) {
        FILE *sf = fopen(script_path, "r");
        char name[32];
        int fr;
        while (sf && fscanf(sf, "%d %31s", &fr, name) == 2) {
            if (!strcmp(name, "END")) end_frame = fr;
            else if (nsteps < 512) steps[nsteps++] = (ScriptStep){fr, parse_button(name)};
        }
        if (sf) fclose(sf);
    }
    if (record_path) {
        char cmd[1200];
        snprintf(cmd, sizeof cmd, "ffmpeg -loglevel error -y -f rawvideo -pix_fmt rgb24 -s %dx%d -r 60 -i - "
                 "-c:v libx264 -pix_fmt yuv420p -crf 18 '%s'", W, H, record_path);
        rec = popen(cmd, "w");
    }
    static Uint8 pixels[W * H * 3];
#endif

    Uint64 last = SDL_GetPerformanceCounter();
    int running = 1;
#ifdef LAUNCHER_DEV
    Uint32 script_t0 = SDL_GetTicks();
#endif
    while (running) {
        Uint32 now = SDL_GetTicks();
#ifdef LAUNCHER_DEV
        if (script_path)
            now = (Uint32)(frame * 1000 / 60);
        while (si < nsteps && steps[si].frame <= frame)
            input_inject(steps[si++].b);
#endif
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT)
                running = 0;
            else if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP)
                input_sdl_key(&e.key, now);
        }
        Button bs[32];
        int nb = input_poll(now, bs, 32);
        if (intro_on) {
            if (!intro_started) {
                intro_started = 1;
                intro_t0 = now - (intro_bar ? 1000 : 0);
            }
            if (nb > 0 && (Sint32)(now - intro_t0) < INTRO_OUT_MS)
                intro_t0 = now - INTRO_OUT_MS;
            if ((Sint32)(now - intro_t0) >= INTRO_MS) {
                intro_on = 0;
                spring_snap(&fade, 0);
                spring_set(&fade, 1);
            }
            nb = 0;
            dirty = 1;
        }
        for (int i = 0; i < nb; i++)
            handle(bs[i], now);
        if (image_pump())
            dirty = 1;
        struct pollfd spf[8];
        int nsys = sys_pollfds(spf, 8);
        if (nsys > 0 && poll(spf, (nfds_t)nsys, 0) > 0)
            sys_pump(spf, nsys, now);

        Uint64 t = SDL_GetPerformanceCounter();
        float dt = (float)(t - last) / (float)SDL_GetPerformanceFrequency();
        last = t;
        if (dt > 1 / 30.0f) dt = 1 / 30.0f;
#ifdef LAUNCHER_DEV
        if (script_path) dt = 1 / 60.0f;
#endif
        nas_tick(now);
        int animating = step_all(dt) | intro_on;

#ifdef LAUNCHER_DEV
        /* Idle frames repeat the last image so recordings keep real time. */
        if (rec && frame > 0 && !(dirty || animating || image_busy()))
            fwrite(pixels, 1, sizeof pixels, rec);
#endif
        if (dirty || animating || image_busy()) {
            render(now);
            SDL_RenderPresent(R);
            dirty = 0;
#ifdef LAUNCHER_DEV
            if (rec) {
                SDL_RenderReadPixels(R, NULL, SDL_PIXELFORMAT_RGB24, pixels, W * 3);
                fwrite(pixels, 1, sizeof pixels, rec);
            }
#endif
        } else {
            /* Idle: sleep until input, a finished image, an auto-repeat or the clock. */
            int timeout = 1000;
            int rep = input_next_repeat(now);
            if (rep >= 0 && rep < timeout) timeout = rep;
            if (search.open && !search.in_results) {
                int caret = 500 - (int)(SDL_GetTicks() % 500);  /* next caret blink */
                if (caret < timeout) timeout = caret;
            }
#ifdef LAUNCHER_DEV
            if (script_path) timeout = 0;
#endif
            evfd = input_fd();
            if (evfd >= 0) {
                struct pollfd pf[10] = {{evfd, POLLIN, 0}, {image_wake_fd(), POLLIN, 0}};
                int np = 2 + sys_pollfds(pf + 2, 8);
                int r = poll(pf, (nfds_t)np, timeout);
                if (r < 0 && errno != EINTR)
                    fprintf(stderr, "launcher: poll: %s\n", strerror(errno));
                else if (r > 0)
                    sys_pump(pf + 2, np - 2, SDL_GetTicks());
            } else if (timeout > 0 && SDL_WaitEventTimeout(NULL, timeout)) {
            }
            last = SDL_GetPerformanceCounter();
            dirty = 1; /* clock and toast */
        }
#ifdef LAUNCHER_DEV
        frame++;
        if (end_frame >= 0 && frame >= end_frame)
            running = 0;
        if (script_path) {
            /* Scripted runs keep real 60 Hz time so the backend fakes line up. */
            Sint32 left = (Sint32)(script_t0 + (Uint32)(frame * 1000 / 60) - SDL_GetTicks());
            struct pollfd q[8];
            int nq = sys_pollfds(q, 8);
            if (left > 0 && poll(q, (nfds_t)nq, left) > 0)
                sys_pump(q, nq, now);
        }
#endif
        if (exiting && fade.x <= 0.02f) {
            spring_snap(&fade, 0);
            render(SDL_GetTicks());
            SDL_RenderPresent(R);
            running = 0;
        }
    }
#ifdef LAUNCHER_DEV
    if (rec) pclose(rec);
#endif
    sys_quit();
    input_close();
    icons_quit();
    gfx_quit();
    SDL_DestroyRenderer(R);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
