#define _GNU_SOURCE
#include "input.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define PAD_NAME "TRIMUI Player1"
#define REPEAT_DELAY 300
#define REPEAT_RATE 75
#define REPEAT_FAST 40   /* after one second of holding */

static int fd = -1;
static int held[BTN_COUNT];
static Uint32 held_since[BTN_COUNT], next_rep[BTN_COUNT];
static Button queue[32];
static int qn;

static void push(Button b)
{
    if (qn < (int)(sizeof queue / sizeof queue[0]))
        queue[qn++] = b;
}

static int repeats(Button b) { return b == BTN_UP || b == BTN_DOWN || b == BTN_LEFT || b == BTN_RIGHT; }

static void set_state(Button b, int down, Uint32 now)
{
    if (b <= BTN_NONE || b >= BTN_COUNT)
        return;
    if (down && !held[b]) {
        held[b] = 1;
        held_since[b] = now;
        next_rep[b] = now + REPEAT_DELAY;
        push(b);
    } else if (!down) {
        held[b] = 0;
    }
}

int input_open(void)
{
    DIR *d = opendir("/dev/input");
    if (!d)
        return -1;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (strncmp(de->d_name, "event", 5))
            continue;
        char path[300], name[128] = {0};
        snprintf(path, sizeof path, "/dev/input/%s", de->d_name);
        int f = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (f < 0)
            continue;
        if (ioctl(f, EVIOCGNAME(sizeof name - 1), name) >= 0 && !strcmp(name, PAD_NAME)) {
            fd = f;
            break;
        }
        close(f);
    }
    closedir(d);
    if (fd < 0)
        fprintf(stderr, "launcher: gamepad \"%s\" not found, using keyboard\n", PAD_NAME);
    return fd;
}

static Button key_button(int code)
{
    switch (code) {
    case BTN_EAST: return BTN_A;      /* 305 */
    case BTN_SOUTH: return BTN_B;     /* 304 */
    case BTN_WEST: return BTN_X;      /* 308 */
    case BTN_NORTH: return BTN_Y;     /* 307 */
    case BTN_TL: return BTN_L;
    case BTN_TR: return BTN_R;
    case BTN_SELECT: return BTN_SELECT;
    case BTN_START: return BTN_START;
    case BTN_MODE: return BTN_MENU;
    default: return BTN_NONE;
    }
}

int input_poll(Uint32 now, Button *out, int max)
{
    if (fd >= 0) {
        struct input_event ev[32];
        for (;;) {
            ssize_t n = read(fd, ev, sizeof ev);
            if (n <= 0) {
                if (n < 0 && errno != EAGAIN)
                    fprintf(stderr, "launcher: gamepad read failed: %s\n", strerror(errno));
                break;
            }
            for (size_t i = 0; i < (size_t)n / sizeof ev[0]; i++) {
                if (ev[i].type == EV_KEY && ev[i].value != 2)
                    set_state(key_button(ev[i].code), ev[i].value, now);
                else if (ev[i].type == EV_ABS && ev[i].code == ABS_HAT0X) {
                    set_state(BTN_LEFT, ev[i].value < 0, now);
                    set_state(BTN_RIGHT, ev[i].value > 0, now);
                } else if (ev[i].type == EV_ABS && ev[i].code == ABS_HAT0Y) {
                    set_state(BTN_UP, ev[i].value < 0, now);
                    set_state(BTN_DOWN, ev[i].value > 0, now);
                }
            }
        }
    }
    for (int b = 1; b < BTN_COUNT; b++) {
        if (held[b] && repeats(b) && (Sint32)(now - next_rep[b]) >= 0) {
            push((Button)b);
            next_rep[b] = now + (now - held_since[b] > 1000 ? REPEAT_FAST : REPEAT_RATE);
        }
    }
    int n = qn < max ? qn : max;
    memcpy(out, queue, sizeof(Button) * (size_t)n);
    qn = 0;
    return n;
}

int input_next_repeat(Uint32 now)
{
    int best = -1;
    for (int b = 1; b < BTN_COUNT; b++) {
        if (!held[b] || !repeats(b))
            continue;
        int wait = (Sint32)(next_rep[b] - now) > 0 ? (int)(next_rep[b] - now) : 0;
        if (best < 0 || wait < best)
            best = wait;
    }
    return best;
}

void input_sdl_key(const SDL_KeyboardEvent *e, Uint32 now)
{
    if (e->repeat)
        return;
    Button b = BTN_NONE;
    switch (e->keysym.sym) {
    case SDLK_UP: b = BTN_UP; break;
    case SDLK_DOWN: b = BTN_DOWN; break;
    case SDLK_LEFT: b = BTN_LEFT; break;
    case SDLK_RIGHT: b = BTN_RIGHT; break;
    case SDLK_RETURN: case SDLK_a: b = BTN_A; break;
    case SDLK_BACKSPACE: case SDLK_b: b = BTN_B; break;
    case SDLK_x: b = BTN_X; break;
    case SDLK_y: b = BTN_Y; break;
    case SDLK_q: b = BTN_L; break;
    case SDLK_e: b = BTN_R; break;
    case SDLK_s: b = BTN_START; break;
    case SDLK_m: b = BTN_MENU; break;
    default: break;
    }
    set_state(b, e->type == SDL_KEYDOWN, now);
}

void input_inject(Button b) { push(b); }

void input_close(void)
{
    if (fd >= 0)
        close(fd);
    fd = -1;
}
