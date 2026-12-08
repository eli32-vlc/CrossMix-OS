#define _GNU_SOURCE
#include "input.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define PAD_NAME "TRIMUI Player1"
#define REPEAT_DELAY 300
#define REPEAT_RATE 75
#define REPEAT_FAST 40   /* after one second of holding */

static int fd = -1, had_pad, dropping, gap_init;
static Uint32 reopen_at;
static long long gap_ref;  /* boottime - monotonic, grows while suspended */
static int held[PAD_COUNT];
static Uint32 held_since[PAD_COUNT], next_rep[PAD_COUNT];
static struct input_absinfo stick[2];  /* left stick X, Y; maximum 0 = none */
static int hat[2], stick_v[2], stick_dir[2], stick_moved, deadzone;

void input_set_deadzone(int pct) { deadzone = pct < 0 ? 0 : pct > 90 ? 90 : pct; }
static Button queue[32];
static int qn;

static void push(Button b)
{
    if (qn < (int)(sizeof queue / sizeof queue[0]))
        queue[qn++] = b;
}

static int repeats(Button b) { return b == PAD_UP || b == PAD_DOWN || b == PAD_LEFT || b == PAD_RIGHT; }

static void set_state(Button b, int down, Uint32 now)
{
    if (b <= PAD_NONE || b >= PAD_COUNT)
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
            had_pad = 1;
            for (int i = 0; i < 2; i++)
                if (ioctl(f, EVIOCGABS(ABS_X + i), &stick[i]) < 0)
                    memset(&stick[i], 0, sizeof stick[i]);
            break;
        }
        close(f);
    }
    closedir(d);
    if (fd < 0)
        fprintf(stderr, "launcher: gamepad \"%s\" not found, using keyboard\n", PAD_NAME);
    return fd;
}

int input_fd(void) { return fd; }

static long long clock_ms(clockid_t c)
{
    struct timespec t;
    clock_gettime(c, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static Button key_button(int code);
static void stick_update(void);
static void dirs_update(Uint32 now);

/* Reads the pad's real state after lost events (SYN_DROPPED or a wake from
 * sleep) so no button stays held and auto-repeats on its own. */
static void resync(Uint32 now)
{
    static const int codes[] = {BTN_EAST, BTN_SOUTH, BTN_WEST, BTN_NORTH, BTN_TL, BTN_TR,
                                BTN_SELECT, BTN_START, BTN_MODE};
    unsigned char bits[KEY_MAX / 8 + 1];
    memset(bits, 0, sizeof bits);
    int have = fd >= 0 && ioctl(fd, EVIOCGKEY(sizeof bits), bits) >= 0;
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++) {
        int c = codes[i];
        if (!have || !(bits[c / 8] & (1 << (c % 8))))
            set_state(key_button(c), 0, now);
    }
    struct input_absinfo a;
    for (int i = 0; i < 2; i++) {
        hat[i] = fd >= 0 && ioctl(fd, EVIOCGABS(ABS_HAT0X + i), &a) >= 0 ? (a.value < 0 ? -1 : a.value > 0) : 0;
        if (stick[i].maximum && fd >= 0 && ioctl(fd, EVIOCGABS(ABS_X + i), &a) >= 0)
            stick_v[i] = a.value;
    }
    stick_moved = 0;
    stick_update();
    dirs_update(now);
}

static Button key_button(int code)
{
    switch (code) {
    case BTN_EAST: return PAD_A;      /* 305 */
    case BTN_SOUTH: return PAD_B;     /* 304 */
    case BTN_WEST: return PAD_X;      /* 308 */
    case BTN_NORTH: return PAD_Y;     /* 307 */
    case BTN_TL: return PAD_L;
    case BTN_TR: return PAD_R;
    case BTN_SELECT: return PAD_SELECT;
    case BTN_START: return PAD_START;
    case BTN_MODE: return PAD_MENU;
    default: return PAD_NONE;
    }
}

/* Past the dead zone, the stick counts as a D-pad press past half travel and lets go below 30%,
 * along its dominant axis only so diagonals don't move two ways. */
static void stick_update(void)
{
    int off[2];
    for (int i = 0; i < 2; i++) {
        int half = (stick[i].maximum - stick[i].minimum) / 2;
        off[i] = half > 0 ? (stick_v[i] - (stick[i].minimum + half)) * 100 / half : 0;
        /* Travel inside the dead zone reads as centred; the rest is rescaled to 0-100. */
        int a = abs(off[i]) - deadzone;
        off[i] = a <= 0 ? 0 : (off[i] < 0 ? -1 : 1) * a * 100 / (100 - deadzone);
    }
    int dom = abs(off[0]) >= abs(off[1]) ? 0 : 1;
    for (int i = 0; i < 2; i++) {
        int a = abs(off[i]), d = off[i] < 0 ? -1 : 1;
        if (i != dom || a < 30)
            stick_dir[i] = 0;
        else if (a > 50)
            stick_dir[i] = d;
        else if (stick_dir[i] != d)
            stick_dir[i] = 0;
    }
}

static void dirs_update(Uint32 now)
{
    int x = hat[0] ? hat[0] : stick_dir[0], y = hat[1] ? hat[1] : stick_dir[1];
    set_state(PAD_LEFT, x < 0, now);
    set_state(PAD_RIGHT, x > 0, now);
    set_state(PAD_UP, y < 0, now);
    set_state(PAD_DOWN, y > 0, now);
}

int input_poll(Uint32 now, Button *out, int max)
{
    long long gap = clock_ms(CLOCK_BOOTTIME) - clock_ms(CLOCK_MONOTONIC);
    if (!gap_init) {
        gap_init = 1;
        gap_ref = gap;
    } else if (gap - gap_ref > 500) {
        resync(now);   /* the device slept since the last poll */
        gap_ref = gap;
    }
    if (fd < 0 && had_pad && (Sint32)(now - reopen_at) >= 0) {
        reopen_at = now + 1000;
        if (input_open() >= 0)
            resync(now);
    }
    if (fd >= 0) {
        struct input_event ev[32];
        for (;;) {
            ssize_t n = read(fd, ev, sizeof ev);
            if (n <= 0) {
                if (n < 0 && errno != EAGAIN && errno != EINTR) {
                    fprintf(stderr, "launcher: gamepad read failed: %s\n", strerror(errno));
                    if (errno == ENODEV || errno == EBADF) {
                        close(fd);
                        fd = -1;
                        reopen_at = now;
                        resync(now);
                    }
                }
                break;
            }
            for (size_t i = 0; i < (size_t)n / sizeof ev[0]; i++) {
                if (ev[i].type == EV_SYN && ev[i].code == SYN_DROPPED) {
                    dropping = 1;
                    continue;
                }
                if (dropping) {
                    if (ev[i].type == EV_SYN && ev[i].code == SYN_REPORT) {
                        dropping = 0;
                        resync(now);
                    }
                    continue;
                }
                if (ev[i].type == EV_KEY && ev[i].value != 2)
                    set_state(key_button(ev[i].code), ev[i].value, now);
                else if (ev[i].type == EV_ABS && (ev[i].code == ABS_HAT0X || ev[i].code == ABS_HAT0Y)) {
                    hat[ev[i].code - ABS_HAT0X] = ev[i].value < 0 ? -1 : ev[i].value > 0;
                    dirs_update(now);
                } else if (ev[i].type == EV_ABS && (ev[i].code == ABS_X || ev[i].code == ABS_Y)) {
                    stick_v[ev[i].code - ABS_X] = ev[i].value;
                    stick_moved = 1;
                } else if (ev[i].type == EV_SYN && stick_moved) {
                    stick_moved = 0;
                    stick_update();
                    dirs_update(now);
                }
            }
            /* Both axes of one stick report together; act once per report. */
            if (stick_moved) {
                stick_moved = 0;
                stick_update();
                dirs_update(now);
            }
        }
    }
    for (int b = 1; b < PAD_COUNT; b++) {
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
    for (int b = 1; b < PAD_COUNT; b++) {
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
    Button b = PAD_NONE;
    switch (e->keysym.sym) {
    case SDLK_UP: b = PAD_UP; break;
    case SDLK_DOWN: b = PAD_DOWN; break;
    case SDLK_LEFT: b = PAD_LEFT; break;
    case SDLK_RIGHT: b = PAD_RIGHT; break;
    case SDLK_RETURN: case SDLK_a: b = PAD_A; break;
    case SDLK_BACKSPACE: case SDLK_b: b = PAD_B; break;
    case SDLK_x: b = PAD_X; break;
    case SDLK_y: b = PAD_Y; break;
    case SDLK_q: b = PAD_L; break;
    case SDLK_e: b = PAD_R; break;
    case SDLK_s: b = PAD_START; break;
    case SDLK_m: b = PAD_MENU; break;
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
