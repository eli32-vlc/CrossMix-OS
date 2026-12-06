#ifndef INPUT_H
#define INPUT_H
#include <SDL2/SDL.h>

typedef enum {
    PAD_NONE,
    PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT,
    PAD_A, PAD_B, PAD_X, PAD_Y,
    PAD_L, PAD_R,
    PAD_START, PAD_SELECT, PAD_MENU,
    PAD_COUNT
} Button;

/* Opens the TrimUI gamepad (evdev "TRIMUI Player1"). Returns fd or -1. */
int input_open(void);
/* Collect presses (including auto-repeat for D-pad and L/R) into out[]. */
int input_poll(Uint32 now_ms, Button *out, int max);
/* Milliseconds until next auto-repeat is due, or -1. */
int input_next_repeat(Uint32 now_ms);
/* Queue a press programmatically (scripted runs / dev keyboard bridge). */
void input_inject(Button b);
/* Turns auto-repeat for one button on or off (L toggles Ctrl in the keyboard). */
void input_set_repeat(Button b, int on);
void input_close(void);

#endif
