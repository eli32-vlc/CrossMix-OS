#ifndef VT_H
#define VT_H

#include <stddef.h>
#include <stdint.h>

#define VT_COLOR_DEFAULT 0xFF000000u
#define VT_SCROLLBACK    1000

enum {
    VT_ATTR_BOLD      = 1 << 0,
    VT_ATTR_DIM       = 1 << 1,
    VT_ATTR_UNDERLINE = 1 << 2,
    VT_ATTR_REVERSE   = 1 << 3,
    VT_ATTR_INVISIBLE = 1 << 4,
};

typedef struct {
    uint32_t cp;
    uint32_t fg;
    uint32_t bg;
    uint8_t attr;
} VtCell;

typedef struct {
    VtCell *cells;
    int len;
} VtHistLine;

typedef void (*VtReplyFn)(const char *data, size_t len, void *ctx);

typedef struct {
    int cols, rows;
    VtCell *grid;
    VtCell *alt_grid;
    int in_alt;

    /* Scrollback ring buffer */
    VtHistLine hist[VT_SCROLLBACK];
    int hist_head;   /* index of oldest line */
    int hist_len;    /* number of stored lines */
    int view_offset; /* 0 = live bottom, >0 = lines scrolled up */

    /* Cursor & attributes */
    int cx, cy;
    int wrap_pending;
    int saved_cx, saved_cy;
    uint32_t saved_fg, saved_bg;
    uint8_t saved_attr;
    int alt_saved_cx, alt_saved_cy;

    uint32_t fg, bg;
    uint8_t attr;
    int scroll_top, scroll_bot;
    int cursor_visible;
    int app_cursor_keys;
    int autowrap;

    /* Parser state */
    int state;
    int csi_priv;
    int csi_params[16];
    int csi_nparams;
    int csi_has_digit;
    char osc_buf[256];
    int osc_len;
    uint32_t utf8_cp;
    int utf8_rem;

    /* Window title from OSC 0/2 */
    char title[128];

    /* Reply callback (e.g. DSR 6n) */
    VtReplyFn reply_fn;
    void *reply_ctx;
} Vt;

void vt_init(Vt *vt, int cols, int rows, VtReplyFn reply_fn, void *reply_ctx);
void vt_free(Vt *vt);
void vt_resize(Vt *vt, int new_cols, int new_rows);
void vt_feed(Vt *vt, const char *data, size_t len);
void vt_scroll_view(Vt *vt, int delta);
void vt_scroll_bottom(Vt *vt);

/* Returns pointer to the cell at visual row (0..rows-1) and col (0..cols-1),
 * taking view_offset into account. */
const VtCell *vt_view_cell(const Vt *vt, int row, int col);

#endif
