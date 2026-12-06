/* CrossMix launcher: an animated replacement for the TrimUI MainUI menu.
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
#include "input.h"

#include <SDL2/SDL.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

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
#define KB_COLS 7
typedef struct { const char *label; char ch; int row, col, span; } Key;
static Key keys[40];
static int nkeys;
static struct {
    int open, in_results, key, indexed;
    char q[64];
    ItemList index;     /* every ROM, owned */
    ItemList res;       /* items copied from index, not owned */
    List list;
    Spring a, kx, ky, kw;
} search;

/* Native Wi-Fi, Bluetooth and Display pages inside the Settings tab. */
enum { PAGE_NONE, PAGE_WIFI, PAGE_BT, PAGE_DISPLAY };
static const char *PAGE_TITLES[] = {"", "Wi-Fi", "Bluetooth", "Display"};
static const char *DISP_NAMES[DISP_COUNT] = {"Brightness", "Color brightness", "Contrast", "Saturation"};
static const IconId DISP_ICONS[DISP_COUNT] = {ICON_SUN, ICON_SUN_DIM, ICON_CONTRAST, ICON_DROPLET};
static struct {
    int page, open;     /* page stays set while it slides out */
    int autoscan;       /* Bluetooth: scan once the manager is ready */
    List list;
    Spring a, toggle, disp[DISP_COUNT];
} pg;

/* Wi-Fi password entry, sharing the search keyboard. */
static struct {
    int open, set, shown;   /* set: 1 lower case, 2 upper case, 3 symbols */
    WifiNet net;
    char pw[64];
    Spring a;
} pw;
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

static void grid_follow(Grid *g)
{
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

static void place_pill(void)
{
    float widths[TAB_COUNT];
    for (int i = 0; i < TAB_COUNT; i++)
        widths[i] = tab_w(i);
    float x = (W - tabs_total()) / 2;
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
    grid_init(&g_games, emus.n);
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
            page_open(it->path[1] == 'w' ? PAGE_WIFI : it->path[1] == 'b' ? PAGE_BT : PAGE_DISPLAY, now);
        } else if (tab == TAB_SETTINGS) {
            /* No launch command: exit with nothing to run and preload.sh
             * falls through to the stock MainUI. */
            if (!it->launch || launch_app(it) == 0) start_exit();
            else show_toast("Could not open this", now);
        } else if (it->is_dir) {
            push_folder(stack[depth - 1].emu, it->path, it->label);
        } else if (launch_rom(it) == 0) {
            start_exit();
        } else {
            show_toast("Could not start the game", now);
        }
        return;
    }
    Grid *g = cur_grid();
    if (!g || g->n == 0)
        return;
    if (tab == TAB_GAMES) {
        const Emu *e = &emus.v[g->focus];
        push_folder(e, e->rompath, e->label);
    } else if (is_system_tools(&apps.v[g->focus])) {
        set_tab(TAB_SETTINGS);
        open_tools(now);
    } else if (launch_app(&apps.v[g->focus]) == 0) {
        start_exit();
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
    const char *chosen = core_get(it->path);
    char *own = chosen ? sd_path(chosen) : NULL;
    sheet.current = 0;
    sheet.opts.cap = e->ncores + 1;
    sheet.opts.v = calloc((size_t)sheet.opts.cap, sizeof(Item));
    sheet.opts.v[sheet.opts.n++].label = strdup("Default");
    for (int i = 0; i < e->ncores; i++) {
        if (own && !strcmp(own, e->core_launch[i]))
            sheet.current = i + 1;
        sheet.opts.v[sheet.opts.n++].label = strdup(e->core_name[i]);
    }
    free(own);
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
        if (core_set(sheet.item.path, i == 0 ? NULL : sheet.emu->core_launch[i - 1]) != 0) {
            show_toast("Could not save the emulator choice", now);
            break;
        }
        if (launch_rom(&sheet.item) == 0)
            start_exit();
        else
            show_toast("Could not start the game", now);
        sheet_close();
        return;
    }
    default: break;
    }
}

static char key_labels[36][2];

/* 0: search, 1-3: password lower case, upper case, symbols. */
static void keys_charset(int set)
{
    static const char *sets[] = {
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789",
        "abcdefghijklmnopqrstuvwxyz0123456789",
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789",
        "!@#$%^&*()-_=+[]{};:'\",.<>/?\\|`~",
    };
    size_t n = strlen(sets[set]);
    for (int i = 0; i < 36; i++) {
        key_labels[i][0] = i < (int)n ? sets[set][i] : 0;
        keys[i].ch = key_labels[i][0];
    }
}

static void keys_build(void)
{
    for (int i = 0; i < 36; i++)
        keys[nkeys++] = (Key){key_labels[i], 0, i / KB_COLS, i % KB_COLS, 1};
    keys_charset(0);
    /* Row 5 starts with "9"; space and delete share the rest of it. */
    keys[nkeys++] = (Key){"Space", ' ', 5, 1, 3};
    keys[nkeys++] = (Key){"", '\b', 5, 4, 3};
}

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
    for (int i = 0; i < nkeys; i++)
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
            if (launch_rom(&search.res.v[search.list.focus]) == 0) start_exit();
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
        }
    }
}

static int page_rows(void)
{
    switch (pg.page) {
    case PAGE_WIFI: return 1 + (sys.wifi_on ? sys.nnets : 0);
    case PAGE_BT: return 1 + (sys.bt_on ? sys.ndevs : 0);
    case PAGE_DISPLAY: return DISP_COUNT;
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
    for (int i = 0; i < DISP_COUNT; i++)
        spring_set(&pg.disp[i], (float)sys.disp[i]);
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
    for (int i = 0; i < DISP_COUNT; i++)
        spring_snap(&pg.disp[i], (float)sys.disp[i]);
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

static void pw_open(const WifiNet *net)
{
    pw.open = 1;
    pw.net = *net;
    pw.pw[0] = 0;
    pw.shown = 0;
    pw.set = 1;
    keys_charset(1);
    search.key = 0;
    key_place();
    spring_snap(&search.kx, search.kx.target);
    spring_snap(&search.ky, search.ky.target);
    spring_snap(&search.kw, search.kw.target);
    spring_set(&pw.a, 1);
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
        char ch = keys[search.key].ch;
        if (ch == '\b') {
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
        if (n < 8) {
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

static void page_handle(Button b, Uint32 now)
{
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
        if (pg.page == PAGE_DISPLAY) {
            int v = sys.disp[f] + (b == PAD_RIGHT ? 1 : -1);
            if (v < DISP_MIN[f] || v > DISP_MAX[f])
                break;
            sys_result(disp_set(f, v, sysmsg, sizeof sysmsg), now);
            spring_set(&pg.disp[f], (float)sys.disp[f]);
        }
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
        if (pg.page == PAGE_DISPLAY)
            break;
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
    if (it->sublabel)
        draw_text(F_SMALL, it->sublabel, box.x + 4, box.y + box.h + 58, CA(C_SECOND), ALIGN_LEFT, ART_W - 8);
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
    float cy = CONTENT_Y + (row - g->scroll.x) * GRID_PITCH_Y + CARD / 2.0f;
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

static void draw_grid(Grid *g, int games)
{
    SDL_Rect clip = {0, CONTENT_Y - 24, W, CONTENT_H + 40};
    SDL_RenderSetClipRect(R, &clip);
    int first = (int)g->scroll.x * GRID_COLS;
    int last = first + (CONTENT_H / GRID_PITCH_Y + 2) * GRID_COLS;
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
    strftime(buf, sizeof buf, "%H:%M", &tm);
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
    float x = (W - total) / 2;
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
    float lx = (W - total) / 2 - 6 - 12 - 36, rx = (W + total) / 2 + 6 + 12;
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
    for (int i = 0; i < nkeys; i++) {
        const Key *k = &keys[i];
        float x = kx0 + k->col * (KEY + KEY_GAP), y = ky0 + k->row * (KEY + KEY_GAP);
        float w = k->span * (KEY + KEY_GAP) - KEY_GAP;
        fill_rrect(x, y, w, KEY, 12, CA(C_CARD));
    }
    if (active)
        fill_rrect(hx - 3, hy - 3, hw + 6, KEY + 6, 14, CA(C_PILL));
    for (int i = 0; i < nkeys; i++) {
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
    float fx = MARGIN + gx, fw = ART_X - MARGIN - 40;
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

static void draw_page(void)
{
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
        if (pg.page == PAGE_DISPLAY) {
            float v = pg.disp[i].x, lo = (float)DISP_MIN[i], hi = (float)DISP_MAX[i];
            float frac = clampf((v - lo) / (hi - lo), 0, 1);
            char num[8];
            snprintf(num, sizeof num, "%d", sys.disp[i]);
            draw_text(F_BODY, num, right, ty, c, ALIGN_RIGHT, 0);
            float tw = 360, tx = right - 56 - tw;
            fill_rrect(tx, cy - 3, tw, 6, 3, CA(C_CARD_F));
            fill_rrect(tx, cy - 3, tw * frac, 6, 3, CA(C_ACCENT));
            fill_rrect(tx + tw * frac - 12, cy - 12, 24, 24, 12, CA(C_LABEL));
            icon = DISP_ICONS[i];
            label = DISP_NAMES[i];
        } else if (i == 0) {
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
    if (pg.page == PAGE_DISPLAY) {
        draw_hint(&hx, "D-PAD", "Adjust");
        return;
    }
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
    char shown[64 * 3 + 1];
    size_t n = strlen(pw.pw);
    if (pw.shown) {
        snprintf(shown, sizeof shown, "%s", pw.pw);
    } else {
        for (size_t i = 0; i < n; i++)
            memcpy(shown + i * 3, "\xE2\x80\xA2", 3);
        shown[n * 3] = 0;
    }
    float ty = 114 - font_height(F_BODY) / 2.0f;
    if (n)
        draw_text(F_BODY, shown, fx + 20, ty, CA(C_LABEL), ALIGN_LEFT, (int)fw - 60);
    else
        draw_text(F_BODY, "Password", fx + 20, ty, CA(C_TER), ALIGN_LEFT, 0);
    draw_text(F_SMALL, pw.net.ssid, fx + fw - 20, 114 - font_height(F_SMALL) / 2.0f, CA(C_SECOND), ALIGN_RIGHT, (int)fw / 2);
    float cx = fx + 20 + (n ? text_width(F_BODY, shown) + 2 : 0);
    if (SDL_GetTicks() % 1000 < 500)
        fill_rrect(cx, 100, 3, 28, 1.5f, CA(C_ACCENT));
    draw_keyboard(1);
    float hx = W - MARGIN;
    draw_hint(&hx, "START", "Join");
    draw_hint(&hx, "SELECT", pw.shown ? "Hide" : "Show");
    draw_hint(&hx, "Y", pw.set == 1 ? "ABC" : pw.set == 2 ? "#+=" : "abc");
    draw_hint(&hx, "X", "Delete");
    draw_hint(&hx, "B", "Cancel");
}

static void render_main(void)
{
    if (tab == TAB_SETTINGS && pg.page) {
        float pa = clampf(pg.a.x, 0, 1), sga = ga, sgx = gx;
        if (pa < 1) {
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
        snprintf(sub, sizeof sub, "%d %s", items->n, items->n == 1 ? "item" : "items");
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
            draw_hint(&hx, "A", "Open");
        }
    }
    if (tab != TAB_SETTINGS)
        draw_hint(&hx, "SELECT", "Search");
}

static void render(Uint32 now)
{
    SDL_SetRenderDrawColor(R, C_BG.r, C_BG.g, C_BG.b, 255);
    SDL_RenderClear(R);
    gfx_frame();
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
        for (int i = 0; i < DISP_COUNT; i++)
            STEP(&pg.disp[i], SPRING_MOVE);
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
    settings_add("Display", "@display", ICON_MONITOR);
    char *menu = tools_root();
    if (access(menu, F_OK) == 0)
        settings_add("System Tools", "@tools", ICON_WRENCH);
    free(menu);
    settings_add("Refresh games", "@refresh", ICON_ROTATE_CCW);
    /* Everything not covered natively (sound, hotspot, language, keys...)
     * stays in the stock menu: no launch command makes preload.sh run it. */
    settings_add("TrimUI settings", "", ICON_SLIDERS);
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
#else
    (void)argc;
    (void)argv;
    if (!launcher_enabled() || resume_pending() || stock_menu_requested())
        return 0;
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
    SDL_Window *win = SDL_CreateWindow("CrossMix", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, wflags);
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

    /* First frame before the SD card scan so the screen is never stale. */
    SDL_SetRenderDrawColor(R, 0, 0, 0, 255);
    SDL_RenderClear(R);
    SDL_RenderPresent(R);

    int evfd = input_open();
    sys_init();
    emus_load(&emus);
    recents_load(&emus, &recents);
    favourites_load(&emus, &favs);
    apps_load(&apps);
    settings_build();
    keys_build();
    list_init(&l_recents, recents.n);
    list_init(&l_favs, favs.n);
    list_init(&l_settings, settings.n);
    grid_init(&g_games, emus.n);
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
        int animating = step_all(dt);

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
        if (exiting && fade.x <= 0.02f)
            running = 0;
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
