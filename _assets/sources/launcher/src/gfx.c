#define _GNU_SOURCE
#include "gfx.h"

#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static SDL_Renderer *R;
static TTF_Font *fonts[F_COUNT];
static Uint32 frame_no;

/* ---------- text ---------- */

#define TEXT_CACHE 1024
typedef struct {
    char *s;
    int font, w, h;
    Uint32 used;
    SDL_Texture *t;
} TextEnt;
static TextEnt tcache[TEXT_CACHE];

static Uint32 hash(int font, const char *s)
{
    Uint32 h = 2166136261u ^ (Uint32)font;
    for (; *s; s++)
        h = (h ^ (Uint8)*s) * 16777619u;
    return h;
}

static void text_evict(void)
{
    /* Drop entries not drawn in the last few seconds. */
    for (int i = 0; i < TEXT_CACHE; i++) {
        if (tcache[i].s && frame_no - tcache[i].used > 240) {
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
    Uint32 h = hash(font, s);
    for (int probe = 0; probe < 16; probe++) {
        TextEnt *e = &tcache[(h + (Uint32)probe) % TEXT_CACHE];
        if (e->s && e->font == font && !strcmp(e->s, s)) {
            e->used = frame_no;
            return e;
        }
        if (!e->s) {
            SDL_Color white = {255, 255, 255, 255};
            SDL_Surface *surf = TTF_RenderUTF8_Blended(fonts[font], s, white);
            if (!surf) {
                fprintf(stderr, "launcher: text render failed: %s\n", TTF_GetError());
                return NULL;
            }
            e->t = SDL_CreateTextureFromSurface(R, surf);
            e->w = surf->w;
            e->h = surf->h;
            SDL_FreeSurface(surf);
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
    while (lo > 0 && s[lo - 1] == ' ')
        lo--;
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

/* ---------- shapes ---------- */

#define MAX_RADIUS 96
static SDL_Texture *corner[MAX_RADIUS + 1];

/* Quarter disc (top-left corner) with 4x4 supersampled coverage. */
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
                    float fx = r - (x + (sx + 0.5f) / 4), fy = r - (y + (sy + 0.5f) / 4);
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

void fill_rrect(float fx, float fy, float fw, float fh, float radius, Col c)
{
    if (c.a == 0 || fw <= 0 || fh <= 0)
        return;
    /* Whole pixels so the pieces meet without seams or double-blended edges. */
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
    SDL_Rect body[3] = { {x + r, y, w - 2 * r, r}, {x, y + r, w, h - 2 * r}, {x + r, y + h - r, w - 2 * r, r} };
    SDL_RenderFillRects(R, body, 3);
}

void fill_circle(float cx, float cy, float radius, Col c)
{
    fill_rrect(cx - radius, cy - radius, radius * 2, radius * 2, radius, c);
}

/* ---------- images ---------- */

#define IMG_CACHE 96
#define IMG_MAX_SIDE 512
typedef struct {
    char *path;
    ImgState st;
    SDL_Texture *t;
    SDL_Surface *decoded;  /* set by the worker, uploaded on the main thread */
    int w, h, queued;
    Uint32 used;
} ImgEnt;

static ImgEnt icache[IMG_CACHE];
static SDL_mutex *lock;
static SDL_cond *cond;
static SDL_Thread *worker;
static int quit_worker, pending;
static int wake[2] = {-1, -1};

static SDL_Surface *decode(const char *path)
{
    SDL_Surface *raw = IMG_Load(path);
    if (!raw)
        return NULL;
    SDL_Surface *s = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(raw);
    if (!s)
        return NULL;
    int side = s->w > s->h ? s->w : s->h;
    if (side > IMG_MAX_SIDE) {
        float k = (float)IMG_MAX_SIDE / side;
        SDL_Surface *d = SDL_CreateRGBSurfaceWithFormat(0, (int)(s->w * k), (int)(s->h * k), 32, SDL_PIXELFORMAT_RGBA32);
        if (d && SDL_SoftStretchLinear(s, NULL, d, NULL) == 0) {
            SDL_FreeSurface(s);
            s = d;
        } else if (d) {
            SDL_FreeSurface(d);
        }
    }
    return s;
}

static int worker_main(void *arg)
{
    (void)arg;
    SDL_LockMutex(lock);
    for (;;) {
        ImgEnt *job = NULL;
        Uint32 newest = 0;
        /* Most recently requested first: that is what is on screen now. */
        for (int i = 0; i < IMG_CACHE; i++)
            if (icache[i].queued && (!job || icache[i].used - newest < 0x80000000u)) {
                job = &icache[i];
                newest = icache[i].used;
            }
        if (!job) {
            if (quit_worker)
                break;
            SDL_CondWait(cond, lock);
            continue;
        }
        char *path = strdup(job->path);
        job->queued = 0;
        SDL_UnlockMutex(lock);
        SDL_Surface *s = decode(path);
        SDL_LockMutex(lock);
        /* The slot may have been reused while decoding. */
        if (job->path && !strcmp(job->path, path)) {
            job->decoded = s;
            if (!s)
                job->st = IMG_MISSING;
        } else if (s) {
            SDL_FreeSurface(s);
        }
        free(path);
        pending--;
        SDL_UnlockMutex(lock);
        if (write(wake[1], "x", 1) < 0 && errno != EAGAIN)
            fprintf(stderr, "launcher: wake pipe: %s\n", strerror(errno));
        SDL_LockMutex(lock);
    }
    SDL_UnlockMutex(lock);
    return 0;
}

SDL_Texture *image_get(const char *path, int *w, int *h, ImgState *st)
{
    if (!path) {
        *st = IMG_MISSING;
        return NULL;
    }
    SDL_LockMutex(lock);
    ImgEnt *slot = NULL, *lru = NULL;
    for (int i = 0; i < IMG_CACHE; i++) {
        ImgEnt *e = &icache[i];
        if (e->path && !strcmp(e->path, path)) {
            slot = e;
            break;
        }
        if (!e->path) {
            if (!lru || lru->path)
                lru = e;
        } else if (!e->queued && (!lru || (lru->path && e->used < lru->used))) {
            lru = e;
        }
    }
    if (!slot && lru) {
        slot = lru;
        if (slot->t)
            SDL_DestroyTexture(slot->t);
        if (slot->decoded)
            SDL_FreeSurface(slot->decoded);
        free(slot->path);
        memset(slot, 0, sizeof *slot);
        slot->path = strdup(path);
        slot->st = IMG_PENDING;
        slot->queued = 1;
        pending++;
        SDL_CondSignal(cond);
    }
    SDL_Texture *t = NULL;
    if (slot) {
        slot->used = frame_no;
        *st = slot->st;
        t = slot->t;
        *w = slot->w;
        *h = slot->h;
    } else {
        *st = IMG_PENDING;
    }
    SDL_UnlockMutex(lock);
    return t;
}

int image_pump(void)
{
    char buf[64];
    while (read(wake[0], buf, sizeof buf) > 0) {
    }
    int n = 0;
    SDL_LockMutex(lock);
    for (int i = 0; i < IMG_CACHE; i++) {
        ImgEnt *e = &icache[i];
        if (!e->decoded)
            continue;
        e->t = SDL_CreateTextureFromSurface(R, e->decoded);
        e->w = e->decoded->w;
        e->h = e->decoded->h;
        SDL_FreeSurface(e->decoded);
        e->decoded = NULL;
        e->st = e->t ? IMG_READY : IMG_MISSING;
        if (e->t)
            SDL_SetTextureBlendMode(e->t, SDL_BLENDMODE_BLEND);
        n++;
    }
    SDL_UnlockMutex(lock);
    return n;
}

int image_busy(void)
{
    SDL_LockMutex(lock);
    int p = pending;
    SDL_UnlockMutex(lock);
    return p;
}

int image_wake_fd(void) { return wake[0]; }

void draw_image_fit(SDL_Texture *t, int w, int h, SDL_FRect box, float alpha)
{
    if (!t || alpha <= 0)
        return;
    float k = fminf(box.w / w, box.h / h);
    SDL_FRect d = { box.x + (box.w - w * k) / 2, box.y + (box.h - h * k) / 2, w * k, h * k };
    SDL_SetTextureAlphaMod(t, (Uint8)(alpha * 255));
    SDL_RenderCopyF(R, t, NULL, &d);
}

/* ---------- lifetime ---------- */

int gfx_init(SDL_Renderer *r, const char *font_dir)
{
    R = r;
    if (TTF_Init() != 0) {
        fprintf(stderr, "launcher: TTF_Init: %s\n", TTF_GetError());
        return -1;
    }
    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
    static const struct { const char *file; int size; } spec[F_COUNT] = {
        [F_TITLE] = {"Inter-SemiBold.ttf", 40}, [F_BODY] = {"Inter-Regular.ttf", 26},
        [F_BODY_BOLD] = {"Inter-SemiBold.ttf", 26}, [F_SMALL] = {"Inter-Regular.ttf", 20},
        [F_TAB] = {"Inter-SemiBold.ttf", 22}, [F_CARD] = {"Inter-Regular.ttf", 22},
        [F_HERO] = {"Inter-SemiBold.ttf", 64},
    };
    for (int i = 0; i < F_COUNT; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", font_dir, spec[i].file);
        fonts[i] = TTF_OpenFont(path, spec[i].size);
        if (!fonts[i]) {
            fprintf(stderr, "launcher: cannot open font %s: %s\n", path, TTF_GetError());
            return -1;
        }
        TTF_SetFontHinting(fonts[i], TTF_HINTING_LIGHT);
    }
    if (pipe2(wake, O_NONBLOCK | O_CLOEXEC) != 0) {
        fprintf(stderr, "launcher: pipe: %s\n", strerror(errno));
        return -1;
    }
    lock = SDL_CreateMutex();
    cond = SDL_CreateCond();
    worker = SDL_CreateThread(worker_main, "images", NULL);
    return worker ? 0 : -1;
}

void gfx_frame(void) { frame_no++; }

void gfx_quit(void)
{
    SDL_LockMutex(lock);
    quit_worker = 1;
    for (int i = 0; i < IMG_CACHE; i++)
        icache[i].queued = 0;
    SDL_CondSignal(cond);
    SDL_UnlockMutex(lock);
    SDL_WaitThread(worker, NULL);
    for (int i = 0; i < IMG_CACHE; i++) {
        if (icache[i].t) SDL_DestroyTexture(icache[i].t);
        if (icache[i].decoded) SDL_FreeSurface(icache[i].decoded);
        free(icache[i].path);
    }
    for (int i = 0; i < TEXT_CACHE; i++)
        if (tcache[i].s) {
            SDL_DestroyTexture(tcache[i].t);
            free(tcache[i].s);
        }
    for (int i = 0; i <= MAX_RADIUS; i++)
        if (corner[i]) SDL_DestroyTexture(corner[i]);
    for (int i = 0; i < F_COUNT; i++)
        if (fonts[i]) TTF_CloseFont(fonts[i]);
    TTF_Quit();
    IMG_Quit();
}
