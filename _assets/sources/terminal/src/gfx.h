#ifndef GFX_H
#define GFX_H
#include <SDL2/SDL.h>
#include <stdint.h>

typedef struct { Uint8 r, g, b, a; } Col;

enum { F_TITLE, F_KEY, F_SMALL, F_BADGE, F_COUNT };
enum { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT };

typedef enum {
    ICON_TERMINAL,
    ICON_KEYBOARD,
    ICON_DELETE,
    ICON_SHIFT,
    ICON_ENTER,
    ICON_SPACE,
    ICON_BATTERY_FULL,
    ICON_BATTERY_MEDIUM,
    ICON_BATTERY_LOW,
    ICON_BATTERY_CHARGING,
    ICON_COUNT
} IconId;

#define ICON_SM 24

int gfx_init(SDL_Renderer *r, const char *ui_font_dir, const char *mono_font_dir,
             const char *icon_dir, int mono_pt);
void gfx_quit(void);
void gfx_frame(void);

int text_width(int font, const char *s);
int font_height(int font);
void draw_text(int font, const char *s, float x, float y, Col c, int align, int max_w);

int mono_cell_w(void);
int mono_cell_h(void);
void draw_glyph(uint32_t cp, int bold, int x, int y, Col c);

void fill_rect(int x, int y, int w, int h, Col c);
void fill_rrect(float x, float y, float w, float h, float radius, Col c);
void draw_icon(IconId id, float x, float y, Col c);

static inline Col col_alpha(Col c, float a)
{
    float v = c.a * a;
    c.a = (Uint8)(v < 0 ? 0 : v > 255 ? 255 : v);
    return c;
}

static inline Col col_mix(Col a, Col b, float t)
{
    Col c = {
        (Uint8)(a.r + (b.r - a.r) * t),
        (Uint8)(a.g + (b.g - a.g) * t),
        (Uint8)(a.b + (b.b - a.b) * t),
        (Uint8)(a.a + (b.a - a.a) * t)
    };
    return c;
}

#endif
