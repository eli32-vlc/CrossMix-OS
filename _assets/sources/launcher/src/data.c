#define _GNU_SOURCE
#include "data.h"
#include "cJSON.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SDCARD "/mnt/SDCARD"
#define RECENT_MAX 50

char *strfmt(const char *fmt, ...)
{
    va_list ap;
    char *out;
    va_start(ap, fmt);
    int n = vasprintf(&out, fmt, ap);
    va_end(ap);
    if (n < 0) {
        fprintf(stderr, "launcher: out of memory\n");
        exit(1);
    }
    return out;
}

const char *sd_root(void)
{
    const char *r = getenv("LAUNCHER_SDCARD");
    return r && *r ? r : SDCARD;
}

/* Configs store absolute /mnt/SDCARD paths; development builds run from another root. */
char *sd_path(const char *path)
{
    char *out;
    size_t n = strlen(SDCARD);
    if (strncmp(path, SDCARD, n) == 0 && (path[n] == '/' || path[n] == 0))
        out = strfmt("%s%s", sd_root(), path + n);
    else
        out = strdup(path);
    return out;
}

static char *join(const char *a, const char *b)
{
    char *out;
    out = strfmt("%s/%s", a, b);
    return out;
}

/* Lexical normalisation of "a/b/../c" (folders may not exist yet). */
static char *normalise(const char *path)
{
    char *buf = strdup(path), *out = calloc(1, strlen(path) + 2);
    char *save = NULL;
    size_t len = 0;
    for (char *tok = strtok_r(buf, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) {
        if (!strcmp(tok, "."))
            continue;
        if (!strcmp(tok, "..")) {
            char *slash = strrchr(out, '/');
            if (slash) {
                *slash = 0;
                len = (size_t)(slash - out);
            }
            continue;
        }
        out[len++] = '/';
        strcpy(out + len, tok);
        len += strlen(tok);
    }
    if (!len)
        strcpy(out, "/");
    free(buf);
    return out;
}

static char *resolve(const char *base_dir, const char *p)
{
    if (!p || !*p)
        return NULL;
    if (p[0] == '/')
        return sd_path(p);
    char *j = join(base_dir, p);
    char *n = normalise(j);
    free(j);
    return n;
}

static char *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    if (len)
        *len = got;
    return buf;
}

static cJSON *read_json(const char *path)
{
    char *buf = read_file(path, NULL);
    if (!buf)
        return NULL;
    cJSON *j = cJSON_Parse(buf);
    if (!j)
        fprintf(stderr, "launcher: invalid JSON in %s\n", path);
    free(buf);
    return j;
}

static const char *jstr(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static char *dupnull(const char *s) { return s ? strdup(s) : NULL; }

static int is_dir(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int resume_pending(void)
{
    char *p = join(sd_root(), "trimui/app/cmd_to_run.sh");
    int r = access(p, F_OK) == 0;
    free(p);
    return r;
}

/* ---------- scraper settings (System/etc/scraper.json) ---------- */

int scraper_get(const char *key, char *out, size_t n)
{
    char *p = join(sd_root(), "System/etc/scraper.json");
    cJSON *j = read_json(p);
    free(p);
    const char *v = j ? jstr(j, key) : NULL;
    snprintf(out, n, "%s", v ? v : "");
    cJSON_Delete(j);
    return v ? 0 : -1;
}

int scraper_set(const char *key, const char *value)
{
    char *p = join(sd_root(), "System/etc/scraper.json");
    cJSON *j = read_json(p);
    if (!j) {
        free(p);
        return -1;
    }
    cJSON *v = cJSON_CreateString(value);
    if (cJSON_GetObjectItem(j, key))
        cJSON_ReplaceItemInObject(j, key, v);
    else
        cJSON_AddItemToObject(j, key, v);
    char *out = cJSON_Print(j);
    cJSON_Delete(j);
    char *tmp = strfmt("%s.tmp", p);
    FILE *f = fopen(tmp, "w");
    int r = f && fputs(out, f) >= 0 && fputc('\n', f) != EOF ? 0 : -1;
    if (f && fclose(f) != 0)
        r = -1;
    if (r == 0)
        r = rename(tmp, p);
    else
        unlink(tmp);
    free(out);
    free(tmp);
    free(p);
    return r;
}

/* ---------- emulators ---------- */

static int ext_ok(const char *exts, const char *name)
{
    if (!strcmp(exts, "||"))
        return 1; /* no extlist: MainUI lists every file */
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name)
        return 0;
    char key[40];
    size_t n = strlen(dot + 1);
    if (n + 3 > sizeof key)
        return 0;
    key[0] = '|';
    for (size_t i = 0; i < n; i++)
        key[i + 1] = (char)tolower((unsigned char)dot[1 + i]);
    key[n + 1] = '|';
    key[n + 2] = 0;
    return strstr(exts, key) != NULL;
}

/* Folder entries MainUI does not list as games. */
static int skip_entry(const char *name)
{
    return name[0] == '.' || !strcasecmp(name, "Imgs") || strstr(name, "_cache") != NULL;
}

static int count_roms(const char *dir, const char *exts)
{
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    int n = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (skip_entry(de->d_name))
            continue;
        if (de->d_type == DT_DIR || ext_ok(exts, de->d_name))
            n++;
    }
    closedir(d);
    return n;
}

static void emu_free(Emu *e)
{
    free(e->label); free(e->dir); free(e->name); free(e->launch);
    free(e->rompath); free(e->imgpath); free(e->icon); free(e->exts);
    for (int i = 0; i < e->ncores; i++) {
        free(e->core_name[i]);
        free(e->core_launch[i]);
    }
    free(e->core_name);
    free(e->core_launch);
}

static int emu_cmp(const void *a, const void *b)
{
    return strcasecmp(((const Emu *)a)->label, ((const Emu *)b)->label);
}

void emus_load(EmuList *out)
{
    out->v = NULL;
    out->n = 0;
    char *emus = join(sd_root(), "Emus");
    DIR *d = opendir(emus);
    if (!d) {
        fprintf(stderr, "launcher: cannot open %s: %s\n", emus, strerror(errno));
        free(emus);
        return;
    }
    int cap = 0;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.' || de->d_name[0] == '_')
            continue;
        char *dir = join(emus, de->d_name);
        char *cfg = join(dir, "config.json");
        cJSON *j = read_json(cfg);
        free(cfg);
        const char *rp = j ? jstr(j, "rompath") : NULL;
        const char *launch = j ? jstr(j, "launch") : NULL;
        if (!rp || !launch) {
            cJSON_Delete(j);
            free(dir);
            continue;
        }
        Emu e = {0};
        e.dir = dir;
        e.name = strdup(de->d_name);
        const char *label = jstr(j, "label");
        e.label = strdup(label ? label : de->d_name);
        e.launch = resolve(dir, launch);
        e.rompath = resolve(dir, rp);
        e.imgpath = resolve(dir, jstr(j, "imgpath"));
        e.icon = resolve(dir, jstr(j, "icon"));
        const char *ext = jstr(j, "extlist");
        e.exts = strfmt("|%s|", ext ? ext : "");
        for (char *c = e.exts; *c; c++)
            *c = (char)tolower((unsigned char)*c);
        const cJSON *ll = cJSON_GetObjectItemCaseSensitive(j, "launchlist");
        int nl = cJSON_IsArray(ll) ? cJSON_GetArraySize(ll) : 0;
        if (nl > 0) {
            e.core_name = calloc((size_t)nl, sizeof(char *));
            e.core_launch = calloc((size_t)nl, sizeof(char *));
            const cJSON *c;
            cJSON_ArrayForEach(c, ll) {
                const char *cn = jstr(c, "name"), *cl = jstr(c, "launch");
                if (!cn || !cl || !*cl)
                    continue; /* section headers have no launch script */
                e.core_name[e.ncores] = strdup(cn);
                e.core_launch[e.ncores++] = resolve(dir, cl);
            }
        }
        cJSON_Delete(j);
        e.count = count_roms(e.rompath, e.exts);
        if (e.count == 0) {
            emu_free(&e);
            continue;
        }
        if (out->n == cap) {
            cap = cap ? cap * 2 : 32;
            out->v = realloc(out->v, sizeof(Emu) * (size_t)cap);
        }
        out->v[out->n++] = e;
    }
    closedir(d);
    free(emus);
    qsort(out->v, (size_t)out->n, sizeof(Emu), emu_cmp);
}

void emus_free(EmuList *l)
{
    for (int i = 0; i < l->n; i++)
        emu_free(&l->v[i]);
    free(l->v);
    l->v = NULL;
    l->n = 0;
}

const Emu *emu_for_rom(const EmuList *l, const char *rompath)
{
    const Emu *best = NULL;
    size_t best_len = 0;
    for (int i = 0; i < l->n; i++) {
        size_t n = strlen(l->v[i].rompath);
        if (n > best_len && !strncmp(rompath, l->v[i].rompath, n) && rompath[n] == '/') {
            best = &l->v[i];
            best_len = n;
        }
    }
    return best;
}

/* ---------- items ---------- */

static Item *items_push(ItemList *l)
{
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->v = realloc(l->v, sizeof(Item) * (size_t)l->cap);
    }
    Item *it = &l->v[l->n++];
    memset(it, 0, sizeof *it);
    return it;
}

void items_free(ItemList *l)
{
    for (int i = 0; i < l->n; i++) {
        free(l->v[i].label); free(l->v[i].sublabel); free(l->v[i].path);
        free(l->v[i].launch); free(l->v[i].img);
    }
    free(l->v);
    memset(l, 0, sizeof *l);
}

static char *strip_ext(const char *name)
{
    char *s = strdup(name);
    char *dot = strrchr(s, '.');
    if (dot && dot != s)
        *dot = 0;
    return s;
}

static int item_cmp(const void *a, const void *b)
{
    const Item *x = a, *y = b;
    if (x->is_dir != y->is_dir)
        return y->is_dir - x->is_dir;
    return strcasecmp(x->label, y->label);
}

void roms_load(const Emu *e, const char *folder, ItemList *out)
{
    memset(out, 0, sizeof *out);
    DIR *d = opendir(folder);
    if (!d) {
        fprintf(stderr, "launcher: cannot open %s: %s\n", folder, strerror(errno));
        return;
    }
    /* Box art keeps the folder structure below the ROM folder. */
    const char *sub = folder + strlen(e->rompath);
    struct dirent *de;
    while ((de = readdir(d))) {
        if (skip_entry(de->d_name))
            continue;
        int dir = de->d_type == DT_DIR;
        if (de->d_type == DT_UNKNOWN || de->d_type == DT_LNK) {
            char *p = join(folder, de->d_name);
            dir = is_dir(p);
            free(p);
        }
        if (!dir && !ext_ok(e->exts, de->d_name))
            continue;
        Item *it = items_push(out);
        it->is_dir = dir;
        it->label = dir ? strdup(de->d_name) : strip_ext(de->d_name);
        it->path = join(folder, de->d_name);
        it->launch = strdup(e->launch);
        if (e->imgpath && !dir)
            it->img = strfmt("%s%s/%s.png", e->imgpath, sub, it->label);
    }
    closedir(d);
    qsort(out->v, (size_t)out->n, sizeof(Item), item_cmp);
}

static void index_dir(const Emu *e, const char *folder, ItemList *out)
{
    ItemList here;
    roms_load(e, folder, &here);
    for (int i = 0; i < here.n; i++) {
        Item *src = &here.v[i];
        if (src->is_dir) {
            index_dir(e, src->path, out);
            continue;
        }
        Item *it = items_push(out);
        *it = *src;
        it->sublabel = strdup(e->label);
        memset(src, 0, sizeof *src);
    }
    items_free(&here);
}

void roms_index(const EmuList *emus, ItemList *out)
{
    memset(out, 0, sizeof *out);
    for (int i = 0; i < emus->n; i++)
        index_dir(&emus->v[i], emus->v[i].rompath, out);
    qsort(out->v, (size_t)out->n, sizeof(Item), item_cmp);
}

/* recentlist.json / favourite2.json hold one JSON object per line. */
static void lines_load(const char *file, const EmuList *emus, ItemList *out)
{
    memset(out, 0, sizeof *out);
    char *path = join(sd_root(), file);
    char *buf = read_file(path, NULL);
    free(path);
    if (!buf)
        return;
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        cJSON *j = cJSON_Parse(line);
        const char *rp = j ? jstr(j, "rompath") : NULL;
        const char *launch = j ? jstr(j, "launch") : NULL;
        if (!rp || !launch) {
            if (*line && strspn(line, " \t\r") != strlen(line))
                fprintf(stderr, "launcher: skipping malformed line in %s\n", file);
            cJSON_Delete(j);
            continue;
        }
        Item *it = items_push(out);
        it->path = sd_path(rp);
        it->launch = sd_path(launch);
        const char *label = jstr(j, "label");
        it->label = label ? strdup(label) : strip_ext(strrchr(it->path, '/') ? strrchr(it->path, '/') + 1 : it->path);
        const char *img = jstr(j, "imgpath");
        it->img = img && *img ? sd_path(img) : NULL;
        const Emu *e = emu_for_rom(emus, it->path);
        it->sublabel = dupnull(e ? e->label : jstr(j, "sublabel"));
        cJSON_Delete(j);
    }
    free(buf);
}

void recents_load(const EmuList *emus, ItemList *out) { lines_load("Roms/recentlist.json", emus, out); }
void favourites_load(const EmuList *emus, ItemList *out) { lines_load("Roms/favourite2.json", emus, out); }

void apps_load(ItemList *out)
{
    memset(out, 0, sizeof *out);
    char *apps = join(sd_root(), "Apps");
    DIR *d = opendir(apps);
    if (!d) {
        fprintf(stderr, "launcher: cannot open %s: %s\n", apps, strerror(errno));
        free(apps);
        return;
    }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.')
            continue;
        char *dir = join(apps, de->d_name);
        char *cfg = join(dir, "config.json");
        cJSON *j = read_json(cfg);
        free(cfg);
        const char *launch = j ? jstr(j, "launch") : NULL;
        const char *label = j ? jstr(j, "label") : NULL;
        if (!launch || !label) {
            cJSON_Delete(j);
            free(dir);
            continue;
        }
        Item *it = items_push(out);
        it->label = strdup(label);
        it->path = dir;
        it->launch = resolve(dir, launch);
        it->img = resolve(dir, jstr(j, "icon"));
        cJSON_Delete(j);
    }
    closedir(d);
    free(apps);
    qsort(out->v, (size_t)out->n, sizeof(Item), item_cmp);
}

/* ---------- launching ---------- */

/* Single-quote a string for /bin/sh. */
static void put_quoted(FILE *f, const char *s)
{
    fputc('\'', f);
    for (; *s; s++) {
        if (*s == '\'')
            fputs("'\\''", f);
        else
            fputc(*s, f);
    }
    fputc('\'', f);
}

static char *on_device(const char *path)
{
    /* Commands run on the device, so paths go back under /mnt/SDCARD. */
    const char *root = sd_root();
    size_t n = strlen(root);
    char *out;
    if (strcmp(root, SDCARD) && !strncmp(path, root, n))
        out = strfmt("%s%s", SDCARD, path + n);
    else
        out = strdup(path);
    return out;
}

static const char *cmd_file(void)
{
    const char *p = getenv("LAUNCHER_CMD_FILE");
    return p && *p ? p : "/tmp/cmd_to_run.sh";
}

static int write_atomic(const char *path, const char *data, size_t len)
{
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        fprintf(stderr, "launcher: cannot write %s: %s\n", tmp, strerror(errno));
        return -1;
    }
    ssize_t w = write(fd, data, len);
    int ok = w == (ssize_t)len && fsync(fd) == 0;
    close(fd);
    if (!ok || rename(tmp, path) != 0) {
        fprintf(stderr, "launcher: cannot write %s: %s\n", path, strerror(errno));
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* ---------- play time ---------- */

#define PLAYTIME_LOG "System/etc/sleek_playtime.log"
#define PLAY_MAX (24 * 3600)

static const char *session_file(void)
{
    const char *e = getenv("LAUNCHER_SESSION");
    return e && *e ? e : "/tmp/sleek_session";
}

static cJSON *play;     /* device ROM path -> seconds */

static void play_add(const char *drom, double secs)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(play, drom);
    if (cJSON_IsNumber(v))
        cJSON_SetNumberValue(v, v->valuedouble + secs);
    else
        cJSON_AddNumberToObject(play, drom, secs);
}

static void play_load(void)
{
    if (play)
        return;
    play = cJSON_CreateObject();
    char *path = join(sd_root(), PLAYTIME_LOG);
    char *buf = read_file(path, NULL);
    free(path);
    if (!buf)
        return;
    char *save = NULL;
    /* One session per line: start<TAB>end<TAB>device ROM path. */
    for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t2 || !t2[1])
            continue;
        long a = strtol(line, NULL, 10), b = strtol(t1 + 1, NULL, 10);
        if (b > a && b - a <= PLAY_MAX)
            play_add(t2 + 1, (double)(b - a));
    }
    free(buf);
}

long playtime_get(const char *rompath)
{
    play_load();
    char *d = on_device(rompath);
    cJSON *v = cJSON_GetObjectItemCaseSensitive(play, d);
    free(d);
    return cJSON_IsNumber(v) ? (long)v->valuedouble : 0;
}

void playtime_close_session(void)
{
    char *buf = read_file(session_file(), NULL);
    if (!buf)
        return;
    unlink(session_file());
    char *tab = strchr(buf, '\t');
    char *nl = tab ? strchr(tab, '\n') : NULL;
    if (nl)
        *nl = 0;
    long start = strtol(buf, NULL, 10), end = (long)time(NULL);
    if (tab && tab[1] && start > 0 && end > start && end - start <= PLAY_MAX) {
        char *path = join(sd_root(), PLAYTIME_LOG);
        FILE *f = fopen(path, "a");
        if (f) {
            fprintf(f, "%ld\t%ld\t%s\n", start, end, tab + 1);
            fclose(f);
        } else {
            fprintf(stderr, "launcher: cannot write %s: %s\n", path, strerror(errno));
        }
        free(path);
        if (play)
            play_add(tab + 1, (double)(end - start));
    }
    free(buf);
}

static int write_cmd(const char *dir, const char *launch, const char *arg, const char *core, int track)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    char *ddir = on_device(dir), *dlaunch = on_device(launch);
    fputs("#!/bin/sh\n", f);
    if (core) {
        /* CrossMix launch scripts read the chosen launchlist entry (e.g. "Perf.") from this log line. */
        char *mark = strfmt("load_launcher.sh : %s dowork 0x", core);
        fputs("mkdir -p /tmp/log\necho ", f);
        put_quoted(f, mark);
        fputs(" >>/tmp/log/messages\n", f);
        free(mark);
    }
    if (track && arg) {
        /* The next launcher start turns this into a play-time entry. */
        char *darg = on_device(arg);
        fputs("printf '%s\\t%s\\n' \"$(date +%s)\" ", f);
        put_quoted(f, darg);
        fputs(" >", f);
        put_quoted(f, session_file());
        fputc('\n', f);
        free(darg);
    }
    fputs("cd ", f);
    put_quoted(f, ddir);
    fputs("\nchmod a+x ", f);
    put_quoted(f, dlaunch);
    fputc('\n', f);
    put_quoted(f, dlaunch);
    if (arg) {
        char *darg = on_device(arg);
        fputc(' ', f);
        put_quoted(f, darg);
        free(darg);
    }
    fputc('\n', f);
    fclose(f);
    free(ddir);
    free(dlaunch);
    int r = write_atomic(cmd_file(), buf, len);
    if (r == 0)
        chmod(cmd_file(), 0755);
    free(buf);
    return r;
}

static void recents_add(const Item *it)
{
    char *path = join(sd_root(), "Roms/recentlist.json");
    char *old = read_file(path, NULL);
    char *drom = on_device(it->path), *dlaunch = on_device(it->launch);
    char *dimg = it->img ? on_device(it->img) : strdup("");
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "label", it->label);
    cJSON_AddStringToObject(j, "rompath", drom);
    cJSON_AddStringToObject(j, "imgpath", dimg);
    cJSON_AddStringToObject(j, "launch", dlaunch);
    cJSON_AddNumberToObject(j, "type", 23);
    char *line = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);

    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    fprintf(f, "%s\n", line);
    int kept = 1;
    if (old) {
        char *save = NULL;
        for (char *l = strtok_r(old, "\n", &save); l && kept < RECENT_MAX; l = strtok_r(NULL, "\n", &save)) {
            cJSON *o = cJSON_Parse(l);
            const char *rp = o ? jstr(o, "rompath") : NULL;
            if (rp && strcmp(rp, drom)) {
                fprintf(f, "%s\n", l);
                kept++;
            }
            cJSON_Delete(o);
        }
    }
    fclose(f);
    write_atomic(path, buf, len);
    free(buf); free(line); free(old); free(path); free(drom); free(dlaunch); free(dimg);
}

static int launch_with(const Item *it, const Item *recent, const char *core);

int favourite_toggle(const Item *it)
{
    char *path = join(sd_root(), "Roms/favourite2.json");
    char *old = read_file(path, NULL);
    char *drom = on_device(it->path);
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    int found = 0;
    if (old) {
        char *save = NULL;
        for (char *l = strtok_r(old, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
            cJSON *o = cJSON_Parse(l);
            const char *rp = o ? jstr(o, "rompath") : NULL;
            if (rp && !strcmp(rp, drom))
                found = 1;
            else
                fprintf(f, "%s\n", l);
            cJSON_Delete(o);
        }
    }
    if (!found) {
        /* Same keys, in the same order, as the stock MainUI writes. */
        char *dlaunch = on_device(it->launch);
        char *dimg = it->img ? on_device(it->img) : strdup("");
        cJSON *j = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "label", it->label);
        cJSON_AddStringToObject(j, "launch", dlaunch);
        cJSON_AddNumberToObject(j, "type", 23);
        cJSON_AddStringToObject(j, "rompath", drom);
        cJSON_AddStringToObject(j, "imgpath", dimg);
        cJSON_AddStringToObject(j, "sublabel", it->sublabel ? it->sublabel : "");
        char *line = cJSON_PrintUnformatted(j);
        fprintf(f, "%s\n", line);
        cJSON_Delete(j);
        free(line); free(dlaunch); free(dimg);
    }
    fclose(f);
    int r = write_atomic(path, buf, len);
    free(buf); free(old); free(path); free(drom);
    return r < 0 ? -1 : !found;
}

static cJSON *cores;

static const char *cores_file(void)
{
    static char *p;
    if (!p)
        p = join(sd_root(), "System/etc/launcher_cores.json");
    return p;
}

const char *core_get(const char *rompath)
{
    if (!cores) {
        cores = read_json(cores_file());
        if (!cores)
            cores = cJSON_CreateObject();
    }
    char *drom = on_device(rompath);
    const char *v = jstr(cores, drom);
    free(drom);
    return v;
}

int core_index(const Emu *e, const char *rompath)
{
    const char *v = core_get(rompath);
    if (!e || !v)
        return -1;
    for (int i = 0; i < e->ncores; i++)
        if (!strcmp(v, e->core_name[i]))
            return i;
    /* Older launcher versions stored the script path. */
    char *own = sd_path(v);
    int r = -1;
    for (int i = 0; own && r < 0 && i < e->ncores; i++)
        if (!strcmp(own, e->core_launch[i]))
            r = i;
    free(own);
    return r;
}

int core_set(const char *rompath, const char *name)
{
    core_get(rompath);
    char *drom = on_device(rompath);
    cJSON_DeleteItemFromObjectCaseSensitive(cores, drom);
    if (name)
        cJSON_AddStringToObject(cores, drom, name);
    free(drom);
    char *text = cJSON_Print(cores);
    int r = write_atomic(cores_file(), text, strlen(text));
    free(text);
    return r;
}

int launch_rom(const Emu *e, const Item *it)
{
    int i = core_index(e, it->path);
    Item use = *it;
    if (i >= 0)
        use.launch = e->core_launch[i];
    return launch_with(&use, it, i >= 0 ? e->core_name[i] : NULL);
}

static int launch_with(const Item *it, const Item *recent, const char *core)
{
    char *dir = strdup(it->launch);
    char *slash = strrchr(dir, '/');
    if (slash)
        *slash = 0;
    int r = write_cmd(dir, it->launch, it->path, core, 1);
    free(dir);
    if (r == 0)
        recents_add(recent);
    return r;
}

int launch_app(const Item *it) { return write_cmd(it->path, it->launch, NULL, NULL, 0); }

/* ---------- System Tools ---------- */

char *tools_root(void) { return join(sd_root(), "Apps/SystemTools/Menu"); }

static int theme_has(const char *theme, const char *file)
{
    if (!theme)
        return 0;
    char *p = join(theme, file);
    int r = access(p, F_OK) == 0;
    free(p);
    return r;
}

static int cfg_on(const cJSON *cfg, const char *key)
{
    const cJSON *v = cfg ? cJSON_GetObjectItemCaseSensitive(cfg, key) : NULL;
    if (cJSON_IsNumber(v))
        return v->valueint == 1;
    return cJSON_IsString(v) && !strcmp(v->valuestring, "1");
}

/* Folder names follow Apps/SystemTools/launch.sh: "PARENT##NAME", where
 * " (state)" shows enabled/disabled and " (value)" the current setting. */
static char *tool_label(const char *name, const cJSON *cfg, const char *theme)
{
    const char *h = strstr(name, "##");
    const char *disp = h ? h + 2 : name;
    size_t n = strlen(disp);
    int state;
    if (n > 8 && !strcmp(disp + n - 8, " (state)"))
        state = 1;
    else if (n > 8 && !strcmp(disp + n - 8, " (value)"))
        state = 0;
    else
        return strdup(disp);
    char *key = strndup(disp, n - 8);
    char *out;
    if (state) {
        int on;
        if (!strcmp(key, "CLICK"))
            on = theme_has(theme, "sound/click.wav");
        else if (!strcmp(key, "MUSIC"))
            on = theme_has(theme, "sound/bgm.mp3");
        else if (!strcmp(key, "TOP LEFT LOGO"))
            on = !theme_has(theme, "skin/nav-logo-off.png");
        else
            on = cfg_on(cfg, key);
        out = strfmt("%s (%s)", key, on ? "enabled" : "disabled");
    } else if (!strcmp(key, "THEMES")) {
        char *t = theme ? strdup(theme) : strdup("not set");
        size_t tl = strlen(t);
        while (tl > 1 && t[tl - 1] == '/')
            t[--tl] = 0;
        const char *b = strrchr(t, '/');
        out = strfmt("%s (%s)", key, b ? b + 1 : t);
        free(t);
    } else {
        const char *ck = !strcmp(key, "OSD BUTTON ACTION") ? "NightMode_OSD"
                         : !strcmp(key, "SHORTCUT ACTION") ? "NightMode" : key;
        const cJSON *v = cfg ? cJSON_GetObjectItemCaseSensitive(cfg, ck) : NULL;
        if (cJSON_IsNumber(v))
            out = strfmt("%s (%d)", key, v->valueint);
        else if (cJSON_IsString(v) && *v->valuestring)
            out = strfmt("%s (%s)", key, v->valuestring);
        else
            out = strfmt("%s (Default)", key);
    }
    free(key);
    return out;
}

void tools_load(const char *folder, ItemList *out)
{
    memset(out, 0, sizeof *out);
    char *menu = tools_root();
    int root = !strcmp(folder, menu);
    const char *base = strrchr(folder, '/');
    base = base ? base + 1 : folder;
    const char *bh = strstr(base, "##");
    const char *disp = bh ? bh + 2 : base;
    size_t dl = strlen(disp);

    char *cp = join(sd_root(), "System/etc/crossmix.json");
    cJSON *cfg = read_json(cp);
    free(cp);
    cJSON *sys = read_json("/mnt/UDISK/system.json");
    const char *theme = sys ? jstr(sys, "theme") : NULL;

    DIR *d = opendir(menu);
    struct dirent *de;
    while (d && (de = readdir(d))) {
        if (de->d_name[0] == '.' || !strncmp(de->d_name, "Imgs", 4))
            continue;
        const char *h = strstr(de->d_name, "##");
        int child = root ? h == NULL
                         : h && (size_t)(h - de->d_name) == dl && !strncmp(de->d_name, disp, dl);
        if (!child)
            continue;
        char *p = join(menu, de->d_name);
        if (!is_dir(p)) {
            free(p);
            continue;
        }
        Item *it = items_push(out);
        it->is_dir = 1;
        it->path = p;
        it->label = tool_label(de->d_name, cfg, theme);
    }
    if (d)
        closedir(d);

    d = opendir(folder);
    while (d && (de = readdir(d))) {
        size_t n = strlen(de->d_name);
        if (de->d_name[0] == '.' || n < 4 || strcmp(de->d_name + n - 3, ".sh"))
            continue;
        Item *it = items_push(out);
        it->path = join(folder, de->d_name);
        it->launch = strdup(it->path);
        it->label = strip_ext(de->d_name);
    }
    if (d)
        closedir(d);
    cJSON_Delete(sys);
    cJSON_Delete(cfg);
    free(menu);
    qsort(out->v, (size_t)out->n, sizeof(Item), item_cmp);
}

int launch_tool(const char *script, const char *arg)
{
    char *dir = strdup(script);
    char *s = strrchr(dir, '/');
    if (s)
        *s = 0;
    int r = write_cmd(dir, script, arg, NULL, 0);
    free(dir);
    return r;
}
