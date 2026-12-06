/*
 * hapticd - iOS-style haptic ticks for the TrimUI Smart Pro menu (MainUI).
 *
 * The rumble motor is an on/off GPIO, so feel is shaped by pulse length:
 *   selection : short tick on D-pad / stick / L-R moves
 *   repeat    : lighter tick on held-key repeats, rate-limited
 *   impact    : firmer pulse on A (confirm) and B (back)
 *
 * Event driven: one poll() over signalfd, inotify (/dev/input), timerfd
 * (pulse end) and the gamepad. Haptics run only while a process named
 * MainUI exists. MainUI and games open the gamepad when they start, so the
 * IN_OPEN / IN_CLOSE events on /dev/input trigger the MainUI check, and each
 * pulse re-checks that MainUI is still alive; the gamepad is only open and
 * read while MainUI runs. The user's rumble switch and level are read from TrimUI's shared
 * memory (the same values `shmvar rumbleswitch` / `shmvar rumblelevel` show).
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/shm.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#ifndef BTN_DPAD_UP
#define BTN_DPAD_UP 0x220
#define BTN_DPAD_DOWN 0x221
#define BTN_DPAD_LEFT 0x222
#define BTN_DPAD_RIGHT 0x223
#endif

/* TrimUI libshmvar layout: SysV segment of 20 ints. */
#define SHM_SIZE 80
#define SHM_RUMBLELEVEL 12
#define SHM_RUMBLESWITCH 17

#define MIN_PULSE_MS 8

#define BITS_PER_LONG (sizeof(long) * 8)
#define NLONGS(x) (((x) + BITS_PER_LONG - 1) / BITS_PER_LONG)
#define TEST_BIT(bit, arr) (((arr)[(bit) / BITS_PER_LONG] >> ((bit) % BITS_PER_LONG)) & 1UL)

enum pulse { PULSE_SELECTION, PULSE_REPEAT, PULSE_IMPACT };
static const char *pulse_name[] = { "selection", "repeat", "impact" };

static struct {
    const char *input_dir;
    const char *sys_dir;
    const char *dev_name;
    const char *gpio_path;
    const char *ui_comm;
    key_t shm_key;
    int ms[3];         /* pulse length per type */
    int repeat_ms;     /* minimum spacing of repeat ticks */
    int gap_ms;        /* minimum motor-off time between pulses */
    int verbose;
} cfg = {
    "/dev/input", "/sys/class/input", "TRIMUI Player1", "/sys/class/gpio/gpio227/value", "MainUI",
    0x4e4f4d4b, { 12, 9, 22 }, 110, 25, 0,
};

static struct {
    int active;             /* MainUI is running */
    pid_t ui_pid;
    int in_fd;              /* gamepad, only open while active */
    int gpio_fd;
    int gpio_seekable;
    int timer_fd;
    volatile int32_t *shm;
    int shm_err_logged;
    int motor_on;
    enum pulse cur;
    int level;              /* rumble level of the running pulse */
    int64_t pulse_start, motor_off_at, last_tick;
    int dropping;           /* after SYN_DROPPED until SYN_REPORT */
    int hat[2];
    int stick_zone[2];
    struct input_absinfo stick[2];
} st = { .in_fd = -1, .gpio_fd = -1, .timer_fd = -1 };

static void logmsg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("hapticd: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---------------------------------------------------------------- motor */

static int gpio_write(char v)
{
    ssize_t n = st.gpio_seekable ? pwrite(st.gpio_fd, &v, 1, 0) : write(st.gpio_fd, &v, 1);
    if (n == 1)
        return 0;
    logmsg("write %s: %s; haptics off until MainUI restarts", cfg.gpio_path,
           n < 0 ? strerror(errno) : "short write");
    close(st.gpio_fd);
    st.gpio_fd = -1;
    return -1;
}

static void arm_timer(int ms)
{
    struct itimerspec its = { .it_value = { ms / 1000, (long)(ms % 1000) * 1000000L } };
    if (timerfd_settime(st.timer_fd, 0, &its, NULL) < 0)
        logmsg("timerfd_settime: %s", strerror(errno));
}

static void motor_stop(void)
{
    if (!st.motor_on)
        return;
    st.motor_on = 0;
    st.motor_off_at = now_ms();
    arm_timer(0);
    if (st.gpio_fd >= 0)
        gpio_write('0');
    if (cfg.verbose)
        logmsg("motor off");
}

/* Returns the user's rumble level (1..5), or 0 when rumble is off. */
static int user_rumble_level(void)
{
    if (!st.shm) {
        int id = shmget(cfg.shm_key, SHM_SIZE, 0);
        void *p = id < 0 ? (void *)-1 : shmat(id, NULL, SHM_RDONLY);
        if (p == (void *)-1) {
            if (!st.shm_err_logged)
                logmsg("TrimUI settings shm 0x%x unavailable (%s); no haptics until it exists",
                       (unsigned)cfg.shm_key, strerror(errno));
            st.shm_err_logged = 1;
            return 0;
        }
        st.shm = p;
    }
    if (__atomic_load_n(&st.shm[SHM_RUMBLESWITCH], __ATOMIC_ACQUIRE) == 0)
        return 0;
    int level = __atomic_load_n(&st.shm[SHM_RUMBLELEVEL], __ATOMIC_ACQUIRE);
    return level < 0 ? 0 : level > 5 ? 5 : level;
}

/* The motor is on/off only, so strength is pulse length. Level 4 (the
 * default) plays the configured length; each step changes it by 1/12, and no
 * pulse drops below the motor's spin-up time. */
static int pulse_ms(enum pulse type, int level)
{
    int ms = cfg.ms[type] * (8 + level) / 12;
    return ms < MIN_PULSE_MS ? MIN_PULSE_MS : ms;
}

static void deactivate(void);
static int ui_alive(void);

static void pulse(enum pulse type)
{
    int64_t t = now_ms();
    int level;

    if (st.gpio_fd < 0)
        return;
    if (type == PULSE_REPEAT && t - st.last_tick < cfg.repeat_ms)
        return;
    if (st.motor_on) {
        /* Upgrade a running tick to an impact; never stack ticks. */
        if (type == PULSE_IMPACT && st.cur != PULSE_IMPACT) {
            int64_t left = st.pulse_start + pulse_ms(PULSE_IMPACT, st.level) - t;
            st.cur = PULSE_IMPACT;
            arm_timer(left > 0 ? (int)left : 1);
            if (cfg.verbose)
                logmsg("pulse impact (upgrade)");
        }
        return;
    }
    if (type != PULSE_IMPACT && t - st.motor_off_at < cfg.gap_ms)
        return;
    if (!ui_alive()) {
        deactivate();
        return;
    }
    level = user_rumble_level();
    if (!level)
        return;
    if (gpio_write('1') < 0)
        return;
    st.motor_on = 1;
    st.cur = type;
    st.level = level;
    st.pulse_start = st.last_tick = t;
    arm_timer(pulse_ms(type, level));
    if (cfg.verbose)
        logmsg("pulse %s %dms", pulse_name[type], pulse_ms(type, level));
}

/* ---------------------------------------------------------------- input */

static void sync_abs_state(void)
{
    struct input_absinfo ai;
    for (int i = 0; i < 2; i++) {
        st.hat[i] = 0;
        if (ioctl(st.in_fd, EVIOCGABS(ABS_HAT0X + i), &ai) == 0)
            st.hat[i] = ai.value;
        else
            logmsg("EVIOCGABS hat %d: %s; assuming centered", i, strerror(errno));
        st.stick_zone[i] = 0;
        if (ioctl(st.in_fd, EVIOCGABS(ABS_X + i), &st.stick[i]) < 0) {
            /* A zero range disables stick ticks for this axis. */
            logmsg("EVIOCGABS stick %d: %s; stick ticks off", i, strerror(errno));
            memset(&st.stick[i], 0, sizeof(st.stick[i]));
        }
    }
}

/* Stick: tick when the axis enters a direction zone (past 50% of travel),
 * leave it only below 30% so jitter at the edge does not re-trigger. */
static void handle_stick(int axis, int value)
{
    const struct input_absinfo *ai = &st.stick[axis];
    int64_t half = ((int64_t)ai->maximum - ai->minimum) / 2;
    int64_t off = (int64_t)value - (ai->minimum + half);
    int zone = st.stick_zone[axis];

    if (half <= 0)
        return;
    if (off * 10 >= half * 5)
        zone = 1;
    else if (off * 10 <= -half * 5)
        zone = -1;
    else if (off * 10 < half * 3 && off * 10 > -half * 3)
        zone = 0;
    if (zone != st.stick_zone[axis] && zone != 0)
        pulse(PULSE_SELECTION);
    st.stick_zone[axis] = zone;
}

static void handle_event(const struct input_event *ev)
{
    if (ev->type == EV_SYN) {
        if (ev->code == SYN_DROPPED) {
            st.dropping = 1;
        } else if (ev->code == SYN_REPORT && st.dropping) {
            st.dropping = 0;
            sync_abs_state();
        }
        return;
    }
    if (st.dropping)
        return;

    if (ev->type == EV_KEY) {
        switch (ev->code) {
        case BTN_SOUTH: /* B */
        case BTN_EAST:  /* A */
            if (ev->value == 1)
                pulse(PULSE_IMPACT);
            break;
        case BTN_DPAD_UP: case BTN_DPAD_DOWN: case BTN_DPAD_LEFT: case BTN_DPAD_RIGHT:
        case BTN_TL: case BTN_TR:
            if (ev->value == 1)
                pulse(PULSE_SELECTION);
            else if (ev->value == 2)
                pulse(PULSE_REPEAT);
            break;
        }
    } else if (ev->type == EV_ABS) {
        if (ev->code == ABS_HAT0X || ev->code == ABS_HAT0Y) {
            int i = ev->code - ABS_HAT0X;
            if (ev->value != 0)
                pulse(ev->value == st.hat[i] ? PULSE_REPEAT : PULSE_SELECTION);
            st.hat[i] = ev->value;
        } else if (ev->code == ABS_X || ev->code == ABS_Y) {
            handle_stick(ev->code - ABS_X, ev->value);
        }
    }
}

/* Read a sysfs input capability bitmap ("hex words, most significant first"). */
static int read_caps(const char *path, unsigned long *bits, size_t nlongs)
{
    char buf[1024], *tok, *save;
    unsigned long words[64];
    size_t n = 0;
    ssize_t r;
    int fd = open(path, O_RDONLY | O_CLOEXEC);

    if (fd < 0)
        return -1;
    r = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (r <= 0)
        return -1;
    buf[r] = '\0';
    for (tok = strtok_r(buf, " \n", &save); tok && n < 64; tok = strtok_r(NULL, " \n", &save))
        words[n++] = strtoul(tok, NULL, 16);
    memset(bits, 0, nlongs * sizeof(*bits));
    for (size_t i = 0; i < n && i < nlongs; i++)
        bits[i] = words[n - 1 - i];
    return 0;
}

/* The gamepad is the uinput device trimui_inputd creates. Match its name and
 * check that it really is a pad (A/B keys plus a hat) using sysfs only, so
 * discovery never opens other input devices. */
static int open_gamepad(void)
{
    DIR *d = opendir(cfg.sys_dir);
    struct dirent *de;
    int found = -1;

    if (!d) {
        logmsg("opendir %s: %s", cfg.sys_dir, strerror(errno));
        return -1;
    }
    while (found < 0 && (de = readdir(d))) {
        char path[PATH_MAX], name[256];
        unsigned long keys[NLONGS(KEY_MAX + 1)], abs[NLONGS(ABS_MAX + 1)];
        ssize_t n;
        int fd;

        if (strncmp(de->d_name, "event", 5) != 0)
            continue;
        snprintf(path, sizeof(path), "%s/%s/device/name", cfg.sys_dir, de->d_name);
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            continue; /* device removed while scanning */
        n = read(fd, name, sizeof(name) - 1);
        close(fd);
        if (n <= 0)
            continue;
        name[n] = '\0';
        name[strcspn(name, "\n")] = '\0';
        if (strcmp(name, cfg.dev_name) != 0)
            continue;
        snprintf(path, sizeof(path), "%s/%s/device/capabilities/key", cfg.sys_dir, de->d_name);
        if (read_caps(path, keys, NLONGS(KEY_MAX + 1)) < 0)
            continue;
        snprintf(path, sizeof(path), "%s/%s/device/capabilities/abs", cfg.sys_dir, de->d_name);
        if (read_caps(path, abs, NLONGS(ABS_MAX + 1)) < 0)
            continue;
        if (!TEST_BIT(BTN_SOUTH, keys) || !TEST_BIT(BTN_EAST, keys) || !TEST_BIT(ABS_HAT0X, abs))
            continue;
        snprintf(path, sizeof(path), "%s/%s", cfg.input_dir, de->d_name);
        found = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (found < 0)
            logmsg("open %s: %s", path, strerror(errno));
        else if (cfg.verbose)
            logmsg("gamepad %s (%s)", path, name);
    }
    closedir(d);
    return found;
}

static void close_gamepad(void)
{
    if (st.in_fd >= 0)
        close(st.in_fd);
    st.in_fd = -1;
}

/* --------------------------------------------------------------- MainUI */

/* MainUI may close the gamepad before it exits, so the close event alone does
 * not prove it is gone: every pulse re-checks the cached pid first. */
static int ui_alive(void)
{
    char path[32], exe[8];
    snprintf(path, sizeof(path), "/proc/%d/exe", (int)st.ui_pid);
    return readlink(path, exe, sizeof(exe)) > 0;
}

static pid_t ui_find(void)
{
    DIR *d = opendir("/proc");
    struct dirent *de;
    pid_t found = 0;

    if (!d) {
        logmsg("opendir /proc: %s", strerror(errno));
        return 0;
    }
    while (!found && (de = readdir(d))) {
        char path[sizeof(de->d_name) + 16], comm[32], exe[8];
        ssize_t n;
        int fd;

        if (!isdigit((unsigned char)de->d_name[0]))
            continue;
        snprintf(path, sizeof(path), "/proc/%s/comm", de->d_name);
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            continue; /* process exited while scanning */
        n = read(fd, comm, sizeof(comm) - 1);
        close(fd);
        if (n <= 0)
            continue;
        comm[n] = '\0';
        comm[strcspn(comm, "\n")] = '\0';
        if (strcmp(comm, cfg.ui_comm) != 0)
            continue;
        /* An exiting process has already dropped its mm; exe is gone then. */
        snprintf(path, sizeof(path), "/proc/%s/exe", de->d_name);
        if (readlink(path, exe, sizeof(exe)) > 0)
            found = (pid_t)atoi(de->d_name);
    }
    closedir(d);
    return found;
}

static void activate(pid_t pid)
{
    struct stat sb;

    st.active = 1;
    st.ui_pid = pid;
    st.gpio_fd = open(cfg.gpio_path, O_WRONLY | O_CLOEXEC);
    if (st.gpio_fd < 0) {
        logmsg("open %s: %s; no haptics this session", cfg.gpio_path, strerror(errno));
    } else {
        st.gpio_seekable = fstat(st.gpio_fd, &sb) == 0 && !S_ISFIFO(sb.st_mode);
    }
    if (cfg.verbose)
        logmsg("MainUI running: haptics on");
}

static void deactivate(void)
{
    motor_stop();
    close_gamepad();
    if (st.gpio_fd >= 0)
        close(st.gpio_fd);
    st.gpio_fd = -1;
    if (st.shm)
        shmdt((const void *)st.shm);
    st.shm = NULL;
    st.shm_err_logged = 0;
    st.active = 0;
    st.ui_pid = 0;
    if (cfg.verbose)
        logmsg("MainUI gone: haptics off");
}

/* The gamepad is only looked up on activation or when a node is created;
 * open/close events only change whether MainUI is running. */
static void update(int rescan_devices)
{
    pid_t ui = ui_find();

    if (ui && !st.active) {
        activate(ui);
        rescan_devices = 1;
    } else if (!ui && st.active) {
        deactivate();
    }
    if (st.active && st.in_fd < 0 && rescan_devices) {
        st.in_fd = open_gamepad();
        if (st.in_fd >= 0)
            sync_abs_state();
    }
}

/* ----------------------------------------------------------------- main */

static int parse_ms(const char *s, int lo, int hi)
{
    char *end;
    long v = strtol(s, &end, 10);
    if (*s == '\0' || *end != '\0' || v < lo || v > hi) {
        logmsg("invalid value '%s' (expected %d..%d)", s, lo, hi);
        exit(2);
    }
    return (int)v;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [-v] [-s selection_ms] [-r repeat_ms] [-i impact_ms] [-R repeat_interval_ms]\n"
            "          [-n device_name] [-d input_dir] [-S sysfs_input_dir] [-g gpio_value_path] [-p ui_process] [-k shm_key]\n",
            argv0);
    exit(2);
}

int main(int argc, char **argv)
{
    sigset_t mask;
    struct pollfd pfd[4];
    int opt, sfd, ifd;

    while ((opt = getopt(argc, argv, "vs:r:i:R:n:d:S:g:p:k:")) != -1) {
        switch (opt) {
        case 'v': cfg.verbose = 1; break;
        case 's': cfg.ms[PULSE_SELECTION] = parse_ms(optarg, 1, 200); break;
        case 'r': cfg.ms[PULSE_REPEAT] = parse_ms(optarg, 1, 200); break;
        case 'i': cfg.ms[PULSE_IMPACT] = parse_ms(optarg, 1, 200); break;
        case 'R': cfg.repeat_ms = parse_ms(optarg, 0, 2000); break;
        case 'n': cfg.dev_name = optarg; break;
        case 'd': cfg.input_dir = optarg; break;
        case 'S': cfg.sys_dir = optarg; break;
        case 'g': cfg.gpio_path = optarg; break;
        case 'p': cfg.ui_comm = optarg; break;
        case 'k': cfg.shm_key = (key_t)strtoul(optarg, NULL, 0); break;
        default: usage(argv[0]);
        }
    }

    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGHUP);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0 || (sfd = signalfd(-1, &mask, SFD_CLOEXEC)) < 0) {
        logmsg("signalfd: %s", strerror(errno));
        return 1;
    }
    st.timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
    ifd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (st.timer_fd < 0 || ifd < 0) {
        logmsg("timerfd/inotify: %s", strerror(errno));
        return 1;
    }
    if (inotify_add_watch(ifd, cfg.input_dir, IN_CREATE | IN_OPEN | IN_CLOSE) < 0) {
        logmsg("inotify_add_watch %s: %s", cfg.input_dir, strerror(errno));
        return 1;
    }

    update(1);

    for (;;) {
        int n = 0, idx_in = -1;
        pfd[n++] = (struct pollfd){ .fd = sfd, .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = ifd, .events = POLLIN };
        pfd[n++] = (struct pollfd){ .fd = st.timer_fd, .events = POLLIN };
        if (st.in_fd >= 0) {
            idx_in = n;
            pfd[n++] = (struct pollfd){ .fd = st.in_fd, .events = POLLIN };
        }
        if (poll(pfd, n, -1) < 0) {
            if (errno == EINTR)
                continue;
            logmsg("poll: %s", strerror(errno));
            break;
        }

        /* Input first: the tick must start before anything else is handled. */
        if (idx_in >= 0 && pfd[idx_in].revents) {
            struct input_event ev[64];
            ssize_t r = read(st.in_fd, ev, sizeof(ev));
            if (r > 0) {
                for (size_t i = 0; i < (size_t)r / sizeof(ev[0]) && st.in_fd >= 0; i++)
                    handle_event(&ev[i]);
            } else if (r < 0 && errno != EAGAIN) {
                /* ENODEV: trimui_inputd recreated the device; IN_CREATE reopens it. */
                logmsg("read gamepad: %s", strerror(errno));
                close_gamepad();
            }
        }
        if (pfd[2].revents & POLLIN) {
            uint64_t exp;
            if (read(st.timer_fd, &exp, sizeof(exp)) == sizeof(exp))
                motor_stop();
        }
        if (pfd[1].revents & POLLIN) {
            char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
            int created = 0, changed = 0;
            ssize_t r;
            while ((r = read(ifd, buf, sizeof(buf))) > 0) {
                for (char *p = buf; p < buf + r;) {
                    struct inotify_event *ie = (struct inotify_event *)p;
                    if (ie->mask & (IN_CREATE | IN_Q_OVERFLOW))
                        created = 1;
                    changed = 1;
                    p += sizeof(*ie) + ie->len;
                }
            }
            if (r < 0 && errno != EAGAIN)
                logmsg("read inotify: %s", strerror(errno));
            if (changed)
                update(created);
        }
        if (pfd[0].revents & POLLIN) {
            struct signalfd_siginfo si;
            if (read(sfd, &si, sizeof(si)) == sizeof(si)) {
                if (cfg.verbose)
                    logmsg("signal %u: exiting", si.ssi_signo);
                break;
            }
        }
    }
    if (st.active)
        deactivate();
    return 0;
}
