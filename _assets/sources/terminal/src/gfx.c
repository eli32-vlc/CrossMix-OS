#define _GNU_SOURCE
#include "gfx.h"

#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SDL_Renderer *R;
static TTF_Font *fonts[F_COUNT];
static TTF_Font *mono_reg, *mono_bold;
static int cell_w = 11, cell_h = 24;
static Uint32 frame_no;

static const char *ICON_NAMES[ICON_COUNT] = {
    [ICON_TERMINAL]         = "square-terminal",
    [ICON_KEYBOARD]         = "keyboard",
    [ICON_DELETE]           = "delete",
    [ICON_SHIFT]            = "arrow-big-up",
    [ICON_ENTER]            = "corner-down-left",
    [ICON_SPACE]            = "space",
    [ICON_BATTERY_FULL]     = "battery-full",
    [ICON_BATTERY_MEDIUM]   = "battery-medium",
    [ICON_BATTERY_LOW]      = "battery-low",
    [ICON_BATTERY_CHARGING] = "battery-charging",
};
static SDL_Texture *icon_tex[ICON_COUNT];

/* ---------- UI text cache ---------- */

#define TEXT_CACHE 512
typedef struct {
    char *s;
    int font, w, h;
    Uint32 used;
    SDL_Texture *t;
} TextEnt;
static TextEnt tcache[TEXT_CACHE];

static Uint32 hash_str(int font, const char *s)
{
    Uint32 h = 2166136261u ^ (Uint32)font;
    for (; *s; s++)
        h = (h ^ (Uint8)*s) * 16777619u;
    return h;
}

static void text_evict(void)
{
    for (int i = 0; i < TEXT_CACHE; i++) {
        if (tcache[i].s && frame_no - tcache[i].used > 180) {
            SDL_DestroyTexture(tcache[i].t);
            free(tcache[i].s);
            tcache[i].s = NULL;
        }
    }
}

static TextEnt *text_get(int font, const char *s)
{
    if (!*s)
        return NULL;
    Uint32 h = hash_str(font, s);
    for (int probe = 0; probe < 16; probe++) {
        TextEnt *e = &tcache[(h + (Uint32)probe) % TEXT_CACHE];
        if (e->s && e->font == font && !strcmp(e->s, s)) {
            e->used = frame_no;
            return e;
        }
        if (!e->s) {
            SDL_Color white = {255, 255, 255, 255};
            SDL_Surface *surf = TTF_RenderUTF8_Blended(fonts[font], s, white);
            if (!surf)
                return NULL;
            e->t = SDL_CreateTextureFromSurface(R, surf);
            e->w = surf->w;
            e->h = surf->h;
            SDL_FreeSurface(surf);
            if (!e->t)
                return NULL;
            SDL_SetTextureBlendMode(e->t, SDL_BLENDMODE_BLEND);
            e->s = strdup(s);
            e->font = font;
            e->used = frame_no;
            return e;
        }
    }
    text_evict();
    return NULL;
}

int text_width(int font, const char *s)
{
    int w = 0;
    TTF_SizeUTF8(fonts[font], s, &w, NULL);
    return w;
}

int font_height(int font) { return TTF_FontHeight(fonts[font]); }

static char *truncate_to(int font, const char *s, int max_w)
{
    if (text_width(font, s) <= max_w)
        return NULL;
    size_t n = strlen(s);
    char *buf = malloc(n + 4);
    if (!buf)
        return NULL;
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi + 1) / 2;
        while (mid > lo && (s[mid] & 0xC0) == 0x80)
            mid--;
        if (mid == lo) {
            mid = lo + 1;
            while (mid < hi && (s[mid] & 0xC0) == 0x80)
                mid++;
        }
        memcpy(buf, s, mid);
        strcpy(buf + mid, "\xE2\x80\xA6");
        if (text_width(font, buf) <= max_w) {
            lo = mid;
        } else {
            hi = mid - 1;
            while (hi > lo && (s[hi] & 0xC0) == 0x80)
                hi--;
        }
    }
    memcpy(buf, s, lo);
    strcpy(buf + lo, "\xE2\x80\xA6");
    return buf;
}

void draw_text(int font, const char *s, float x, float y, Col c, int align, int max_w)
{
    if (!s || !*s || c.a == 0)
        return;
    char *cut = max_w > 0 ? truncate_to(font, s, max_w) : NULL;
    TextEnt *e = text_get(font, cut ? cut : s);
    free(cut);
    if (!e)
        return;
    float dx = align == ALIGN_CENTER ? x - e->w / 2.0f : align == ALIGN_RIGHT ? x - e->w : x;
    SDL_FRect d = { roundf(dx), roundf(y), (float)e->w, (float)e->h };
    SDL_SetTextureColorMod(e->t, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(e->t, c.a);
    SDL_RenderCopyF(R, e->t, NULL, &d);
}

/* ---------- monospace glyph cache ---------- */

#define GLYPH_CACHE 1024
typedef struct {
    uint32_t cp;
    int bold;
    int w, h;
    Uint32 used;
    SDL_Texture *t;
} GlyphEnt;
static GlyphEnt gcache[GLYPH_CACHE];

static int utf8_encode(uint32_t cp, char out[5])
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        out[1] = 0;
        return 1;
    } else if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        out[2] = 0;
        return 2;
    } else if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        out[3] = 0;
        return 3;
    } else if (cp <= 0x10FFFF) {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        out[4] = 0;
        return 4;
    }
    out[0] = '?';
    out[1] = 0;
    return 1;
}

static GlyphEnt *glyph_get(uint32_t cp, int bold)
{
    Uint32 key = (cp << 1) | (Uint32)(bold ? 1 : 0);
    Uint32 h = (key * 2654435761u) % GLYPH_CACHE;
    GlyphEnt *oldest = NULL;
    for (int probe = 0; probe < 16; probe++) {
        GlyphEnt *e = &gcache[(h + (Uint32)probe) % GLYPH_CACHE];
        if (e->cp == cp && e->bold == bold && e->t) {
            e->used = frame_no;
            return e;
        }
        if (!e->t) {
            oldest = e;
            break;
        }
        if (!oldest || e->used < oldest->used)
            oldest = e;
    }
    if (oldest->t) {
        SDL_DestroyTexture(oldest->t);
        oldest->t = NULL;
    }
    char utf8[5];
    utf8_encode(cp, utf8);
    TTF_Font *f = (bold && mono_bold) ? mono_bold : mono_reg;
    SDL_Color white = {255, 255, 255, 255};
    SDL_Surface *surf = TTF_RenderUTF8_Blended(f, utf8, white);
    if (!surf)
        return NULL;
    oldest->t = SDL_CreateTextureFromSurface(R, surf);
    oldest->w = surf->w;
    oldest->h = surf->h;
    SDL_FreeSurface(surf);
    if (!oldest->t)
        return NULL;
    SDL_SetTextureBlendMode(oldest->t, SDL_BLENDMODE_BLEND);
    oldest->cp = cp;
    oldest->bold = bold;
    oldest->used = frame_no;
    return oldest;
}

int mono_cell_w(void) { return cell_w; }
int mono_cell_h(void) { return cell_h; }

void draw_glyph(uint32_t cp, int bold, int x, int y, Col c)
{
    if (cp <= 0x20 || c.a == 0)
        return;
    GlyphEnt *e = glyph_get(cp, bold);
    if (!e)
        return;
    SDL_Rect dst = { x, y, e->w, e->h };
    SDL_SetTextureColorMod(e->t, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(e->t, c.a);
    SDL_RenderCopy(R, e->t, NULL, &dst);
}

/* ---------- shapes ---------- */

#define MAX_RADIUS 48
static SDL_Texture *corner[MAX_RADIUS + 1];

static SDL_Texture *corner_tex(int r)
{
    if (r > MAX_RADIUS)
        r = MAX_RADIUS;
    if (corner[r])
        return corner[r];
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, r, r, 32, SDL_PIXELFORMAT_RGBA32);
    Uint32 *px = s->pixels;
    for (int y = 0; y < r; y++) {
        for (int x = 0; x < r; x++) {
            int hit = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    float fx = r - (x + (sx + 0.5f) / 4.0f);
                    float fy = r - (y + (sy + 0.5f) / 4.0f);
                    hit += fx * fx + fy * fy <= (float)r * r;
                }
            Uint8 a = (Uint8)(hit * 255 / 16);
            px[y * (s->pitch / 4) + x] = SDL_MapRGBA(s->format, 255, 255, 255, a);
        }
    }
    corner[r] = SDL_CreateTextureFromSurface(R, s);
    SDL_SetTextureBlendMode(corner[r], SDL_BLENDMODE_BLEND);
    SDL_FreeSurface(s);
    return corner[r];
}

void fill_rect(int x, int y, int w, int h, Col c)
{
    if (c.a == 0 || w <= 0 || h <= 0)
        return;
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(R, c.r, c.g, c.b, c.a);
    SDL_Rect r = { x, y, w, h };
    SDL_RenderFillRect(R, &r);
}

void fill_rrect(float fx, float fy, float fw, float fh, float radius, Col c)
{
    if (c.a == 0 || fw <= 0 || fh <= 0)
        return;
    int x = (int)roundf(fx), y = (int)roundf(fy);
    int w = (int)roundf(fx + fw) - x, h = (int)roundf(fy + fh) - y;
    int r = (int)roundf(radius);
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    SDL_SetRenderDrawBlendMode(R, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(R, c.r, c.g, c.b, c.a);
    if (r <= 0) {
        SDL_Rect a = {x, y, w, h};
        SDL_RenderFillRect(R, &a);
        return;
    }
    SDL_Texture *t = corner_tex(r);
    SDL_SetTextureColorMod(t, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(t, c.a);
    SDL_Rect q = {x, y, r, r};
    SDL_RenderCopyEx(R, t, NULL, &q, 0, NULL, SDL_FLIP_NONE);
    q.x = x + w - r;
    SDL_RenderCopyEx(R, t, NULL, &q, 0, NULL, SDL_FLIP_HORIZONTAL);
    q.y = y + h - r;
    SDL_RenderCopyEx(R, t, NULL, &q, 0, NULL, (SDL_RendererFlip)(SDL_FLIP_HORIZONTAL | SDL_FLIP_VERTICAL));
    q.x = x;
    SDL_RenderCopyEx(R, t, NULL, &q, 0, NULL, SDL_FLIP_VERTICAL);
    SDL_Rect body[3] = {
        {x + r, y, w - 2 * r, r},
        {x, y + r, w, h - 2 * r},
        {x + r, y + h - r, w - 2 * r, r}
    };
    SDL_RenderFillRects(R, body, 3);
}

void draw_icon(IconId id, float x, float y, Col c)
{
    if (id < 0 || id >= ICON_COUNT || !icon_tex[id] || c.a == 0)
        return;
    SDL_Texture *t = icon_tex[id];
    SDL_SetTextureColorMod(t, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(t, c.a);
    SDL_Rect dst = { (int)(x + 0.5f), (int)(y + 0.5f), ICON_SM, ICON_SM };
    SDL_RenderCopy(R, t, NULL, &dst);
}

/* ---------- lifetime ---------- */

int gfx_init(SDL_Renderer *r, const char *ui_font_dir, const char *mono_font_dir,
             const char *icon_dir, int mono_pt)
{
    R = r;
    if (TTF_Init() != 0) {
        fprintf(stderr, "terminal: TTF_Init: %s\n", TTF_GetError());
        return -1;
    }
    IMG_Init(IMG_INIT_PNG);

    static const struct { const char *file; int size; } spec[F_COUNT] = {
        [F_TITLE] = {"Inter-SemiBold.ttf", 22},
        [F_KEY]   = {"Inter-SemiBold.ttf", 20},
        [F_SMALL] = {"Inter-Regular.ttf",  18},
        [F_BADGE] = {"Inter-SemiBold.ttf", 15},
    };
    for (int i = 0; i < F_COUNT; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", ui_font_dir, spec[i].file);
        fonts[i] = TTF_OpenFont(path, spec[i].size);
        if (!fonts[i]) {
            fprintf(stderr, "terminal: cannot open UI font %s: %s\n", path, TTF_GetError());
            return -1;
        }
        TTF_SetFontHinting(fonts[i], TTF_HINTING_LIGHT);
    }

    char mpath[1024];
    snprintf(mpath, sizeof mpath, "%s/JetBrainsMono-Regular.ttf", mono_font_dir);
    mono_reg = TTF_OpenFont(mpath, mono_pt);
    if (!mono_reg) {
        fprintf(stderr, "terminal: cannot open mono font %s: %s\n", mpath, TTF_GetError());
        return -1;
    }
    TTF_SetFontHinting(mono_reg, TTF_HINTING_LIGHT);

    snprintf(mpath, sizeof mpath, "%s/JetBrainsMono-Bold.ttf", mono_font_dir);
    mono_bold = TTF_OpenFont(mpath, mono_pt);
    if (mono_bold)
        TTF_SetFontHinting(mono_bold, TTF_HINTING_LIGHT);

    int adv = 0;
    if (TTF_GlyphMetrics(mono_reg, 'M', NULL, NULL, NULL, NULL, &adv) == 0 && adv > 0)
        cell_w = adv;
    else
        TTF_SizeUTF8(mono_reg, "M", &cell_w, NULL);
    cell_h = TTF_FontHeight(mono_reg);
    if (cell_w < 6) cell_w = 10;
    if (cell_h < 10) cell_h = 20;

    for (int i = 0; i < ICON_COUNT; i++) {
        char ipath[1024];
        snprintf(ipath, sizeof ipath, "%s/%s-%d.png", icon_dir, ICON_NAMES[i], ICON_SM);
        SDL_Surface *surf = IMG_Load(ipath);
        if (!surf)
            continue;
        icon_tex[i] = SDL_CreateTextureFromSurface(R, surf);
        SDL_FreeSurface(surf);
        if (icon_tex[i])
            SDL_SetTextureBlendMode(icon_tex[i], SDL_BLENDMODE_BLEND);
    }
    return 0;
}

void gfx_frame(void) { frame_no++; }

void gfx_quit(void)
{
    for (int i = 0; i < ICON_COUNT; i++)
        if (icon_tex[i]) SDL_DestroyTexture(icon_tex[i]);
    for (int i = 0; i < GLYPH_CACHE; i++)
        if (gcache[i].t) SDL_DestroyTexture(gcache[i].t);
    for (int i = 0; i < TEXT_CACHE; i++)
        if (tcache[i].s) {
            SDL_DestroyTexture(tcache[i].t);
            free(tcache[i].s);
        }
    for (int i = 0; i <= MAX_RADIUS; i++)
        if (corner[i]) SDL_DestroyTexture(corner[i]);
    for (int i = 0; i < F_COUNT; i++)
        if (fonts[i]) TTF_CloseFont(fonts[i]);
    if (mono_reg) TTF_CloseFont(mono_reg);
    if (mono_bold) TTF_CloseFont(mono_bold);
    TTF_Quit();
    IMG_Quit();
}
