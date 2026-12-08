#ifndef INPUT_H
#define INPUT_H
#include <SDL2/SDL.h>

typedef enum { PAD_NONE, PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_A, PAD_B, PAD_X, PAD_Y,
               PAD_L, PAD_R, PAD_START, PAD_SELECT, PAD_MENU, PAD_COUNT } Button;

/* Opens the TrimUI gamepad (evdev). Returns its fd, or -1 when there is none
 * (desktop builds use the SDL keyboard instead). */
int input_open(void);
/* Current gamepad fd; it changes if the device is reopened after a wake. */
int input_fd(void);
/* Collect presses (including auto-repeat for the d-pad) into out[]; returns count. */
/* Percent of stick travel ignored around the centre (RetroArch's analog dead zone). */
void input_set_deadzone(int pct);
int input_poll(Uint32 now_ms, Button *out, int max);
/* Feed an SDL keyboard event (desktop builds). */
void input_sdl_key(const SDL_KeyboardEvent *e, Uint32 now_ms);
/* Milliseconds until the next auto-repeat is due, or -1. */
int input_next_repeat(Uint32 now_ms);
/* Queue a press as if it came from the gamepad (scripted runs). */
void input_inject(Button b);
void input_close(void);
#endif
