#define _GNU_SOURCE
#include "sysset.h"
#include "cJSON.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

SysState sys;
const int DISP_MIN[DISP_COUNT] = {0, 1, 1, 0};
const int DISP_MAX[DISP_COUNT] = {10, 10, 10, 10};
static const char *DISP_KEY[DISP_COUNT] = {"brightness", "colorbrightness", "colorcontrast", "colorsaturation"};
static const char *DISP_ATTR[DISP_COUNT] = {
    NULL, "/sys/devices/virtual/disp/disp/attr/enhance_bright",
    "/sys/devices/virtual/disp/disp/attr/enhance_contrast",
    "/sys/devices/virtual/disp/disp/attr/enhance_saturation"};

#define SYSTEM_JSON "/mnt/UDISK/system.json"
#define FLAG_DIR "/tmp/system"
#define WPA_DIR "/etc/wifi/sockets"
#define WPA_SOCK WPA_DIR "/wlan0"
#define BT_REQ "/tmp/bluetooth_request"
#define BT_RES "/tmp/bluetooth_result"
#define BT_READY "/tmp/bluetooth_ready"

/* LAUNCHER_SYSROOT prefixes every system path, for desktop runs against fakes.
 * Desktop runs also skip the shell commands (DHCP client). */
static char root[256];
static int ino = -1, wd_wifi = -1, wd_sock = -1, wd_tmp = -1, wd_udisk = -1;
static int nl = -1, wpa = -1, wpa_ev = -1, bt = -1;
static char wpa_local[2][300];
static char btbuf[32768];
static size_t btlen;
static int new_net_id = -1;    /* network added by the last join, removed again on a wrong password */

static void say(char *msg, size_t n, const char *fmt, ...)
{
    if (!msg || !n)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, n, fmt, ap);
    va_end(ap);
}

static const char *P(const char *path)
{
    static char buf[4][600];
    static int k;
    k = (k + 1) % 4;
    snprintf(buf[k], sizeof buf[k], "%s%s", root, path);
    return buf[k];
}

static char *slurp(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b);
        b = NULL;
    }
    if (b)
        b[n] = 0;
    fclose(f);
    return b;
}

static int write_atomic(const char *path, const char *data, size_t len)
{
    char tmp[700];
    snprintf(tmp, sizeof tmp, "%s.launcher", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    int ok = write(fd, data, len) == (ssize_t)len;
    if (close(fd) != 0 || !ok || rename(tmp, path) != 0) {
        int e = errno;
        unlink(tmp);
        errno = e;
        return -1;
    }
    return 0;
}

/* ---------- system.json ---------- */

static void load_system_json(void)
{
    static const int def[DISP_COUNT] = {5, 5, 5, 5};
    char *s = slurp(P(SYSTEM_JSON));
    cJSON *j = s ? cJSON_Parse(s) : NULL;
    free(s);
    cJSON *v;
    sys.wifi_on = (v = cJSON_GetObjectItem(j, "wifi")) && cJSON_IsNumber(v) ? v->valueint : 0;
    sys.bt_on = (v = cJSON_GetObjectItem(j, "bluetooth")) && cJSON_IsNumber(v) ? v->valueint : 0;
    for (int i = 0; i < DISP_COUNT; i++)
        sys.disp[i] = (v = cJSON_GetObjectItem(j, DISP_KEY[i])) && cJSON_IsNumber(v) ? v->valueint : def[i];
    cJSON_Delete(j);
}

static int system_json_set(const char *key, int value)
{
    char *s = slurp(P(SYSTEM_JSON));
    cJSON *j = s ? cJSON_Parse(s) : NULL;
    free(s);
    if (!j) {
        errno = ENOENT;
        return -1;
    }
    if (cJSON_GetObjectItem(j, key))
        cJSON_ReplaceItemInObject(j, key, cJSON_CreateNumber(value));
    else
        cJSON_AddNumberToObject(j, key, value);
    char *out = cJSON_Print(j);
    cJSON_Delete(j);
    int r = write_atomic(P(SYSTEM_JSON), out, strlen(out));
    free(out);
    return r;
}

/* hardwareservice acts on a file appearing in /tmp/system, then deletes it. */
static int hw_request(const char *name, const char *content, char *msg, size_t n)
{
    char path[600];
    snprintf(path, sizeof path, "%s", P(FLAG_DIR));
    struct stat st;
    if (stat(path, &st) != 0) {
        say(msg, n, "The system service is not running");
        return -1;
    }
    snprintf(path, sizeof path, "%s/%s", P(FLAG_DIR), name);
    if (write_atomic(path, content, strlen(content)) != 0) {
        say(msg, n, "Could not write %s: %s", name, strerror(errno));
        return -1;
    }
    return 0;
}

/* ---------- display ---------- */

int disp_set(int which, int value, char *msg, size_t n)
{
    if (value < DISP_MIN[which]) value = DISP_MIN[which];
    if (value > DISP_MAX[which]) value = DISP_MAX[which];
    if (which == DISP_BRIGHTNESS) {
        char b[16];
        snprintf(b, sizeof b, "%d", value);
        if (hw_request("set_brightness", b, msg, n) != 0)
            return -1;
    } else {
        FILE *f = fopen(P(DISP_ATTR[which]), "w");
        if (!f || fprintf(f, "%d", value * 10) < 0 || fclose(f) != 0) {
            say(msg, n, "Could not set the display: %s", strerror(errno));
            return -1;
        }
        if (system_json_set(DISP_KEY[which], value) != 0) {
            say(msg, n, "Could not save the display setting: %s", strerror(errno));
            return -1;
        }
    }
    sys.disp[which] = value;
    return 0;
}

/* The stock MainUI applies the saved display settings when it starts; with
 * the launcher in its place nothing did, so the screen stayed at the panel
 * default until a setting was changed. Apply them once per boot. */
#define DISP_APPLIED "/tmp/crossmix_display_applied"

static void disp_apply_saved(void)
{
    if (access(P(DISP_APPLIED), F_OK) == 0)
        return;
    char msg[160];
    int ok = 1;
    for (int i = 0; i < DISP_COUNT; i++) {
        if (disp_set(i, sys.disp[i], msg, sizeof msg) != 0) {
            fprintf(stderr, "launcher: %s\n", msg);
            ok = 0;
        }
    }
    int fd = ok ? open(P(DISP_APPLIED), O_WRONLY | O_CREAT | O_CLOEXEC, 0644) : -1;
    if (fd >= 0)
        close(fd);
}

/* ---------- Wi-Fi: wpa_supplicant control interface ---------- */

static int wpa_socket(int k)
{
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    snprintf(wpa_local[k], sizeof wpa_local[k], "%s/tmp/launcher-wpa-%d-%d", root, (int)getpid(), k);
    snprintf(a.sun_path, sizeof a.sun_path, "%s", wpa_local[k]);
    unlink(a.sun_path);
    struct sockaddr_un d = {.sun_family = AF_UNIX};
    snprintf(d.sun_path, sizeof d.sun_path, "%s", P(WPA_SOCK));
    struct timeval tv = {3, 0};
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || connect(fd, (struct sockaddr *)&d, sizeof d) != 0 ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) != 0) {
        int e = errno;
        close(fd);
        unlink(wpa_local[k]);
        errno = e;
        return -1;
    }
    return fd;
}

/* Sends a command and waits (blocking, 3 s limit) for its reply. */
static int wpa_cmd_on(int fd, const char *cmd, char *reply, size_t n)
{
    if (send(fd, cmd, strlen(cmd), 0) < 0)
        return -1;
    for (;;) {
        ssize_t r = recv(fd, reply, n - 1, 0);
        if (r < 0)
            return -1;
        reply[r] = 0;
        if (reply[0] != '<')    /* skip event messages on the attached socket */
            return (int)r;
    }
}

static int wpa_cmd(const char *cmd, char *reply, size_t n)
{
    if (wpa < 0) {
        errno = ENOTCONN;
        return -1;
    }
    return wpa_cmd_on(wpa, cmd, reply, n);
}

static int wpa_ok(const char *cmd, char *msg, size_t n)
{
    char r[256];
    if (wpa_cmd(cmd, r, sizeof r) < 0) {
        say(msg, n, "Wi-Fi did not answer: %s", strerror(errno));
        return -1;
    }
    if (strncmp(r, "OK", 2) != 0) {
        say(msg, n, "Wi-Fi refused %s", cmd);
        return -1;
    }
    return 0;
}

/* wpa_supplicant prints SSIDs with printf_encode(): undo it. */
static void ssid_decode(const char *in, char *out, size_t n)
{
    size_t o = 0;
    for (const char *p = in; *p && o + 1 < n; p++) {
        if (*p != '\\') {
            out[o++] = *p;
            continue;
        }
        p++;
        switch (*p) {
        case 'n': out[o++] = '\n'; break;
        case 'r': out[o++] = '\r'; break;
        case 't': out[o++] = '\t'; break;
        case 'e': out[o++] = 27; break;
        case 'x':
            if (isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
                char h[3] = {p[1], p[2], 0};
                out[o++] = (char)strtol(h, NULL, 16);
                p += 2;
            }
            break;
        case 0: p--; break;
        default: out[o++] = *p; break;
        }
    }
    out[o] = 0;
}

static int net_cmp(const void *a, const void *b)
{
    const WifiNet *x = a, *y = b;
    if (x->current != y->current) return y->current - x->current;
    if (x->saved != y->saved) return y->saved - x->saved;
    return y->signal - x->signal;
}

static void wifi_status(void)
{
    char r[2048];
    sys.wifi_state[0] = sys.wifi_ssid[0] = sys.wifi_ip[0] = 0;
    if (wpa_cmd("STATUS", r, sizeof r) < 0)
        return;
    char *save = NULL;
    for (char *l = strtok_r(r, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        if (!strncmp(l, "wpa_state=", 10)) snprintf(sys.wifi_state, sizeof sys.wifi_state, "%s", l + 10);
        else if (!strncmp(l, "ssid=", 5)) ssid_decode(l + 5, sys.wifi_ssid, sizeof sys.wifi_ssid);
        else if (!strncmp(l, "ip_address=", 11)) snprintf(sys.wifi_ip, sizeof sys.wifi_ip, "%s", l + 11);
    }
    const char *s = sys.wifi_state;
    sys.wifi_connecting = !strcmp(s, "AUTHENTICATING") || !strcmp(s, "ASSOCIATING") || !strcmp(s, "ASSOCIATED") ||
                          !strcmp(s, "4WAY_HANDSHAKE") || !strcmp(s, "GROUP_HANDSHAKE");
}

static void wifi_load(void)
{
    static char r[32768];
    sys.nnets = 0;
    if (wpa_cmd("SCAN_RESULTS", r, sizeof r) < 0)
        return;
    char *save = NULL;
    strtok_r(r, "\n", &save);   /* header */
    for (char *l = strtok_r(NULL, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        char *f[5] = {0};
        char *s2 = NULL, *p = l;
        for (int i = 0; i < 5; i++) {
            f[i] = strsep(&p, "\t");
            if (!f[i]) break;
        }
        (void)s2;
        if (!f[4] || !f[4][0])
            continue;           /* hidden network */
        char ssid[64];
        ssid_decode(f[4], ssid, sizeof ssid);
        int sig = atoi(f[2]);
        WifiNet *w = NULL;
        for (int i = 0; i < sys.nnets; i++)
            if (!strcmp(sys.nets[i].ssid, ssid)) w = &sys.nets[i];
        if (!w) {
            if (sys.nnets == (int)(sizeof sys.nets / sizeof sys.nets[0]))
                continue;
            w = &sys.nets[sys.nnets++];
            memset(w, 0, sizeof *w);
            snprintf(w->ssid, sizeof w->ssid, "%s", ssid);
            w->id = -1;
            w->signal = sig;
        } else if (sig > w->signal) {
            w->signal = sig;
        }
        if (strstr(f[3], "WPA") || strstr(f[3], "WEP") || strstr(f[3], "SAE") || strstr(f[3], "EAP"))
            w->secure = 1;
    }
    if (wpa_cmd("LIST_NETWORKS", r, sizeof r) >= 0) {
        save = NULL;
        strtok_r(r, "\n", &save);
        for (char *l = strtok_r(NULL, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
            char *p = l, *id = strsep(&p, "\t"), *ss = strsep(&p, "\t");
            strsep(&p, "\t");
            char *flags = p ? p : "";
            if (!id || !ss)
                continue;
            char ssid[64];
            ssid_decode(ss, ssid, sizeof ssid);
            for (int i = 0; i < sys.nnets; i++)
                if (!strcmp(sys.nets[i].ssid, ssid)) {
                    sys.nets[i].saved = 1;
                    sys.nets[i].id = atoi(id);
                    sys.nets[i].current = strstr(flags, "[CURRENT]") != NULL;
                }
        }
    }
    qsort(sys.nets, (size_t)sys.nnets, sizeof sys.nets[0], net_cmp);
}

static void wpa_close(void)
{
    for (int k = 0; k < 2; k++) {
        int *fd = k ? &wpa_ev : &wpa;
        if (*fd >= 0) {
            close(*fd);
            unlink(wpa_local[k]);
            *fd = -1;
        }
    }
    sys.wifi_ready = sys.wifi_scanning = sys.wifi_connecting = 0;
    sys.nnets = 0;
    sys.wifi_state[0] = sys.wifi_ssid[0] = sys.wifi_ip[0] = 0;
}

static int wpa_open(char *msg, size_t n)
{
    if (wpa >= 0)
        return 0;
    char r[64];
    wpa = wpa_socket(0);
    wpa_ev = wpa < 0 ? -1 : wpa_socket(1);
    if (wpa < 0 || wpa_ev < 0 || wpa_cmd_on(wpa_ev, "ATTACH", r, sizeof r) < 0 || strncmp(r, "OK", 2)) {
        say(msg, n, "Could not reach Wi-Fi: %s", strerror(errno));
        wpa_close();
        return -1;
    }
    sys.wifi_ready = 1;
    wifi_status();
    wifi_load();
    return 0;
}

static void start_dhcp(void)
{
    /* What MainUI runs after it joins a network. */
    if (root[0])
        return;
    if (system("killall -9 udhcpc; udhcpc -i wlan0 &") != 0)
        fprintf(stderr, "launcher: could not restart udhcpc\n");
}

static void wpa_event(char *msg, size_t n)
{
    char ev[2048];
    ssize_t r = recv(wpa_ev, ev, sizeof ev - 1, MSG_DONTWAIT);
    if (r <= 0)
        return;
    ev[r] = 0;
    if (strstr(ev, "CTRL-EVENT-SCAN-STARTED")) {
        sys.wifi_scanning = 1;
    } else if (strstr(ev, "CTRL-EVENT-SCAN-RESULTS")) {
        sys.wifi_scanning = 0;
        wifi_load();
    } else if (strstr(ev, "CTRL-EVENT-CONNECTED")) {
        new_net_id = -1;
        wifi_status();
        wifi_load();
        start_dhcp();
    } else if (strstr(ev, "CTRL-EVENT-DISCONNECTED") || strstr(ev, "Trying to associate")) {
        wifi_status();
    } else if (strstr(ev, "CTRL-EVENT-SSID-TEMP-DISABLED") && strstr(ev, "reason=WRONG_KEY")) {
        char ssid[64] = "";
        const char *s = strstr(ev, "ssid=\"");
        if (s) {
            char raw[128];
            snprintf(raw, sizeof raw, "%s", s + 6);
            char *q = strrchr(raw, '"');
            if (q) *q = 0;
            ssid_decode(raw, ssid, sizeof ssid);
        }
        say(msg, n, "Wrong password for %s", ssid);
        if (new_net_id >= 0) {
            char cmd[48];
            snprintf(cmd, sizeof cmd, "REMOVE_NETWORK %d", new_net_id);
            new_net_id = -1;
            if (wpa_ok(cmd, NULL, 0) == 0)
                wpa_ok("SAVE_CONFIG", NULL, 0);
        }
        wifi_status();
        wifi_load();
    } else if (strstr(ev, "CTRL-EVENT-TERMINATING")) {
        wpa_close();
    }
}

int wifi_set_enabled(int on, char *msg, size_t n)
{
    if (hw_request(on ? "wifi_turn_on" : "wifi_turn_off", "", msg, n) != 0)
        return -1;
    sys.wifi_on = on;
    if (!on)
        wpa_close();
    return 0;
}

int wifi_scan(char *msg, size_t n)
{
    char r[64];
    if (wpa_cmd("SCAN", r, sizeof r) < 0) {
        say(msg, n, "Wi-Fi did not answer: %s", strerror(errno));
        return -1;
    }
    if (!strncmp(r, "FAIL-BUSY", 9) || !strncmp(r, "OK", 2)) {
        sys.wifi_scanning = 1;
        return 0;
    }
    say(msg, n, "Wi-Fi could not scan");
    return -1;
}

int wifi_join(const WifiNet *net, const char *psk, char *msg, size_t n)
{
    char cmd[400], r[64];
    int id = net->id;
    if (id < 0) {
        if (wpa_cmd("ADD_NETWORK", r, sizeof r) < 0 || !isdigit((unsigned char)r[0])) {
            say(msg, n, "Wi-Fi could not add %s", net->ssid);
            return -1;
        }
        id = atoi(r);
        char hex[140];
        size_t o = 0;
        for (const unsigned char *p = (const unsigned char *)net->ssid; *p && o + 3 < sizeof hex; p++)
            o += (size_t)snprintf(hex + o, sizeof hex - o, "%02x", *p);
        snprintf(cmd, sizeof cmd, "SET_NETWORK %d ssid %s", id, hex);
        if (wpa_ok(cmd, msg, n) != 0)
            return -1;
        new_net_id = id;
        if (!net->secure) {
            snprintf(cmd, sizeof cmd, "SET_NETWORK %d key_mgmt NONE", id);
            if (wpa_ok(cmd, msg, n) != 0)
                return -1;
        }
    }
    if (psk) {
        snprintf(cmd, sizeof cmd, "SET_NETWORK %d psk \"%s\"", id, psk);
        if (wpa_ok(cmd, NULL, 0) != 0) {
            say(msg, n, "Wi-Fi passwords are 8 to 63 characters");
            return -1;
        }
    }
    snprintf(cmd, sizeof cmd, "SELECT_NETWORK %d", id);
    if (wpa_ok(cmd, msg, n) != 0 || wpa_ok("SAVE_CONFIG", msg, n) != 0)
        return -1;
    sys.wifi_connecting = 1;
    return 0;
}

int wifi_forget(const WifiNet *net, char *msg, size_t n)
{
    char cmd[48];
    snprintf(cmd, sizeof cmd, "REMOVE_NETWORK %d", net->id);
    if (wpa_ok(cmd, msg, n) != 0 || wpa_ok("SAVE_CONFIG", msg, n) != 0)
        return -1;
    wifi_status();
    wifi_load();
    return 0;
}

/* ---------- Bluetooth: trimui_btmanager FIFOs ---------- */

/* btmanager takes one request per read() of the FIFO, so two writes that land
 * before it reads would merge. Requests that get a reply (getdevs, connect,
 * remove) are sent one at a time; others wait in this queue behind them. */
static char btq[8][40], bt_wait[16];
static int btq_n;

static int bt_write(const char *cmd, char *msg, size_t n)
{
    int fd = open(P(BT_REQ), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        say(msg, n, "Bluetooth is not ready");
        return -1;
    }
    int ok = write(fd, cmd, strlen(cmd)) == (ssize_t)strlen(cmd);
    int e = errno;
    close(fd);
    if (!ok) {
        say(msg, n, "Bluetooth did not take the request: %s", strerror(e));
        return -1;
    }
    if (!strncmp(cmd, "getdevs", 7) || !strncmp(cmd, "connect ", 8) || !strncmp(cmd, "remove ", 7))
        snprintf(bt_wait, sizeof bt_wait, "%.*s", (int)strcspn(cmd, " "), cmd);
    return 0;
}

static int bt_send(const char *cmd, char *msg, size_t n)
{
    if (!bt_wait[0])
        return bt_write(cmd, msg, n);
    if (btq_n == (int)(sizeof btq / sizeof btq[0])) {
        say(msg, n, "Bluetooth is busy");
        return -1;
    }
    snprintf(btq[btq_n++], sizeof btq[0], "%s", cmd);
    return 0;
}

static void bt_reply(const char *func, char *msg, size_t n)
{
    if (strcmp(func, bt_wait) != 0)
        return;
    bt_wait[0] = 0;
    while (btq_n > 0 && !bt_wait[0]) {
        char cmd[40];
        snprintf(cmd, sizeof cmd, "%s", btq[0]);
        memmove(btq, btq + 1, sizeof btq[0] * (size_t)--btq_n);
        bt_write(cmd, msg, n);
    }
}

static void bt_close(void)
{
    if (bt >= 0)
        close(bt);
    bt = -1;
    btlen = 0;
    btq_n = 0;
    bt_wait[0] = 0;
    sys.bt_ready = sys.bt_scanning = 0;
    sys.ndevs = 0;
    sys.bt_busy[0] = 0;
}

static void bt_open(char *msg, size_t n)
{
    if (bt >= 0)
        return;
    /* Opened read-write so the FIFO never reports hang-up between btmanager writes. */
    bt = open(P(BT_RES), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (bt < 0) {
        say(msg, n, "Bluetooth is not ready: %s", strerror(errno));
        return;
    }
    sys.bt_ready = 1;
    bt_send("getdevs", msg, n);
}

static int dev_cmp(const void *a, const void *b)
{
    const BtDev *x = a, *y = b;
    if (x->connected != y->connected) return y->connected - x->connected;
    if (x->paired != y->paired) return y->paired - x->paired;
    if (x->audio != y->audio) return y->audio - x->audio;
    return strcasecmp(x->name, y->name);
}

static const char *jget(cJSON *o, const char *k)
{
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static BtDev *dev_find(const char *addr)
{
    for (int i = 0; i < sys.ndevs; i++)
        if (!strcasecmp(sys.devs[i].addr, addr))
            return &sys.devs[i];
    return NULL;
}

static BtDev *dev_upsert(cJSON *o)
{
    const char *addr = jget(o, "addr");
    if (!addr || !addr[0])
        return NULL;
    BtDev *d = dev_find(addr);
    if (!d) {
        if (sys.ndevs == (int)(sizeof sys.devs / sizeof sys.devs[0]))
            return NULL;
        d = &sys.devs[sys.ndevs++];
        memset(d, 0, sizeof *d);
        snprintf(d->addr, sizeof d->addr, "%s", addr);
    }
    const char *s;
    if ((s = jget(o, "name")) && s[0]) snprintf(d->name, sizeof d->name, "%s", s);
    if (!d->name[0]) snprintf(d->name, sizeof d->name, "%s", d->addr);
    if ((s = jget(o, "icon"))) snprintf(d->icon, sizeof d->icon, "%s", s);
    cJSON *c = cJSON_GetObjectItem(o, "theclass");
    if (cJSON_IsString(c)) d->cls = (unsigned)strtoul(c->valuestring, NULL, 16);
    else if (cJSON_IsNumber(c)) d->cls = (unsigned)c->valuedouble;
    c = cJSON_GetObjectItem(o, "connected");
    if (cJSON_IsNumber(c)) d->connected = c->valueint != 0;
    d->audio = ((d->cls >> 8) & 0x1f) == 4 || !strncmp(d->icon, "audio", 5);
    return d;
}

static void bt_object(cJSON *o, char *msg, size_t n)
{
    const char *func = jget(o, "func");
    const char *err = jget(o, "error");
    cJSON *list = cJSON_GetObjectItem(o, "devices");
    if (!func)
        return;
    bt_reply(func, msg, n);
    if (cJSON_IsArray(list)) {
        int scan = !strcmp(func, "scan");
        if (!scan)
            for (int i = 0; i < sys.ndevs; i++)
                sys.devs[i].paired = 0;
        cJSON *d;
        cJSON_ArrayForEach(d, list) {
            BtDev *b = dev_upsert(d);
            if (b && !scan)
                b->paired = 1;
        }
    } else if (!strcmp(func, "connect")) {
        BtDev *b = err ? NULL : dev_upsert(o);
        const char *who = sys.bt_busy[0] && dev_find(sys.bt_busy) ? dev_find(sys.bt_busy)->name : "the device";
        if (err || !b || !b->connected)
            say(msg, n, "Could not connect to %s", b ? b->name : who);
        else
            b->paired = 1;
        sys.bt_busy[0] = 0;
    } else if (!strcmp(func, "remove")) {
        sys.bt_busy[0] = 0;
        bt_send("getdevs", msg, n);
    } else if (err) {
        say(msg, n, "Bluetooth: %s", err);
    } else {
        dev_upsert(o);
    }
    qsort(sys.devs, (size_t)sys.ndevs, sizeof sys.devs[0], dev_cmp);
}

/* btmanager writes one unformatted JSON object per message, with no separator. */
static void bt_read(char *msg, size_t n)
{
    for (;;) {
        if (btlen == sizeof btbuf - 1)
            btlen = 0;   /* a message larger than the buffer: drop it */
        ssize_t r = read(bt, btbuf + btlen, sizeof btbuf - 1 - btlen);
        if (r <= 0)
            break;
        btlen += (size_t)r;
    }
    size_t start = 0, i = 0;
    int depth = 0, str = 0, esc = 0;
    for (; i < btlen; i++) {
        char c = btbuf[i];
        if (str) {
            if (esc) esc = 0;
            else if (c == '\\') esc = 1;
            else if (c == '"') str = 0;
            continue;
        }
        if (c == '"') str = 1;
        else if (c == '{') { if (depth++ == 0) start = i; }
        else if (c == '}' && depth > 0 && --depth == 0) {
            char save = btbuf[i + 1];
            btbuf[i + 1] = 0;
            cJSON *o = cJSON_Parse(btbuf + start);
            btbuf[i + 1] = save;
            if (o) bt_object(o, msg, n);
            else fprintf(stderr, "launcher: bad btmanager message\n");
            cJSON_Delete(o);
            start = i + 1;
        }
    }
    if (depth == 0)
        start = btlen;
    memmove(btbuf, btbuf + start, btlen - start);
    btlen -= start;
}

int bt_set_enabled(int on, char *msg, size_t n)
{
    if (hw_request(on ? "bluetooth_turn_on" : "bluetooth_turn_off", "", msg, n) != 0)
        return -1;
    sys.bt_on = on;
    if (!on)
        bt_close();
    return 0;
}

int bt_scan(int on, char *msg, size_t n)
{
    if (bt_send(on ? "scan on" : "scan off", msg, n) != 0)
        return -1;
    sys.bt_scanning = on;
    return 0;
}

int bt_connect(const BtDev *d, char *msg, size_t n)
{
    char cmd[40];
    snprintf(cmd, sizeof cmd, "connect %s", d->addr);
    if (bt_send(cmd, msg, n) != 0)
        return -1;
    snprintf(sys.bt_busy, sizeof sys.bt_busy, "%s", d->addr);
    return 0;
}

int bt_forget(const BtDev *d, char *msg, size_t n)
{
    char cmd[40];
    snprintf(cmd, sizeof cmd, "remove %s", d->addr);
    if (bt_send(cmd, msg, n) != 0)
        return -1;
    snprintf(sys.bt_busy, sizeof sys.bt_busy, "%s", d->addr);
    return 0;
}

/* ---------- setup and events ---------- */

static void watch_sockets(char *msg, size_t n)
{
    if (wd_sock < 0)
        wd_sock = inotify_add_watch(ino, P(WPA_DIR), IN_CREATE | IN_DELETE);
    if (sys.wifi_on && access(P(WPA_SOCK), F_OK) == 0)
        wpa_open(msg, n);
}

void sys_init(void)
{
    const char *r = getenv("LAUNCHER_SYSROOT");
    snprintf(root, sizeof root, "%s", r ? r : "");
    load_system_json();
    disp_apply_saved();
    ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (ino < 0) {
        fprintf(stderr, "launcher: inotify: %s\n", strerror(errno));
    } else {
        wd_wifi = inotify_add_watch(ino, P("/etc/wifi"), IN_CREATE);
        wd_tmp = inotify_add_watch(ino, P("/tmp"), IN_CREATE | IN_DELETE);
        wd_udisk = inotify_add_watch(ino, P("/mnt/UDISK"), IN_CLOSE_WRITE | IN_MOVED_TO);
        watch_sockets(NULL, 0);
    }
    nl = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_ROUTE);
    struct sockaddr_nl sa = {.nl_family = AF_NETLINK, .nl_groups = RTMGRP_IPV4_IFADDR};
    if (nl >= 0 && bind(nl, (struct sockaddr *)&sa, sizeof sa) != 0) {
        fprintf(stderr, "launcher: netlink: %s\n", strerror(errno));
        close(nl);
        nl = -1;
    }
    if (sys.bt_on && access(P(BT_READY), F_OK) == 0)
        bt_open(NULL, 0);
}

void sys_quit(void)
{
    if (sys.bt_scanning)
        bt_write("scan off", NULL, 0);
    bt_close();
    wpa_close();
    if (nl >= 0) close(nl);
    if (ino >= 0) close(ino);
}

int sys_pollfds(struct pollfd *pf, int max)
{
    int fds[4] = {ino, nl, wpa_ev, bt}, n = 0;
    for (int i = 0; i < 4 && n < max; i++)
        if (fds[i] >= 0)
            pf[n++] = (struct pollfd){fds[i], POLLIN, 0};
    return n;
}

static void inotify_read(char *msg, size_t n)
{
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    ssize_t len;
    while ((len = read(ino, buf, sizeof buf)) > 0) {
        for (char *p = buf; p < buf + len;) {
            struct inotify_event *e = (struct inotify_event *)p;
            const char *name = e->len ? e->name : "";
            if (e->wd == wd_wifi && !strcmp(name, "sockets")) {
                watch_sockets(msg, n);
            } else if (e->wd == wd_sock && !strcmp(name, "wlan0")) {
                if (e->mask & IN_CREATE) wpa_open(msg, n);
                else wpa_close();
            } else if (e->wd == wd_tmp && !strcmp(name, "bluetooth_ready")) {
                if (e->mask & IN_CREATE) bt_open(msg, n);
                else bt_close();
            } else if (e->wd == wd_udisk && !strcmp(name, "system.json")) {
                load_system_json();
            }
            p += sizeof *e + e->len;
        }
    }
}

int sys_dispatch(const struct pollfd *pf, int n, char *msg, size_t msglen)
{
    int changed = 0;
    if (msg && msglen)
        msg[0] = 0;
    for (int i = 0; i < n; i++) {
        if (!(pf[i].revents & (POLLIN | POLLHUP | POLLERR)))
            continue;
        changed = 1;
        if (pf[i].fd == ino) {
            inotify_read(msg, msglen);
        } else if (pf[i].fd == nl) {
            char b[8192];
            while (recv(nl, b, sizeof b, MSG_DONTWAIT) > 0) {
            }
            if (wpa >= 0) wifi_status();
        } else if (pf[i].fd == wpa_ev) {
            wpa_event(msg, msglen);
        } else if (pf[i].fd == bt) {
            bt_read(msg, msglen);
        }
    }
    return changed;
}
