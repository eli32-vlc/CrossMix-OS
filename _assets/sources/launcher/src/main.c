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
#include "haptic.h"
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

enum { TAB_RECENTS, TAB_FAVS, TAB_GAMES, TAB_APPS, TAB_SETTINGS, TAB_COUNT };
static const char *TAB_NAMES[TAB_COUNT] = {"Recents", "Favorites", "Games", "Apps", "Settings"};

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
static int tab = TAB_GAMES;
static Spring pill_x, pill_w, content_a, content_x, fade;
static Art art_cur, art_prev;
static int exiting, dirty = 1;
static char toast[128];
static Uint32 toast_until;
static float ga = 1, gx;   /* content alpha and x offset for the frame being drawn */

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
    case TAB_SETTINGS: *items = &settings; return &l_settings;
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

static void place_pill(void)
{
    float x = 0, total = 0, pad = 36, gap = 8;
    float widths[TAB_COUNT];
    for (int i = 0; i < TAB_COUNT; i++) {
        widths[i] = (float)text_width(F_TAB, TAB_NAMES[i]) + pad;
        total += widths[i] + (i ? gap : 0);
    }
    x = (W - total) / 2;
    for (int i = 0; i < tab; i++)
        x += widths[i] + gap;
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

static void activate(Uint32 now)
{
    ItemList *items = NULL;
    List *l = cur_list(&items);
    if (l && items->n > 0) {
        Item *it = &items->v[l->focus];
        if (tab == TAB_SETTINGS) {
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
        haptic_play(HAPTIC_CONFIRM, now);
        return;
    }
    Grid *g = cur_grid();
    if (!g || g->n == 0)
        return;
    haptic_play(HAPTIC_CONFIRM, now);
    if (tab == TAB_GAMES) {
        const Emu *e = &emus.v[g->focus];
        push_folder(e, e->rompath, e->label);
    } else if (launch_app(&apps.v[g->focus]) == 0) {
        start_exit();
    } else {
        show_toast("Could not start the app", now);
    }
}

static void handle(Button b, Uint32 now)
{
    if (exiting)
        return;
    int moved = 0;
    ItemList *items = NULL;
    List *l = cur_list(&items);
    Grid *g = cur_grid();
    switch (b) {
    case BTN_L: set_tab(tab - 1); moved = 1; break;
    case BTN_R: set_tab(tab + 1); moved = 1; break;
    case BTN_UP:
        moved = l ? list_move(l, -1, list_vis()) : g ? grid_move(g, 0, -1) : 0;
        break;
    case BTN_DOWN:
        moved = l ? list_move(l, 1, list_vis()) : g ? grid_move(g, 0, 1) : 0;
        break;
    case BTN_LEFT:
        moved = l ? list_move(l, -list_vis() + 1, list_vis()) : g ? grid_move(g, -1, 0) : 0;
        break;
    case BTN_RIGHT:
        moved = l ? list_move(l, list_vis() - 1, list_vis()) : g ? grid_move(g, 1, 0) : 0;
        break;
    case BTN_A: activate(now); break;
    case BTN_B:
        if (tab == TAB_GAMES && depth > 0) {
            pop_folder();
            moved = 1;
        }
        break;
    default: break;
    }
    if (moved)
        haptic_play(HAPTIC_TICK, now);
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
        float text_w = w - 40;
        if (it->is_dir) {
            draw_text(F_BODY, "\xE2\x80\xBA", x + w - 20, y + (ROW_H - font_height(F_BODY)) / 2.0f, CA(C_TER), ALIGN_RIGHT, 0);
            text_w -= 30;
        } else if (it->sublabel && !with_art) {
            int sw = text_width(F_SMALL, it->sublabel);
            draw_text(F_SMALL, it->sublabel, x + w - 20, y + (ROW_H - font_height(F_SMALL)) / 2.0f, CA(C_TER), ALIGN_RIGHT, 0);
            text_w -= sw + 24;
        }
        draw_text(F_BODY, it->label, x + 20, y + (ROW_H - font_height(F_BODY)) / 2.0f, CA(c), ALIGN_LEFT, (int)text_w);
    }
    SDL_RenderSetClipRect(R, NULL);
}

static void draw_card(Grid *g, int i, const char *label, const char *icon)
{
    const float pitch_x = (W - 2.0f * MARGIN) / GRID_COLS;
    int row = i / GRID_COLS, col = i % GRID_COLS;
    float p = g->pop[i].x;
    float s = 1 + 0.08f * p;
    float size = CARD * s;
    float cx = MARGIN + gx + col * pitch_x + pitch_x / 2;
    float cy = CONTENT_Y + (row - g->scroll.x) * GRID_PITCH_Y + CARD / 2.0f;
    fill_rrect(cx - size / 2, cy - size / 2, size, size, 32 * s, CA(col_mix(C_CARD, C_CARD_F, clampf(p, 0, 1))));
    ImgState st;
    int w, h;
    SDL_Texture *t = image_get(icon, &w, &h, &st);
    if (t) {
        float in = size * 0.70f;
        SDL_FRect box = {cx - in / 2, cy - in / 2, in, in};
        draw_image_fit(t, w, h, box, ga);
    } else if (st == IMG_MISSING) {
        draw_text(F_BODY_BOLD, label, cx, cy - font_height(F_BODY_BOLD) / 2.0f, CA(C_SECOND), ALIGN_CENTER, (int)(size - 24));
    }
    Col c = col_mix(C_SECOND, C_LABEL, clampf(p, 0, 1));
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
                draw_card(g, i, emus.v[i].label, emus.v[i].icon);
            else
                draw_card(g, i, apps.v[i].label, apps.v[i].img);
        }
    SDL_RenderSetClipRect(R, NULL);
}

static void draw_hint(float *x, const char *btn, const char *label)
{
    float lw = (float)text_width(F_SMALL, label);
    *x -= lw;
    draw_text(F_SMALL, label, *x, 676, C_SECOND, ALIGN_LEFT, 0);
    *x -= 36;
    fill_circle(*x + 14, 676 + font_height(F_SMALL) / 2.0f, 14, C_CARD_F);
    draw_text(F_SMALL, btn, *x + 14, 676, C_LABEL, ALIGN_CENTER, 0);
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
    if (cap >= 0) {
        char b[16];
        snprintf(b, sizeof b, "%d%%", cap);
        draw_text(F_SMALL, b, x, 36, C_SECOND, ALIGN_RIGHT, 0);
        x -= text_width(F_SMALL, b) + 20;
    }
    draw_text(F_SMALL, buf, x, 36, C_SECOND, ALIGN_RIGHT, 0);
}

static void draw_tabs(void)
{
    float pad = 36, gap = 8, total = 0;
    for (int i = 0; i < TAB_COUNT; i++)
        total += text_width(F_TAB, TAB_NAMES[i]) + pad + (i ? gap : 0);
    float x = (W - total) / 2;
    fill_rrect(x - 6, 22, total + 12, 52, 26, C_TRACK);
    fill_rrect(pill_x.x, 28, pill_w.x, 40, 20, C_PILL);
    for (int i = 0; i < TAB_COUNT; i++) {
        float w = text_width(F_TAB, TAB_NAMES[i]) + pad;
        float cx = x + w / 2;
        /* Text over the moving pill turns dark as the pill passes under it. */
        float over = clampf(1 - fabsf((x - pill_x.x) / w), 0, 1);
        draw_text(F_TAB, TAB_NAMES[i], cx, 48 - font_height(F_TAB) / 2.0f, col_mix(C_SECOND, C_PILL_TEXT, over), ALIGN_CENTER, 0);
        x += w + gap;
    }
    fill_rrect(MARGIN, 30, 36, 36, 10, C_TRACK);
    draw_text(F_TAB, "L", MARGIN + 18, 48 - font_height(F_TAB) / 2.0f, C_SECOND, ALIGN_CENTER, 0);
    fill_rrect(MARGIN + 44, 30, 36, 36, 10, C_TRACK);
    draw_text(F_TAB, "R", MARGIN + 62, 48 - font_height(F_TAB) / 2.0f, C_SECOND, ALIGN_CENTER, 0);
}

static void draw_empty(const char *msg)
{
    draw_text(F_BODY, msg, W / 2.0f + gx, CONTENT_Y + CONTENT_H / 2.0f - 40, CA(C_SECOND), ALIGN_CENTER, 0);
}

static void render(Uint32 now)
{
    SDL_SetRenderDrawColor(R, C_BG.r, C_BG.g, C_BG.b, 255);
    SDL_RenderClear(R);
    gfx_frame();
    draw_tabs();
    draw_status();

    ga = content_a.x;
    gx = content_x.x;
    ItemList *items = NULL;
    List *l = cur_list(&items);
    const char *title = tab == TAB_GAMES && depth > 0 ? stack[depth - 1].title : TAB_NAMES[tab];
    draw_text(F_TITLE, title, MARGIN + gx, 96, CA(C_LABEL), ALIGN_LEFT, 900);
    char sub[48] = "";
    if (tab == TAB_GAMES && depth > 0)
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
        if (tab == TAB_GAMES && depth > 0)
            draw_hint(&hx, "B", "Back");
        if (items->n > 0)
            draw_hint(&hx, "A", tab == TAB_SETTINGS ? "Open" : items->v[l->focus].is_dir ? "Open" : "Play");
    } else {
        Grid *g = cur_grid();
        if (g->n == 0)
            draw_empty(tab == TAB_GAMES ? "No games found in Roms" : "No apps found");
        else {
            draw_grid(g, tab == TAB_GAMES);
            draw_hint(&hx, "A", "Open");
        }
    }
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
    List *lists[] = {&l_recents, &l_favs, &l_settings, depth > 0 ? &stack[depth - 1].list : NULL};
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

static void settings_build(void)
{
    memset(&settings, 0, sizeof settings);
    settings.cap = 2;
    settings.v = calloc(2, sizeof(Item));
    Item *it = &settings.v[settings.n++];
    it->label = strdup("TrimUI settings");
    it->sublabel = strdup("Wi-Fi, Bluetooth, display and sound");
    it->path = strdup("");
    char *tools = strfmt("%s/Apps/SystemTools", sd_root());
    char *cfg = strfmt("%s/launch.sh", tools);
    if (access(cfg, F_OK) == 0) {
        it = &settings.v[settings.n++];
        it->label = strdup("System Tools");
        it->sublabel = strdup("CrossMix options");
        it->path = tools;
        it->launch = cfg;
    } else {
        free(tools);
        free(cfg);
    }
}

#ifdef LAUNCHER_DEV
typedef struct { int frame; Button b; } ScriptStep;
static Button parse_button(const char *s)
{
    static const char *names[BTN_COUNT] = {"", "UP", "DOWN", "LEFT", "RIGHT", "A", "B", "X", "Y", "L", "R", "START", "SELECT", "MENU"};
    for (int i = 1; i < BTN_COUNT; i++)
        if (!strcmp(s, names[i]))
            return (Button)i;
    return BTN_NONE;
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
    if (!launcher_enabled() || resume_pending())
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

    /* First frame before the SD card scan so the screen is never stale. */
    SDL_SetRenderDrawColor(R, 0, 0, 0, 255);
    SDL_RenderClear(R);
    SDL_RenderPresent(R);

    int evfd = input_open();
    haptic_init();
    emus_load(&emus);
    recents_load(&emus, &recents);
    favourites_load(&emus, &favs);
    apps_load(&apps);
    settings_build();
    list_init(&l_recents, recents.n);
    list_init(&l_favs, favs.n);
    list_init(&l_settings, settings.n);
    grid_init(&g_games, emus.n);
    grid_init(&g_apps, apps.n);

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

        Uint64 t = SDL_GetPerformanceCounter();
        float dt = (float)(t - last) / (float)SDL_GetPerformanceFrequency();
        last = t;
        if (dt > 1 / 30.0f) dt = 1 / 30.0f;
#ifdef LAUNCHER_DEV
        if (script_path) dt = 1 / 60.0f;
#endif
        int animating = step_all(dt);
        int hap = haptic_update(now);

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
            if (hap >= 0 && hap < timeout) timeout = hap;
#ifdef LAUNCHER_DEV
            if (script_path) timeout = 0;
#endif
            if (evfd >= 0) {
                struct pollfd pf[2] = {{evfd, POLLIN, 0}, {image_wake_fd(), POLLIN, 0}};
                if (poll(pf, 2, timeout) < 0 && errno != EINTR)
                    fprintf(stderr, "launcher: poll: %s\n", strerror(errno));
            } else if (timeout > 0 && SDL_WaitEventTimeout(NULL, timeout)) {
            }
            last = SDL_GetPerformanceCounter();
            dirty = 1; /* clock and toast */
        }
#ifdef LAUNCHER_DEV
        frame++;
        if (end_frame >= 0 && frame >= end_frame)
            running = 0;
#endif
        if (exiting && fade.x <= 0.02f)
            running = 0;
    }
#ifdef LAUNCHER_DEV
    if (rec) pclose(rec);
#endif
    haptic_close();
    input_close();
    gfx_quit();
    SDL_DestroyRenderer(R);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
