#define _GNU_SOURCE
#include "nas.h"
#include "cJSON.h"
#include "data.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NAS_CONF "/mnt/SDCARD/System/etc/sleek_nas.json"
#define NAS_TMP "/tmp/sleek_nas"
#define RCLONE "/mnt/SDCARD/System/bin/rclone"
#define SMBCLIENT "/mnt/SDCARD/System/bin/smbclient"
#define SMB_LIBS "LD_LIBRARY_PATH=/mnt/SDCARD/System/lib:/mnt/SDCARD/System/lib/samba:/usr/trimui/lib"
#define LIST_TIMEOUT_MS 20000

NasServer nas[NAS_MAX];
int nas_n;

static void say(char *msg, size_t n, const char *s)
{
    if (msg && n)
        snprintf(msg, n, "%s", s);
}

static void cpy(char *dst, size_t n, const char *src)
{
    snprintf(dst, n, "%s", src ? src : "");
}

void nas_load(void)
{
    nas_n = 0;
    char *p = sd_path(NAS_CONF);
    FILE *f = fopen(p, "r");
    free(p);
    if (!f)
        return;
    char buf[16384];
    size_t len = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[len] = 0;
    cJSON *root = cJSON_Parse(buf);
    cJSON *it;
    cJSON_ArrayForEach(it, root) {
        if (nas_n >= NAS_MAX)
            break;
        NasServer *s = &nas[nas_n++];
        memset(s, 0, sizeof *s);
        const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(it, "type"));
        s->type = t && !strcmp(t, "smb") ? NAS_SMB : NAS_WEBDAV;
        cpy(s->name, sizeof s->name, cJSON_GetStringValue(cJSON_GetObjectItem(it, "name")));
        cpy(s->addr, sizeof s->addr, cJSON_GetStringValue(cJSON_GetObjectItem(it, "address")));
        cpy(s->user, sizeof s->user, cJSON_GetStringValue(cJSON_GetObjectItem(it, "user")));
        cpy(s->pass, sizeof s->pass, cJSON_GetStringValue(cJSON_GetObjectItem(it, "password")));
    }
    cJSON_Delete(root);
}

int nas_save(void)
{
    cJSON *root = cJSON_CreateArray();
    for (int i = 0; i < nas_n; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", nas[i].name);
        cJSON_AddStringToObject(o, "type", nas[i].type == NAS_SMB ? "smb" : "webdav");
        cJSON_AddStringToObject(o, "address", nas[i].addr);
        cJSON_AddStringToObject(o, "user", nas[i].user);
        cJSON_AddStringToObject(o, "password", nas[i].pass);
        cJSON_AddItemToArray(root, o);
    }
    char *txt = cJSON_Print(root);
    cJSON_Delete(root);
    char *p = sd_path(NAS_CONF), *tmp = strfmt("%s.tmp", p);
    int ok = -1;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        size_t len = strlen(txt);
        ok = write(fd, txt, len) == (ssize_t)len && fsync(fd) == 0 ? 0 : -1;
        close(fd);
        if (ok == 0)
            ok = rename(tmp, p);
    }
    free(txt);
    free(tmp);
    free(p);
    return ok;
}

/* ---- running the transfer tools ---- */

#define MAXARG 24
typedef struct {
    char *argv[MAXARG];
    char *env[8];
    int nargv, nenv;
    char auth[128];     /* SMB credentials file, removed after the run */
} Cmd;

static void arg(Cmd *c, char *s)
{
    if (c->nargv < MAXARG - 1)
        c->argv[c->nargv++] = s;
}

static void env(Cmd *c, char *s)
{
    if (c->nenv < 8)
        c->env[c->nenv++] = s;
}

static void cmd_free(Cmd *c)
{
    for (int i = 0; i < c->nargv; i++)
        free(c->argv[i]);
    for (int i = 0; i < c->nenv; i++)
        free(c->env[i]);
    if (c->auth[0])
        unlink(c->auth);
    memset(c, 0, sizeof *c);
}

static void child_exec(Cmd *c, int in, int out, int err)
{
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    dup2(in, 0);
    dup2(out, 1);
    dup2(err, 2);
    for (int i = 0; i < c->nenv; i++)
        putenv(c->env[i]);
    execv(c->argv[0], c->argv);
    _exit(127);
}

/* Runs c, feeding it `in` on stdin; stdout goes to *out (malloc'd). */
static int run(Cmd *c, const char *in, char **out, char *err, size_t errn)
{
    int pi[2], po[2], pe[2];
    *out = NULL;
    if (pipe(pi) || pipe(po) || pipe(pe))
        return -1;
    void (*old)(int) = signal(SIGCHLD, SIG_DFL);
    pid_t pid = fork();
    if (pid == 0) {
        close(pi[1]);
        close(po[0]);
        close(pe[0]);
        child_exec(c, pi[0], po[1], pe[1]);
    }
    close(pi[0]);
    close(po[1]);
    close(pe[1]);
    if (pid < 0) {
        close(pi[1]);
        close(po[0]);
        close(pe[0]);
        signal(SIGCHLD, old);
        return -1;
    }
    if (in) {
        signal(SIGPIPE, SIG_IGN);
        ssize_t w = write(pi[1], in, strlen(in));
        (void)w;
    }
    close(pi[1]);
    size_t cap = 4096, len = 0, elen = 0;
    char *buf = malloc(cap);
    char ebuf[512];
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int open_fds = 2, killed = 0;
    struct pollfd pf[2] = {{po[0], POLLIN, 0}, {pe[0], POLLIN, 0}};
    while (open_fds > 0) {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        long el = (t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000;
        if (el >= LIST_TIMEOUT_MS) {
            kill(pid, SIGKILL);
            killed = 1;
            break;
        }
        if (poll(pf, 2, (int)(LIST_TIMEOUT_MS - el)) < 0 && errno != EINTR)
            break;
        for (int k = 0; k < 2; k++) {
            if (pf[k].fd < 0 || !(pf[k].revents & (POLLIN | POLLHUP | POLLERR)))
                continue;
            char tmp[4096];
            ssize_t r = read(pf[k].fd, tmp, sizeof tmp);
            if (r <= 0) {
                close(pf[k].fd);
                pf[k].fd = -1;
                open_fds--;
            } else if (k == 0) {
                if (len + (size_t)r + 1 > cap) {
                    while (len + (size_t)r + 1 > cap)
                        cap *= 2;
                    buf = realloc(buf, cap);
                }
                memcpy(buf + len, tmp, (size_t)r);
                len += (size_t)r;
            } else if (elen < sizeof ebuf - 1) {
                size_t m = (size_t)r < sizeof ebuf - 1 - elen ? (size_t)r : sizeof ebuf - 1 - elen;
                memcpy(ebuf + elen, tmp, m);
                elen += m;
            }
        }
    }
    for (int k = 0; k < 2; k++)
        if (pf[k].fd >= 0)
            close(pf[k].fd);
    int st = 0;
    pid_t w = waitpid(pid, &st, 0);
    signal(SIGCHLD, old);
    buf[len] = 0;
    ebuf[elen] = 0;
    *out = buf;
    if (killed) {
        say(err, errn, "The server did not answer in time.");
        return -1;
    }
    if (w == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0)
        return 0;
    if (w == pid && WIFEXITED(st) && WEXITSTATUS(st) == 127) {
        say(err, errn, "The transfer tool is missing on this card.");
        return -1;
    }
    static const struct { const char *needle, *say; } known[] = {
        {"401", "Wrong username or password."},
        {"NT_STATUS_LOGON_FAILURE", "Wrong username or password."},
        {"NT_STATUS_ACCESS_DENIED", "Access denied."},
        {"403", "Access denied."},
        {"404", "That folder is not on the server."},
        {"NT_STATUS_OBJECT_NAME_NOT_FOUND", "That folder is not on the server."},
        {"NT_STATUS_OBJECT_PATH_NOT_FOUND", "That folder is not on the server."},
        {"NT_STATUS_NO_SUCH_FILE", "That folder is not on the server."},
        {"NT_STATUS_BAD_NETWORK_NAME", "That share is not on the server."},
        {"connection refused", "The server refused the connection. Check the address and port."},
        {"NT_STATUS_CONNECTION_REFUSED", "The server refused the connection. Check the address."},
        {"no such host", "Could not find that server. Check the address."},
        {"NT_STATUS_UNSUCCESSFUL", "Could not reach the server. Check the address."},
        {"NT_STATUS_IO_TIMEOUT", "The server did not answer in time."},
        {"i/o timeout", "The server did not answer in time."},
        {"network is unreachable", "No network. Turn on Wi-Fi first."},
        {"certificate", "The server's HTTPS certificate is not trusted."},
    };
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
        if (strcasestr(ebuf, known[i].needle) || strcasestr(*out, known[i].needle)) {
            say(err, errn, known[i].say);
            return -1;
        }
    /* Last non-empty stderr line is the most useful one. */
    char *last = NULL;
    for (char *l = strtok(ebuf, "\n"); l; l = strtok(NULL, "\n"))
        if (strspn(l, " \t") < strlen(l))
            last = l;
    if (last) {
        char *colon = strstr(last, ": ");
        if (!strncmp(last, "20", 2) && colon) /* rclone timestamp prefix */
            last = colon + 2;
        say(err, errn, last);
    } else {
        say(err, errn, "The server could not be reached.");
    }
    return -1;
}

static void tmpdir(void)
{
    mkdir(NAS_TMP, 0700);
}

/* ---- WebDAV via rclone ---- */

static int webdav_cmd(Cmd *c, const NasServer *s, char *err, size_t errn)
{
    tmpdir();
    char *conf = strfmt("%s/rclone.conf", NAS_TMP);
    int fd = open(conf, O_WRONLY | O_CREAT, 0600);
    if (fd >= 0)
        close(fd);
    char *obscured = NULL;
    if (s->pass[0]) {
        Cmd o = {0};
        arg(&o, sd_path(RCLONE));
        arg(&o, strdup("obscure"));
        arg(&o, strdup("-"));
        int rc = run(&o, s->pass, &obscured, err, errn);
        cmd_free(&o);
        if (rc < 0 || !obscured || !obscured[0]) {
            free(obscured);
            free(conf);
            return -1;
        }
        obscured[strcspn(obscured, "\r\n")] = 0;
    }
    arg(c, sd_path(RCLONE));
    arg(c, strdup("--config"));
    arg(c, conf);
    arg(c, strdup("--contimeout"));
    arg(c, strdup("8s"));
    arg(c, strdup("--timeout"));
    arg(c, strdup("15s"));
    arg(c, strdup("--low-level-retries"));
    arg(c, strdup("2"));
    env(c, strdup("RCLONE_CONFIG_SLEEKNAS_TYPE=webdav"));
    env(c, strdup("RCLONE_CONFIG_SLEEKNAS_VENDOR=other"));
    env(c, strfmt("RCLONE_CONFIG_SLEEKNAS_URL=%s", s->addr));
    if (s->user[0])
        env(c, strfmt("RCLONE_CONFIG_SLEEKNAS_USER=%s", s->user));
    if (obscured)
        env(c, strfmt("RCLONE_CONFIG_SLEEKNAS_PASS=%s", obscured));
    free(obscured);
    return 0;
}

static int webdav_list(const NasServer *s, const char *path, NasEntry **out, char *err, size_t errn)
{
    Cmd c = {0};
    if (webdav_cmd(&c, s, err, errn) < 0)
        return -1;
    arg(&c, strdup("--retries"));
    arg(&c, strdup("1"));
    arg(&c, strdup("lsjson"));
    arg(&c, strfmt("sleeknas:%s", path));
    char *txt;
    int rc = run(&c, NULL, &txt, err, errn);
    cmd_free(&c);
    if (rc < 0) {
        free(txt);
        return -1;
    }
    cJSON *root = cJSON_Parse(txt);
    free(txt);
    if (!cJSON_IsArray(root)) {
        cJSON_Delete(root);
        say(err, errn, "The server sent an unexpected reply.");
        return -1;
    }
    int n = cJSON_GetArraySize(root), k = 0;
    *out = calloc((size_t)n + 1, sizeof **out);
    cJSON *it;
    cJSON_ArrayForEach(it, root) {
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(it, "Name"));
        if (!name || !name[0])
            continue;
        NasEntry *e = &(*out)[k++];
        cpy(e->name, sizeof e->name, name);
        e->dir = cJSON_IsTrue(cJSON_GetObjectItem(it, "IsDir"));
        cJSON *sz = cJSON_GetObjectItem(it, "Size");
        e->size = cJSON_IsNumber(sz) && sz->valuedouble > 0 ? (long long)sz->valuedouble : 0;
    }
    cJSON_Delete(root);
    return k;
}

/* ---- SMB via smbclient ---- */

/* Splits "smb://host/share/dir" + path into host, share and the rest. */
static void smb_split(const NasServer *s, const char *path, char *host, char *share, char *rest, size_t n)
{
    const char *a = s->addr;
    if (!strncasecmp(a, "smb://", 6))
        a += 6;
    while (*a == '/' || *a == '\\')
        a++;
    char full[1024];
    snprintf(full, sizeof full, "%s/%s", a, path);
    for (char *p = full; *p; p++)
        if (*p == '\\')
            *p = '/';
    char *parts[3] = {host, share, rest};
    char *p = full;
    for (int i = 0; i < 3; i++) {
        while (*p == '/')
            p++;
        size_t len = i < 2 ? strcspn(p, "/") : strlen(p);
        snprintf(parts[i], n, "%.*s", (int)len, p);
        p += len;
    }
    size_t l = strlen(rest);
    while (l && rest[l - 1] == '/')
        rest[--l] = 0;
}

/* host may carry a port ("nas:1445"); share "" lists the shares. */
static int smb_cmd(Cmd *c, const NasServer *s, const char *host, const char *share)
{
    char h[256];
    snprintf(h, sizeof h, "%s", host);
    char *port = strrchr(h, ':');
    if (port && !strchr(port + 1, ':'))
        *port++ = 0;
    else
        port = NULL;
    tmpdir();
    char *conf = strfmt("%s/smb.conf", NAS_TMP);
    int fd = open(conf, O_WRONLY | O_CREAT, 0600);
    if (fd >= 0)
        close(fd);
    arg(c, sd_path(SMBCLIENT));
    arg(c, strdup("-s"));
    arg(c, conf);
    arg(c, strdup("-t"));
    arg(c, strdup("15"));
    if (s->user[0]) {
        static unsigned seq;
        snprintf(c->auth, sizeof c->auth, "%s/auth-%d-%u", NAS_TMP, (int)getpid(), seq++);
        fd = open(c->auth, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0)
            return -1;
        char *a = strfmt("username = %s\npassword = %s\n", s->user, s->pass);
        ssize_t w = write(fd, a, strlen(a));
        (void)w;
        memset(a, 0, strlen(a));
        free(a);
        close(fd);
        arg(c, strdup("-A"));
        arg(c, strdup(c->auth));
    } else {
        arg(c, strdup("-N"));
    }
    if (port) {
        arg(c, strdup("-p"));
        arg(c, strdup(port));
    }
    if (share[0]) {
        arg(c, strfmt("//%s/%s", h, share));
    } else {
        arg(c, strdup("-L"));
        arg(c, strdup(h));
    }
    env(c, strdup(SMB_LIBS));
    return 0;
}

static int smb_list(const NasServer *s, const char *path, NasEntry **out, char *err, size_t errn)
{
    char host[256], share[256], rest[512];
    smb_split(s, path, host, share, rest, sizeof rest);
    if (!host[0]) {
        say(err, errn, "Set the server address first.");
        return -1;
    }
    Cmd c = {0};
    if (smb_cmd(&c, s, host, share) < 0) {
        cmd_free(&c);
        return -1;
    }
    if (!share[0]) {
        arg(&c, strdup("-g"));
    } else {
        arg(&c, strdup("-c"));
        arg(&c, rest[0] ? strfmt("ls \"%s/*\"", rest) : strdup("ls"));
    }
    char *txt;
    int rc = run(&c, NULL, &txt, err, errn);
    cmd_free(&c);
    if (rc < 0) {
        free(txt);
        return -1;
    }
    int cap = 64, k = 0;
    *out = calloc((size_t)cap, sizeof **out);
    char *save = NULL;
    for (char *l = strtok_r(txt, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        NasEntry e = {0};
        if (!share[0]) {
            /* -g: Disk|name|comment */
            if (strncmp(l, "Disk|", 5))
                continue;
            char *name = l + 5, *bar = strchr(name, '|');
            if (bar)
                *bar = 0;
            size_t len = strlen(name);
            if (!len || name[len - 1] == '$')
                continue;
            cpy(e.name, sizeof e.name, name);
            e.dir = 1;
        } else {
            /* "  name   A   1234  Mon Dec  8 09:42:00 2026" */
            size_t len = strlen(l);
            while (len && (l[len - 1] == ' ' || l[len - 1] == '\r'))
                l[--len] = 0;
            if (len < 3 || l[0] != ' ' || l[1] != ' ')
                continue;
            char *tok[8];
            int nt = 0;
            char *end = l + len;
            while (nt < 6) {
                char *p = end;
                while (p > l && p[-1] != ' ')
                    p--;
                if (p == l || p == end)
                    break;
                tok[nt++] = p;
                char *q = p;
                while (q > l && q[-1] == ' ')
                    q--;
                *q = 0;
                end = q;
            }
            if (nt < 6)
                continue;
            /* tok: year, time, day, month, weekday, size */
            char *size = tok[5], *q;
            long long sz = strtoll(size, &q, 10);
            if (*q)
                continue;
            char *name = l + 2, *attr = NULL;
            char *p = end;
            while (p > name && p[-1] != ' ')
                p--;
            if (p > name && strspn(p, "DAHSNRV") == strlen(p) && p[0]) {
                attr = p;
                char *z = p;
                while (z > name && z[-1] == ' ')
                    z--;
                *z = 0;
            }
            if (!name[0] || !strcmp(name, ".") || !strcmp(name, ".."))
                continue;
            cpy(e.name, sizeof e.name, name);
            e.dir = attr && strchr(attr, 'D');
            e.size = sz;
        }
        if (k + 1 >= cap) {
            cap *= 2;
            *out = realloc(*out, (size_t)cap * sizeof **out);
        }
        (*out)[k++] = e;
    }
    free(txt);
    return k;
}

int nas_list(const NasServer *s, const char *path, NasEntry **out, char *msg, size_t n)
{
    *out = NULL;
    if (!s->addr[0]) {
        say(msg, n, "Set the server address first.");
        return -1;
    }
    return s->type == NAS_SMB ? smb_list(s, path, out, msg, n) : webdav_list(s, path, out, msg, n);
}

/* ---- background downloads ---- */

static void write_file(const char *path, const char *txt)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return;
    ssize_t w = write(fd, txt, strlen(txt));
    (void)w;
    close(fd);
}

int nas_download(const NasServer *s, const char *path, long long size, const char *dest, char *msg, size_t n)
{
    tmpdir();
    char *part = strfmt("%s.part", dest);
    Cmd c = {0};
    if (s->type == NAS_SMB) {
        char host[256], share[256], rest[512];
        smb_split(s, path, host, share, rest, sizeof rest);
        if (!share[0] || !rest[0] || smb_cmd(&c, s, host, share) < 0) {
            say(msg, n, "Could not start the download.");
            cmd_free(&c);
            free(part);
            return -1;
        }
        arg(&c, strdup("-c"));
        arg(&c, strfmt("get \"%s\" \"%s\"", rest, part));
    } else {
        if (webdav_cmd(&c, s, msg, n) < 0) {
            cmd_free(&c);
            free(part);
            return -1;
        }
        arg(&c, strdup("--retries"));
        arg(&c, strdup("3"));
        arg(&c, strdup("copyto"));
        arg(&c, strfmt("sleeknas:%s", path));
        arg(&c, strdup(part));
    }

    static unsigned seq;
    char id[32];
    snprintf(id, sizeof id, "%lld-%u", (long long)time(NULL), seq++);
    const char *base = strrchr(dest, '/');
    base = base ? base + 1 : dest;
    char *job = strfmt("%s/%s.job", NAS_TMP, id), *st = strfmt("%s/%s.st", NAS_TMP, id);
    char *info = strfmt("%lld\t%s\t%s\n", size, dest, base);
    unlink(part);
    write_file(job, info);
    free(info);

    void (*old)(int) = signal(SIGCHLD, SIG_DFL);
    pid_t a = fork();
    if (a == 0) {
        setsid();
        if (fork() != 0)
            _exit(0);
        /* Supervisor: outlives the launcher if a game starts meanwhile. */
        signal(SIGCHLD, SIG_DFL);
        for (int fd = 3; fd < 256; fd++)
            close(fd);
        int dn = open("/dev/null", O_RDWR);
        pid_t w = fork();
        if (w == 0)
            child_exec(&c, dn, dn, dn);
        int status = 0;
        int ok = w > 0 && waitpid(w, &status, 0) == w && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        struct stat sb;
        if (ok && stat(part, &sb) == 0 && rename(part, dest) == 0) {
            write_file(st, "ok\n");
        } else {
            unlink(part);
            write_file(st, "fail\n");
        }
        if (c.auth[0])
            unlink(c.auth);
        sync();
        _exit(0);
    }
    if (a > 0)
        waitpid(a, NULL, 0);
    signal(SIGCHLD, old);
    c.auth[0] = 0;   /* the supervisor removes it */
    cmd_free(&c);
    free(job);
    free(st);
    free(part);
    if (a < 0) {
        say(msg, n, "Could not start the download.");
        return -1;
    }
    return 0;
}

static int job_cmp(const void *a, const void *b)
{
    return strcmp(((const NasJob *)b)->id, ((const NasJob *)a)->id);
}

int nas_jobs(NasJob *v, int max)
{
    DIR *d = opendir(NAS_TMP);
    if (!d)
        return 0;
    int k = 0;
    struct dirent *de;
    while (k < max && (de = readdir(d))) {
        size_t len = strlen(de->d_name);
        if (len < 5 || strcmp(de->d_name + len - 4, ".job"))
            continue;
        NasJob *j = &v[k];
        memset(j, 0, sizeof *j);
        snprintf(j->id, sizeof j->id, "%.*s", (int)(len - 4), de->d_name);
        char *p = strfmt("%s/%s", NAS_TMP, de->d_name);
        FILE *f = fopen(p, "r");
        free(p);
        if (!f)
            continue;
        char line[1024];
        if (!fgets(line, sizeof line, f)) {
            fclose(f);
            continue;
        }
        fclose(f);
        line[strcspn(line, "\n")] = 0;
        char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t2)
            continue;
        *t1 = *t2 = 0;
        j->size = atoll(line);
        cpy(j->dest, sizeof j->dest, t1 + 1);
        cpy(j->name, sizeof j->name, t2 + 1);
        p = strfmt("%s/%s.st", NAS_TMP, j->id);
        f = fopen(p, "r");
        free(p);
        struct stat sb;
        if (f) {
            char s[16] = "";
            if (!fgets(s, sizeof s, f))
                s[0] = 0;
            fclose(f);
            j->state = !strncmp(s, "ok", 2) ? 1 : 2;
            j->done = j->state == 1 && stat(j->dest, &sb) == 0 ? (long long)sb.st_size : 0;
        } else {
            p = strfmt("%s.part", j->dest);
            j->done = stat(p, &sb) == 0 ? (long long)sb.st_size : 0;
            free(p);
        }
        k++;
    }
    closedir(d);
    qsort(v, (size_t)k, sizeof *v, job_cmp);
    return k;
}
