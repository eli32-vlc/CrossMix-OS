#define _GNU_SOURCE
#include "haptic.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <unistd.h>

/* TrimUI keeps its settings in a SysV shared block (libshmvar): 20 int32 in
 * shmvar key order; rumblelevel is #12, rumbleswitch is #17. */
#define SHM_KEY 0x4e4f4d4b
#define SHM_RUMBLE_LEVEL 12
#define SHM_RUMBLE_SWITCH 17
#define MOTOR "/sys/class/gpio/gpio227/value"

static int motor = -1;
static const volatile int *shm;
static Uint32 off_at;
static int on;

void haptic_init(void)
{
    motor = open(MOTOR, O_WRONLY | O_CLOEXEC);
    if (motor < 0) {
        fprintf(stderr, "launcher: no rumble motor (%s: %s)\n", MOTOR, strerror(errno));
        return;
    }
    int id = shmget(SHM_KEY, 0, 0);
    void *p = id >= 0 ? shmat(id, NULL, SHM_RDONLY) : (void *)-1;
    if (p == (void *)-1)
        fprintf(stderr, "launcher: TrimUI settings block not found (%s), rumble stays off\n", strerror(errno));
    else
        shm = p;
}

static void set_motor(int v)
{
    if (motor < 0)
        return;
    if (pwrite(motor, v ? "1" : "0", 1, 0) != 1)
        fprintf(stderr, "launcher: rumble write failed: %s\n", strerror(errno));
    on = v;
}

void haptic_play(HapticKind k, Uint32 now)
{
    if (motor < 0 || !shm || !shm[SHM_RUMBLE_SWITCH] || shm[SHM_RUMBLE_LEVEL] <= 0)
        return;
    /* The motor is on/off only, so strength is pulse length. */
    Uint32 ms = k == HAPTIC_CONFIRM ? 28 : 14;
    set_motor(1);
    off_at = now + ms;
}

int haptic_update(Uint32 now)
{
    if (!on)
        return -1;
    if ((Sint32)(now - off_at) >= 0) {
        set_motor(0);
        return -1;
    }
    return (int)(off_at - now);
}

void haptic_close(void)
{
    if (on)
        set_motor(0);
    if (motor >= 0)
        close(motor);
    if (shm)
        shmdt((const void *)shm);
}
