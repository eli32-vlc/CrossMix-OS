#ifndef INPUT_H
#define INPUT_H
#include <SDL2/SDL.h>

typedef enum { BTN_NONE, BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_A, BTN_B, BTN_X, BTN_Y,
               BTN_L, BTN_R, BTN_START, BTN_SELECT, BTN_MENU, BTN_COUNT } Button;

/* Opens the TrimUI gamepad (evdev). Returns its fd, or -1 when there is none
 * (desktop builds use the SDL keyboard instead). */
int input_open(void);
/* Collect presses (including auto-repeat for the d-pad) into out[]; returns count. */
int input_poll(Uint32 now_ms, Button *out, int max);
/* Feed an SDL keyboard event (desktop builds). */
void input_sdl_key(const SDL_KeyboardEvent *e, Uint32 now_ms);
/* Milliseconds until the next auto-repeat is due, or -1. */
int input_next_repeat(Uint32 now_ms);
/* Queue a press as if it came from the gamepad (scripted runs). */
void input_inject(Button b);
void input_close(void);
#endif
