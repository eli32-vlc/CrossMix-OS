#ifndef OSK_H
#define OSK_H

#include "anim.h"
#include "gfx.h"
#include "input.h"

typedef enum {
    OSK_LAYER_LOWER = 0,
    OSK_LAYER_UPPER = 1,
    OSK_LAYER_SYM   = 2,
    OSK_LAYER_COUNT = 3
} OskLayer;

typedef struct {
    int open;
    int key;
    int col_hint;
    OskLayer layer;
    int ctrl_armed;
    Spring slide;      /* 0 hidden, 1 visible */
    Spring kx, ky, kw; /* focus pill in grid units */
} Osk;

/* Result of pressing a key on the OSK: bytes to send to the PTY. */
typedef struct {
    char bytes[8];
    int len;
    int close_osk;
} OskEmit;

void osk_init(Osk *o);
void osk_set_open(Osk *o, int open);
void osk_toggle(Osk *o);
void osk_cycle_layer(Osk *o);
void osk_toggle_ctrl(Osk *o);
int osk_step(Osk *o, float dt);
int osk_moving(const Osk *o);
/* Returns 1 if the button was handled by the OSK; fills emit if bytes should be sent. */
int osk_handle(Osk *o, Button b, int app_cursor_keys, OskEmit *emit);
/* Sheet top Y coordinate (in 720p logical coordinates) for current animation state. */
float osk_top_y(const Osk *o);
int osk_open_height(void);
void osk_draw(const Osk *o);

#endif
