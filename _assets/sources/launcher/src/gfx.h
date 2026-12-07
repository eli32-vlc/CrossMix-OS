#ifndef GFX_H
#define GFX_H
#include <SDL2/SDL.h>

typedef struct { Uint8 r, g, b, a; } Col;

enum { F_TITLE, F_BODY, F_BODY_BOLD, F_SMALL, F_TAB, F_CARD, F_HERO, F_COUNT };
enum { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT };
typedef enum { IMG_PENDING, IMG_READY, IMG_MISSING } ImgState;

int gfx_init(SDL_Renderer *r, const char *font_dir);
void gfx_quit(void);
void gfx_frame(void);               /* call once per rendered frame */

int text_width(int font, const char *s);
int font_height(int font);
/* Draws s with its top at y; max_w > 0 truncates with an ellipsis. */
void draw_text(int font, const char *s, float x, float y, Col c, int align, int max_w);

void fill_rrect(float x, float y, float w, float h, float radius, Col c);
void fill_circle(float cx, float cy, float radius, Col c);

/* Asynchronous image cache. image_get requests a decode and returns the
 * texture once it is uploaded. */
SDL_Texture *image_get(const char *path, int *w, int *h, ImgState *st);
int image_pump(void);              /* uploads finished decodes; returns how many */
int image_busy(void);              /* decodes still queued or running */
int image_wake_fd(void);           /* readable when a decode finished */
void draw_image_fit(SDL_Texture *t, int w, int h, SDL_FRect box, float alpha);

static inline Col col_alpha(Col c, float a)
{
    float v = c.a * a;
    c.a = (Uint8)(v < 0 ? 0 : v > 255 ? 255 : v);
    return c;
}
static inline Col col_mix(Col a, Col b, float t)
{
    Col c = { (Uint8)(a.r + (b.r - a.r) * t), (Uint8)(a.g + (b.g - a.g) * t),
              (Uint8)(a.b + (b.b - a.b) * t), (Uint8)(a.a + (b.a - a.a) * t) };
    return c;
}
#endif
