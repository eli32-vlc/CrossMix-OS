#ifndef NAS_H
#define NAS_H
#include <stddef.h>

/* NAS client: browse a WebDAV (rclone) or SMB (smbclient) server and download
 * files in the background. Servers live in System/etc/sleek_nas.json. */

enum { NAS_WEBDAV, NAS_SMB };

typedef struct {
    int type;
    char name[64], addr[256], user[64], pass[128];
} NasServer;

typedef struct {
    char name[256];
    int dir;
    long long size;
} NasEntry;

typedef struct {
    char id[32], name[256], dest[512];
    long long size, done;
    int state;      /* 0 running, 1 done, 2 failed */
} NasJob;

#define NAS_MAX 16
extern NasServer nas[NAS_MAX];
extern int nas_n;

void nas_load(void);
int nas_save(void);
/* Lists path ("" = top: SMB shares or the WebDAV root). Blocks up to ~15 s.
 * Returns the number of entries (*out is malloc'd) or -1 with msg. */
int nas_list(const NasServer *s, const char *path, NasEntry **out, char *msg, size_t n);
/* Starts a background download of path to dest. */
int nas_download(const NasServer *s, const char *path, long long size, const char *dest, char *msg, size_t n);
int nas_jobs(NasJob *v, int max);
#endif
