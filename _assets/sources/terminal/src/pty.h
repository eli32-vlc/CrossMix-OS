#ifndef PTY_H
#define PTY_H

#include <sys/types.h>

typedef struct {
    int master_fd;
    pid_t child_pid;
    int exited;
    int exit_code;
} Pty;

/* Spawns a shell (if cmd_argc == 0) or the given command in a new PTY. */
int pty_spawn(Pty *p, int cols, int rows, int cmd_argc, char **cmd_argv);
ssize_t pty_read(Pty *p, char *buf, size_t len);
ssize_t pty_write(Pty *p, const void *buf, size_t len);
void pty_resize(Pty *p, int cols, int rows);
/* Non-blocking check whether child exited; returns 1 if exited. */
int pty_check_exit(Pty *p);
void pty_close(Pty *p);

#endif
