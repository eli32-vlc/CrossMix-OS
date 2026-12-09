#ifndef SYSSET_H
#define SYSSET_H
#include <poll.h>
#include <stddef.h>

/* Native Wi-Fi, Bluetooth and display settings, driven through the same
 * backends the stock MainUI uses:
 *  - hardwareservice: /tmp/system/{wifi,bluetooth}_turn_{on,off} and
 *    /tmp/system/set_brightness; it applies them and saves system.json.
 *  - wpa_supplicant control socket /etc/wifi/sockets/wlan0 (what MainUI drives
 *    through wpa_cli), with ATTACH for events.
 *  - trimui_btmanager FIFOs /tmp/bluetooth_request and /tmp/bluetooth_result.
 *  - /sys/devices/virtual/disp/disp/attr/enhance_* plus the colour* keys of
 *    /mnt/UDISK/system.json, as MainUI's display page writes them.
 * Nothing here polls: every state change arrives on a file descriptor. */

typedef struct {
    char ssid[64];
    int signal;     /* dBm */
    int secure, saved, id, current;
} WifiNet;

typedef struct {
    char addr[18], name[64], icon[32];
    unsigned cls;
    int paired, connected, audio;
} BtDev;

/* Settings kept in system.json and the shared-memory block keymon and
 * hardwareservice read (libshmvar), plus the CrossMix SSH switch and the
 * RetroArch analog settings. */
enum {
    PREF_VOLUME, PREF_RUMBLE, PREF_KEYTONE, PREF_LED_ON, PREF_LED, PREF_DIMTIME,
    PREF_CLOCK24, PREF_NTP, PREF_HOSTAP, PREF_SSH, PREF_DEADZONE, PREF_SENSITIVITY,
    PREF_HAPTICS,
    PREF_COUNT
};
#define DIM_NEVER (-1)

enum { DISP_BRIGHTNESS, DISP_COLOR_BRIGHTNESS, DISP_CONTRAST, DISP_SATURATION, DISP_COUNT };

typedef struct {
    int wifi_on, wifi_ready, wifi_scanning, wifi_connecting;
    char wifi_state[24], wifi_ssid[64], wifi_ip[20];
    WifiNet nets[64];
    int nnets;

    int bt_on, bt_ready, bt_scanning;
    char bt_busy[18];   /* address being connected or removed */
    BtDev devs[48];
    int ndevs;

    int disp[DISP_COUNT];

    int pref[PREF_COUNT];
    char tz[96], lang[32], theme[300];
} SysState;

extern SysState sys;
extern const int DISP_MIN[DISP_COUNT], DISP_MAX[DISP_COUNT];
extern const int PREF_MIN[PREF_COUNT], PREF_MAX[PREF_COUNT];

void sys_init(void);
void sys_quit(void);
/* Descriptors to wait on; then call sys_dispatch with the poll results. */
int sys_pollfds(struct pollfd *pf, int max);
/* Handles readable descriptors. Returns 1 when sys changed. When something
 * failed, writes a message for the user into msg (empty otherwise). */
int sys_dispatch(const struct pollfd *pf, int n, char *msg, size_t msglen);

/* Actions return 0, or -1 with a message for the user in msg. */
int wifi_set_enabled(int on, char *msg, size_t n);
int wifi_scan(char *msg, size_t n);
int wifi_join(const WifiNet *net, const char *psk, char *msg, size_t n);
int wifi_forget(const WifiNet *net, char *msg, size_t n);
int bt_set_enabled(int on, char *msg, size_t n);
int bt_scan(int on, char *msg, size_t n);
int bt_connect(const BtDev *d, char *msg, size_t n);
int bt_forget(const BtDev *d, char *msg, size_t n);
int disp_set(int which, int value, char *msg, size_t n);
int pref_set(int which, int value, char *msg, size_t n);
int tz_set(const char *zone, char *msg, size_t n);
int lang_set(const char *file, char *msg, size_t n);
/* A system path with LAUNCHER_SYSROOT in front. */
const char *sys_path(const char *path);
/* Model, firmware, CrossMix version, CPU, memory, storage: label/value pairs. */
int sys_about(char (*label)[32], char (*value)[96], int max);
int ssh_set_root_password(char *msg, size_t n);
void ssh_root_password(char *out, size_t n);
void wifi_mac(char *out, size_t n);
int wifi_mac_cloned(char *out, size_t n);
int wifi_mac_set(const char *mac, char *msg, size_t n);
int wifi_mac_restore(char *msg, size_t n);
/* FN switch actions from the Fnkey app's scripts.json; on = runs when FN flips. */
int fn_actions(char (*name)[48], char (*file)[64], int *on, int max);
int fn_set(const char *file, int on, char *msg, size_t n);
/* Hotspot network name and password from hostapd.conf. */
void hostap_info(char *ssid, size_t sn, char *psk, size_t pn);
#endif
