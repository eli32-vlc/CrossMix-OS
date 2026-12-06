#ifndef HAPTIC_H
#define HAPTIC_H
#include <SDL2/SDL.h>
typedef enum { HAPTIC_TICK, HAPTIC_CONFIRM } HapticKind;
void haptic_init(void);
void haptic_play(HapticKind k, Uint32 now_ms);
/* Call every frame: turns the motor off when the pulse is over. Returns ms until then, or -1. */
int haptic_update(Uint32 now_ms);
void haptic_close(void);
#endif
