#define _GNU_SOURCE
#include "pty.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

static int open_pty_pair(int *master_out, int *slave_out, int cols, int rows)
{
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    if (m < 0)
        return -1;
    if (grantpt(m) < 0 || unlockpt(m) < 0) {
        close(m);
        return -1;
    }
    char sname[128];
    if (ptsname_r(m, sname, sizeof sname) != 0) {
        close(m);
        return -1;
    }
    int s = open(sname, O_RDWR | O_NOCTTY);
    if (s < 0) {
        close(m);
        return -1;
    }
    struct winsize ws;
    memset(&ws, 0, sizeof ws);
    ws.ws_col = (unsigned short)(cols > 0 ? cols : 80);
    ws.ws_row = (unsigned short)(rows > 0 ? rows : 24);
    ioctl(s, TIOCSWINSZ, &ws);

    *master_out = m;
    *slave_out = s;
    return 0;
}

static const char *pick_shell(void)
{
    const char *env = getenv("SHELL");
    if (env && *env && access(env, X_OK) == 0)
        return env;
    if (access("/bin/sh", X_OK) == 0)
        return "/bin/sh";
    if (access("/bin/ash", X_OK) == 0)
        return "/bin/ash";
    return "/bin/sh";
}

int pty_spawn(Pty *p, int cols, int rows, int cmd_argc, char **cmd_argv)
{
    memset(p, 0, sizeof *p);
    p->master_fd = -1;
    p->child_pid = -1;

    int master = -1, slave = -1;
    if (open_pty_pair(&master, &slave, cols, rows) < 0) {
        fprintf(stderr, "terminal: openpty failed: %s\n", strerror(errno));
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "terminal: fork failed: %s\n", strerror(errno));
        close(master);
        close(slave);
        return -1;
    }

    if (pid == 0) {
        close(master);
        setsid();
        ioctl(slave, TIOCSCTTY, 0);
        dup2(slave, STDIN_FILENO);
        dup2(slave, STDOUT_FILENO);
        dup2(slave, STDERR_FILENO);
        if (slave > 2)
            close(slave);

        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);

        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);

        if (cmd_argc > 0 && cmd_argv && cmd_argv[0]) {
            /* A single argument naming a file is a script path, even with spaces
             * (System Tools passes "$0"); otherwise a string with spaces is a
             * shell command line. */
            if (cmd_argc == 1 && access(cmd_argv[0], F_OK) != 0 && strchr(cmd_argv[0], ' ')) {
                const char *sh = pick_shell();
                char *args[] = { (char *)sh, "-c", cmd_argv[0], NULL };
                execvp(sh, args);
            } else {
                execvp(cmd_argv[0], cmd_argv);
                /* If direct exec failed (e.g. shell command string or script without +x),
                 * fall back to running via /bin/sh. */
                if (cmd_argc == 1) {
                    const char *sh = pick_shell();
                    if (access(cmd_argv[0], R_OK) == 0) {
                        char *args[] = { (char *)sh, cmd_argv[0], NULL };
                        execvp(sh, args);
                    } else {
                        char *args[] = { (char *)sh, "-c", cmd_argv[0], NULL };
                        execvp(sh, args);
                    }
                }
            }
            fprintf(stderr, "terminal: exec %s: %s\n", cmd_argv[0], strerror(errno));
            _exit(127);
        } else {
            const char *sh = pick_shell();
            char *args[] = { (char *)sh, NULL };
            execvp(sh, args);
            fprintf(stderr, "terminal: exec %s: %s\n", sh, strerror(errno));
            _exit(127);
        }
    }

    close(slave);
    int flags = fcntl(master, F_GETFL, 0);
    if (flags >= 0)
        fcntl(master, F_SETFL, flags | O_NONBLOCK);
    fcntl(master, F_SETFD, FD_CLOEXEC);

    p->master_fd = master;
    p->child_pid = pid;
    return 0;
}

ssize_t pty_read(Pty *p, char *buf, size_t len)
{
    if (p->master_fd < 0)
        return 0;
    ssize_t n = read(p->master_fd, buf, len);
    if (n < 0) {
        if (errno == EAGAIN || errno == EINTR)
            return 0;
        return -1; /* EIO on Linux when slave closes */
    }
    return n;
}

ssize_t pty_write(Pty *p, const void *buf, size_t len)
{
    if (p->master_fd < 0 || !buf || len == 0)
        return 0;
    const char *src = (const char *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(p->master_fd, src + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN)
                break;
            return -1;
        }
        sent += (size_t)n;
    }
    return (ssize_t)sent;
}

void pty_resize(Pty *p, int cols, int rows)
{
    if (p->master_fd < 0 || cols <= 0 || rows <= 0)
        return;
    struct winsize ws;
    memset(&ws, 0, sizeof ws);
    ws.ws_col = (unsigned short)cols;
    ws.ws_row = (unsigned short)rows;
    ioctl(p->master_fd, TIOCSWINSZ, &ws);
}

int pty_check_exit(Pty *p)
{
    if (p->exited)
        return 1;
    if (p->child_pid <= 0) {
        p->exited = 1;
        return 1;
    }
    int st = 0;
    pid_t r = waitpid(p->child_pid, &st, WNOHANG);
    if (r == p->child_pid) {
        p->exited = 1;
        p->exit_code = WIFEXITED(st) ? WEXITSTATUS(st) : WIFSIGNALED(st) ? 128 + WTERMSIG(st) : 0;
        p->child_pid = -1;
        return 1;
    }
    return 0;
}

void pty_close(Pty *p)
{
    if (p->master_fd >= 0) {
        close(p->master_fd);
        p->master_fd = -1;
    }
    if (p->child_pid > 0 && !p->exited) {
        kill(-p->child_pid, SIGHUP);
        kill(p->child_pid, SIGHUP);
        for (int i = 0; i < 20; i++) {
            if (pty_check_exit(p))
                break;
            usleep(10000);
        }
        if (!p->exited) {
            kill(-p->child_pid, SIGKILL);
            kill(p->child_pid, SIGKILL);
            waitpid(p->child_pid, NULL, 0);
            p->exited = 1;
            p->child_pid = -1;
        }
    }
}
