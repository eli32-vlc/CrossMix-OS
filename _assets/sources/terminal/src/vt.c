#define _GNU_SOURCE
#include "vt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Apple-inspired dark-mode ANSI 16-color palette (0x00RRGGBB). */
static const uint32_t ANSI16[16] = {
    0x1C1C1E, /* 0  Black */
    0xFF453A, /* 1  Red */
    0x30D158, /* 2  Green */
    0xFFD60A, /* 3  Yellow */
    0x0A84FF, /* 4  Blue */
    0xBF5AF2, /* 5  Magenta */
    0x64D2FF, /* 6  Cyan */
    0xE5E5EA, /* 7  White */
    0x636366, /* 8  Bright Black */
    0xFF6961, /* 9  Bright Red */
    0x4CD964, /* 10 Bright Green */
    0xFFE066, /* 11 Bright Yellow */
    0x409CFF, /* 12 Bright Blue */
    0xDA8FFF, /* 13 Bright Magenta */
    0x80DEFF, /* 14 Bright Cyan */
    0xFFFFFF, /* 15 Bright White */
};

static uint32_t color_256(int idx)
{
    if (idx < 0) idx = 0;
    if (idx < 16) return ANSI16[idx];
    if (idx < 232) {
        int c = idx - 16;
        int b = c % 6; c /= 6;
        int g = c % 6; c /= 6;
        int r = c % 6;
        uint32_t rv = r ? (uint32_t)(55 + r * 40) : 0;
        uint32_t gv = g ? (uint32_t)(55 + g * 40) : 0;
        uint32_t bv = b ? (uint32_t)(55 + b * 40) : 0;
        return (rv << 16) | (gv << 8) | bv;
    }
    if (idx < 256) {
        uint32_t v = (uint32_t)(8 + (idx - 232) * 10);
        return (v << 16) | (v << 8) | v;
    }
    return VT_COLOR_DEFAULT;
}

static VtCell blank_cell(const Vt *vt)
{
    VtCell c = { ' ', VT_COLOR_DEFAULT, vt ? vt->bg : VT_COLOR_DEFAULT, 0 };
    return c;
}

static VtCell *row_ptr(Vt *vt, int r)
{
    return vt->grid + (size_t)r * (size_t)vt->cols;
}

static void clear_row(Vt *vt, int r, int c0, int c1)
{
    if (r < 0 || r >= vt->rows) return;
    if (c0 < 0) c0 = 0;
    if (c1 > vt->cols) c1 = vt->cols;
    VtCell b = blank_cell(vt);
    VtCell *p = row_ptr(vt, r);
    for (int c = c0; c < c1; c++)
        p[c] = b;
}

static void hist_push(Vt *vt, const VtCell *row, int cols)
{
    int idx;
    if (vt->hist_len < VT_SCROLLBACK) {
        idx = (vt->hist_head + vt->hist_len) % VT_SCROLLBACK;
        vt->hist_len++;
    } else {
        idx = vt->hist_head;
        vt->hist_head = (vt->hist_head + 1) % VT_SCROLLBACK;
        free(vt->hist[idx].cells);
        vt->hist[idx].cells = NULL;
        if (vt->view_offset > 0 && vt->view_offset < vt->hist_len)
            vt->view_offset++;
    }
    VtCell *copy = malloc(sizeof(VtCell) * (size_t)cols);
    if (copy) {
        memcpy(copy, row, sizeof(VtCell) * (size_t)cols);
        vt->hist[idx].cells = copy;
        vt->hist[idx].len = cols;
    } else {
        vt->hist[idx].cells = NULL;
        vt->hist[idx].len = 0;
    }
}

static void hist_clear(Vt *vt)
{
    for (int i = 0; i < VT_SCROLLBACK; i++) {
        free(vt->hist[i].cells);
        vt->hist[i].cells = NULL;
        vt->hist[i].len = 0;
    }
    vt->hist_head = 0;
    vt->hist_len = 0;
    vt->view_offset = 0;
}

static void scroll_up(Vt *vt, int top, int bot, int n)
{
    if (top < 0) top = 0;
    if (bot >= vt->rows) bot = vt->rows - 1;
    if (top > bot || n <= 0) return;
    if (n > bot - top + 1) n = bot - top + 1;

    if (!vt->in_alt && top == 0 && bot == vt->rows - 1) {
        for (int i = 0; i < n; i++)
            hist_push(vt, row_ptr(vt, i), vt->cols);
    }

    int move_rows = (bot - top + 1) - n;
    if (move_rows > 0) {
        memmove(row_ptr(vt, top), row_ptr(vt, top + n),
                sizeof(VtCell) * (size_t)vt->cols * (size_t)move_rows);
    }
    for (int r = bot - n + 1; r <= bot; r++)
        clear_row(vt, r, 0, vt->cols);
}

static void scroll_down(Vt *vt, int top, int bot, int n)
{
    if (top < 0) top = 0;
    if (bot >= vt->rows) bot = vt->rows - 1;
    if (top > bot || n <= 0) return;
    if (n > bot - top + 1) n = bot - top + 1;

    int move_rows = (bot - top + 1) - n;
    if (move_rows > 0) {
        memmove(row_ptr(vt, top + n), row_ptr(vt, top),
                sizeof(VtCell) * (size_t)vt->cols * (size_t)move_rows);
    }
    for (int r = top; r < top + n; r++)
        clear_row(vt, r, 0, vt->cols);
}

static void vt_reset_state(Vt *vt)
{
    vt->cx = 0;
    vt->cy = 0;
    vt->wrap_pending = 0;
    vt->fg = VT_COLOR_DEFAULT;
    vt->bg = VT_COLOR_DEFAULT;
    vt->attr = 0;
    vt->scroll_top = 0;
    vt->scroll_bot = vt->rows - 1;
    vt->cursor_visible = 1;
    vt->app_cursor_keys = 0;
    vt->autowrap = 1;
    vt->state = 0;
    vt->utf8_rem = 0;
    for (int r = 0; r < vt->rows; r++)
        clear_row(vt, r, 0, vt->cols);
}

void vt_init(Vt *vt, int cols, int rows, VtReplyFn reply_fn, void *reply_ctx)
{
    memset(vt, 0, sizeof *vt);
    vt->cols = cols > 0 ? cols : 80;
    vt->rows = rows > 0 ? rows : 24;
    vt->grid = calloc((size_t)vt->cols * (size_t)vt->rows, sizeof(VtCell));
    vt->alt_grid = calloc((size_t)vt->cols * (size_t)vt->rows, sizeof(VtCell));
    vt->reply_fn = reply_fn;
    vt->reply_ctx = reply_ctx;
    vt_reset_state(vt);
    VtCell b = blank_cell(NULL);
    for (int i = 0; i < vt->cols * vt->rows; i++)
        vt->alt_grid[i] = b;
}

void vt_free(Vt *vt)
{
    hist_clear(vt);
    free(vt->grid);
    free(vt->alt_grid);
    vt->grid = NULL;
    vt->alt_grid = NULL;
}

void vt_resize(Vt *vt, int new_cols, int new_rows)
{
    if (new_cols <= 0 || new_rows <= 0)
        return;
    if (new_cols == vt->cols && new_rows == vt->rows)
        return;

    VtCell *ng = malloc(sizeof(VtCell) * (size_t)new_cols * (size_t)new_rows);
    VtCell *na = malloc(sizeof(VtCell) * (size_t)new_cols * (size_t)new_rows);
    if (!ng || !na) {
        free(ng);
        free(na);
        return;
    }
    VtCell b = blank_cell(NULL);
    for (int i = 0; i < new_cols * new_rows; i++) {
        ng[i] = b;
        na[i] = b;
    }

    /* When shrinking rows on main screen, keep the cursor line visible by
     * pushing top overflow lines into scrollback. */
    int row_shift = 0;
    if (!vt->in_alt && new_rows < vt->rows && vt->cy >= new_rows) {
        row_shift = vt->cy - (new_rows - 1);
        for (int i = 0; i < row_shift && i < vt->rows; i++)
            hist_push(vt, row_ptr(vt, i), vt->cols);
    }

    int copy_cols = new_cols < vt->cols ? new_cols : vt->cols;
    for (int r = 0; r < new_rows; r++) {
        int sr = r + row_shift;
        if (sr >= 0 && sr < vt->rows) {
            memcpy(ng + (size_t)r * (size_t)new_cols,
                   vt->grid + (size_t)sr * (size_t)vt->cols,
                   sizeof(VtCell) * (size_t)copy_cols);
        }
        if (r < vt->rows) {
            memcpy(na + (size_t)r * (size_t)new_cols,
                   vt->alt_grid + (size_t)r * (size_t)vt->cols,
                   sizeof(VtCell) * (size_t)copy_cols);
        }
    }

    free(vt->grid);
    free(vt->alt_grid);
    vt->grid = ng;
    vt->alt_grid = na;
    vt->cols = new_cols;
    vt->rows = new_rows;
    vt->cy -= row_shift;
    if (vt->cy < 0) vt->cy = 0;
    if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
    if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
    vt->wrap_pending = 0;
    vt->scroll_top = 0;
    vt->scroll_bot = vt->rows - 1;
    if (vt->view_offset > vt->hist_len)
        vt->view_offset = vt->hist_len;
}

static void put_newline(Vt *vt)
{
    vt->wrap_pending = 0;
    if (vt->cy == vt->scroll_bot) {
        scroll_up(vt, vt->scroll_top, vt->scroll_bot, 1);
    } else if (vt->cy < vt->rows - 1) {
        vt->cy++;
    }
}

static void put_char(Vt *vt, uint32_t cp)
{
    if (vt->wrap_pending) {
        vt->cx = 0;
        put_newline(vt);
    }
    if (vt->cy >= 0 && vt->cy < vt->rows && vt->cx >= 0 && vt->cx < vt->cols) {
        VtCell *cell = &row_ptr(vt, vt->cy)[vt->cx];
        cell->cp = cp;
        cell->fg = vt->fg;
        cell->bg = vt->bg;
        cell->attr = vt->attr;
    }
    if (vt->cx + 1 < vt->cols) {
        vt->cx++;
    } else if (vt->autowrap) {
        vt->wrap_pending = 1;
    }
}

static void enter_alt(Vt *vt, int save_cursor)
{
    if (vt->in_alt) return;
    if (save_cursor) {
        vt->alt_saved_cx = vt->cx;
        vt->alt_saved_cy = vt->cy;
    }
    VtCell *tmp = vt->grid;
    vt->grid = vt->alt_grid;
    vt->alt_grid = tmp;
    vt->in_alt = 1;
    vt->view_offset = 0;
    for (int r = 0; r < vt->rows; r++)
        clear_row(vt, r, 0, vt->cols);
    vt->cx = 0;
    vt->cy = 0;
    vt->wrap_pending = 0;
    vt->scroll_top = 0;
    vt->scroll_bot = vt->rows - 1;
}

static void leave_alt(Vt *vt, int restore_cursor)
{
    if (!vt->in_alt) return;
    VtCell *tmp = vt->grid;
    vt->grid = vt->alt_grid;
    vt->alt_grid = tmp;
    vt->in_alt = 0;
    if (restore_cursor) {
        vt->cx = vt->alt_saved_cx;
        vt->cy = vt->alt_saved_cy;
        if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
        if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
    }
    vt->wrap_pending = 0;
    vt->scroll_top = 0;
    vt->scroll_bot = vt->rows - 1;
}

static int csi_param(const Vt *vt, int idx, int def)
{
    if (idx < vt->csi_nparams && vt->csi_params[idx] > 0)
        return vt->csi_params[idx];
    return def;
}

static int csi_param0(const Vt *vt, int idx, int def)
{
    if (idx < vt->csi_nparams)
        return vt->csi_params[idx];
    return def;
}

static void handle_sgr(Vt *vt)
{
    if (vt->csi_nparams == 0) {
        vt->fg = VT_COLOR_DEFAULT;
        vt->bg = VT_COLOR_DEFAULT;
        vt->attr = 0;
        return;
    }
    for (int i = 0; i < vt->csi_nparams; i++) {
        int p = vt->csi_params[i];
        if (p == 0) {
            vt->fg = VT_COLOR_DEFAULT;
            vt->bg = VT_COLOR_DEFAULT;
            vt->attr = 0;
        } else if (p == 1) {
            vt->attr |= VT_ATTR_BOLD;
        } else if (p == 2) {
            vt->attr |= VT_ATTR_DIM;
        } else if (p == 4) {
            vt->attr |= VT_ATTR_UNDERLINE;
        } else if (p == 7) {
            vt->attr |= VT_ATTR_REVERSE;
        } else if (p == 8) {
            vt->attr |= VT_ATTR_INVISIBLE;
        } else if (p == 22) {
            vt->attr &= (uint8_t)~(VT_ATTR_BOLD | VT_ATTR_DIM);
        } else if (p == 24) {
            vt->attr &= (uint8_t)~VT_ATTR_UNDERLINE;
        } else if (p == 27) {
            vt->attr &= (uint8_t)~VT_ATTR_REVERSE;
        } else if (p == 28) {
            vt->attr &= (uint8_t)~VT_ATTR_INVISIBLE;
        } else if (p >= 30 && p <= 37) {
            vt->fg = ANSI16[p - 30];
        } else if (p == 39) {
            vt->fg = VT_COLOR_DEFAULT;
        } else if (p >= 40 && p <= 47) {
            vt->bg = ANSI16[p - 40];
        } else if (p == 49) {
            vt->bg = VT_COLOR_DEFAULT;
        } else if (p >= 90 && p <= 97) {
            vt->fg = ANSI16[p - 90 + 8];
        } else if (p >= 100 && p <= 107) {
            vt->bg = ANSI16[p - 100 + 8];
        } else if ((p == 38 || p == 48) && i + 1 < vt->csi_nparams) {
            int mode = vt->csi_params[i + 1];
            uint32_t col = VT_COLOR_DEFAULT;
            if (mode == 5 && i + 2 < vt->csi_nparams) {
                col = color_256(vt->csi_params[i + 2]);
                i += 2;
            } else if (mode == 2 && i + 4 < vt->csi_nparams) {
                uint32_t r = (uint32_t)(vt->csi_params[i + 2] & 0xFF);
                uint32_t g = (uint32_t)(vt->csi_params[i + 3] & 0xFF);
                uint32_t b = (uint32_t)(vt->csi_params[i + 4] & 0xFF);
                col = (r << 16) | (g << 8) | b;
                i += 4;
            }
            if (p == 38) vt->fg = col;
            else vt->bg = col;
        }
    }
}

static void handle_csi(Vt *vt, char cmd)
{
    if (vt->csi_priv == '?') {
        int set = (cmd == 'h');
        if (cmd != 'h' && cmd != 'l')
            return;
        for (int i = 0; i < vt->csi_nparams; i++) {
            int m = vt->csi_params[i];
            if (m == 1) vt->app_cursor_keys = set;
            else if (m == 7) vt->autowrap = set;
            else if (m == 25) vt->cursor_visible = set;
            else if (m == 47 || m == 1047) {
                if (set) enter_alt(vt, 0);
                else leave_alt(vt, 0);
            } else if (m == 1049) {
                if (set) enter_alt(vt, 1);
                else leave_alt(vt, 1);
            }
        }
        return;
    }

    int n, r, c;
    switch (cmd) {
    case 'A': /* CUU */
        n = csi_param(vt, 0, 1);
        vt->cy -= n;
        if (vt->cy < vt->scroll_top) vt->cy = vt->scroll_top;
        vt->wrap_pending = 0;
        break;
    case 'B': /* CUD */
        n = csi_param(vt, 0, 1);
        vt->cy += n;
        if (vt->cy > vt->scroll_bot) vt->cy = vt->scroll_bot;
        vt->wrap_pending = 0;
        break;
    case 'C': /* CUF */
        n = csi_param(vt, 0, 1);
        vt->cx += n;
        if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
        vt->wrap_pending = 0;
        break;
    case 'D': /* CUB */
        n = csi_param(vt, 0, 1);
        vt->cx -= n;
        if (vt->cx < 0) vt->cx = 0;
        vt->wrap_pending = 0;
        break;
    case 'E': /* CNL */
        n = csi_param(vt, 0, 1);
        vt->cy += n;
        if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
        vt->cx = 0;
        vt->wrap_pending = 0;
        break;
    case 'F': /* CPL */
        n = csi_param(vt, 0, 1);
        vt->cy -= n;
        if (vt->cy < 0) vt->cy = 0;
        vt->cx = 0;
        vt->wrap_pending = 0;
        break;
    case 'G': /* CHA */
        c = csi_param(vt, 0, 1) - 1;
        if (c < 0) c = 0;
        if (c >= vt->cols) c = vt->cols - 1;
        vt->cx = c;
        vt->wrap_pending = 0;
        break;
    case 'H':
    case 'f': /* CUP */
        r = csi_param(vt, 0, 1) - 1;
        c = csi_param(vt, 1, 1) - 1;
        if (r < 0) r = 0;
        if (r >= vt->rows) r = vt->rows - 1;
        if (c < 0) c = 0;
        if (c >= vt->cols) c = vt->cols - 1;
        vt->cy = r;
        vt->cx = c;
        vt->wrap_pending = 0;
        break;
    case 'd': /* VPA */
        r = csi_param(vt, 0, 1) - 1;
        if (r < 0) r = 0;
        if (r >= vt->rows) r = vt->rows - 1;
        vt->cy = r;
        vt->wrap_pending = 0;
        break;
    case 'J': /* ED */
        n = csi_param0(vt, 0, 0);
        if (n == 0) {
            clear_row(vt, vt->cy, vt->cx, vt->cols);
            for (int row = vt->cy + 1; row < vt->rows; row++)
                clear_row(vt, row, 0, vt->cols);
        } else if (n == 1) {
            for (int row = 0; row < vt->cy; row++)
                clear_row(vt, row, 0, vt->cols);
            clear_row(vt, vt->cy, 0, vt->cx + 1);
        } else if (n == 2) {
            for (int row = 0; row < vt->rows; row++)
                clear_row(vt, row, 0, vt->cols);
        } else if (n == 3) {
            hist_clear(vt);
            for (int row = 0; row < vt->rows; row++)
                clear_row(vt, row, 0, vt->cols);
        }
        break;
    case 'K': /* EL */
        n = csi_param0(vt, 0, 0);
        if (n == 0) clear_row(vt, vt->cy, vt->cx, vt->cols);
        else if (n == 1) clear_row(vt, vt->cy, 0, vt->cx + 1);
        else if (n == 2) clear_row(vt, vt->cy, 0, vt->cols);
        break;
    case 'X': /* ECH */
        n = csi_param(vt, 0, 1);
        clear_row(vt, vt->cy, vt->cx, vt->cx + n);
        break;
    case 'L': /* IL */
        n = csi_param(vt, 0, 1);
        if (vt->cy >= vt->scroll_top && vt->cy <= vt->scroll_bot)
            scroll_down(vt, vt->cy, vt->scroll_bot, n);
        break;
    case 'M': /* DL */
        n = csi_param(vt, 0, 1);
        if (vt->cy >= vt->scroll_top && vt->cy <= vt->scroll_bot)
            scroll_up(vt, vt->cy, vt->scroll_bot, n);
        break;
    case '@': /* ICH */
        n = csi_param(vt, 0, 1);
        if (vt->cx + n < vt->cols) {
            VtCell *row = row_ptr(vt, vt->cy);
            memmove(row + vt->cx + n, row + vt->cx,
                    sizeof(VtCell) * (size_t)(vt->cols - vt->cx - n));
        }
        clear_row(vt, vt->cy, vt->cx, vt->cx + n);
        break;
    case 'P': /* DCH */
        n = csi_param(vt, 0, 1);
        if (vt->cx + n < vt->cols) {
            VtCell *row = row_ptr(vt, vt->cy);
            memmove(row + vt->cx, row + vt->cx + n,
                    sizeof(VtCell) * (size_t)(vt->cols - vt->cx - n));
            clear_row(vt, vt->cy, vt->cols - n, vt->cols);
        } else {
            clear_row(vt, vt->cy, vt->cx, vt->cols);
        }
        break;
    case 'S': /* SU */
        scroll_up(vt, vt->scroll_top, vt->scroll_bot, csi_param(vt, 0, 1));
        break;
    case 'T': /* SD */
        scroll_down(vt, vt->scroll_top, vt->scroll_bot, csi_param(vt, 0, 1));
        break;
    case 'r': /* DECSTBM */
        r = csi_param(vt, 0, 1) - 1;
        c = csi_param(vt, 1, vt->rows) - 1;
        if (r < 0) r = 0;
        if (c >= vt->rows) c = vt->rows - 1;
        if (r < c) {
            vt->scroll_top = r;
            vt->scroll_bot = c;
            vt->cx = 0;
            vt->cy = 0;
            vt->wrap_pending = 0;
        }
        break;
    case 'm':
        handle_sgr(vt);
        break;
    case 's':
        vt->saved_cx = vt->cx;
        vt->saved_cy = vt->cy;
        vt->saved_fg = vt->fg;
        vt->saved_bg = vt->bg;
        vt->saved_attr = vt->attr;
        break;
    case 'u':
        vt->cx = vt->saved_cx;
        vt->cy = vt->saved_cy;
        vt->fg = vt->saved_fg;
        vt->bg = vt->saved_bg;
        vt->attr = vt->saved_attr;
        if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
        if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
        vt->wrap_pending = 0;
        break;
    case 'n':
        if (csi_param0(vt, 0, 0) == 6 && vt->reply_fn) {
            char resp[32];
            int len = snprintf(resp, sizeof resp, "\x1b[%d;%dR", vt->cy + 1, vt->cx + 1);
            if (len > 0)
                vt->reply_fn(resp, (size_t)len, vt->reply_ctx);
        }
        break;
    default:
        break;
    }
}

static void handle_osc(Vt *vt)
{
    vt->osc_buf[vt->osc_len] = 0;
    char *semi = strchr(vt->osc_buf, ';');
    if (!semi) return;
    int code = atoi(vt->osc_buf);
    if (code == 0 || code == 2) {
        snprintf(vt->title, sizeof vt->title, "%s", semi + 1);
    }
}

enum { ST_GROUND, ST_ESC, ST_CSI, ST_OSC, ST_OSC_ESC, ST_CHARSET };

void vt_feed(Vt *vt, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        uint8_t ch = (uint8_t)data[i];

        /* C0 controls interrupt anywhere except inside OSC (where BEL/ESC terminate). */
        if (vt->state == ST_OSC) {
            if (ch == 0x07) {
                handle_osc(vt);
                vt->state = ST_GROUND;
            } else if (ch == 0x1b) {
                vt->state = ST_OSC_ESC;
            } else if (vt->osc_len + 1 < (int)sizeof vt->osc_buf) {
                vt->osc_buf[vt->osc_len++] = (char)ch;
            }
            continue;
        }
        if (vt->state == ST_OSC_ESC) {
            if (ch == '\\') {
                handle_osc(vt);
                vt->state = ST_GROUND;
                continue;
            }
            vt->state = ST_ESC;
        }

        if (vt->state == ST_CHARSET) {
            vt->state = ST_GROUND;
            continue;
        }

        if (vt->state == ST_ESC) {
            if (ch == '[') {
                vt->state = ST_CSI;
                vt->csi_priv = 0;
                vt->csi_nparams = 0;
                vt->csi_has_digit = 0;
                memset(vt->csi_params, 0, sizeof vt->csi_params);
            } else if (ch == ']') {
                vt->state = ST_OSC;
                vt->osc_len = 0;
            } else if (ch == '(' || ch == ')' || ch == '*' || ch == '+') {
                vt->state = ST_CHARSET;
            } else if (ch == '7') {
                vt->saved_cx = vt->cx;
                vt->saved_cy = vt->cy;
                vt->saved_fg = vt->fg;
                vt->saved_bg = vt->bg;
                vt->saved_attr = vt->attr;
                vt->state = ST_GROUND;
            } else if (ch == '8') {
                vt->cx = vt->saved_cx;
                vt->cy = vt->saved_cy;
                vt->fg = vt->saved_fg;
                vt->bg = vt->saved_bg;
                vt->attr = vt->saved_attr;
                if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
                if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
                vt->wrap_pending = 0;
                vt->state = ST_GROUND;
            } else if (ch == 'D') {
                put_newline(vt);
                vt->state = ST_GROUND;
            } else if (ch == 'E') {
                vt->cx = 0;
                put_newline(vt);
                vt->state = ST_GROUND;
            } else if (ch == 'M') {
                vt->wrap_pending = 0;
                if (vt->cy == vt->scroll_top)
                    scroll_down(vt, vt->scroll_top, vt->scroll_bot, 1);
                else if (vt->cy > 0)
                    vt->cy--;
                vt->state = ST_GROUND;
            } else if (ch == 'c') {
                vt_reset_state(vt);
            } else {
                vt->state = ST_GROUND;
            }
            continue;
        }

        if (vt->state == ST_CSI) {
            if (ch >= '0' && ch <= '9') {
                if (vt->csi_nparams == 0)
                    vt->csi_nparams = 1;
                int idx = vt->csi_nparams - 1;
                if (idx < 16)
                    vt->csi_params[idx] = vt->csi_params[idx] * 10 + (ch - '0');
                vt->csi_has_digit = 1;
            } else if (ch == ';') {
                if (vt->csi_nparams == 0)
                    vt->csi_nparams = 1;
                if (vt->csi_nparams < 16)
                    vt->csi_nparams++;
                vt->csi_has_digit = 0;
            } else if (ch == '?' || ch == '>' || ch == '!') {
                vt->csi_priv = ch;
            } else if (ch >= 0x40 && ch <= 0x7E) {
                handle_csi(vt, (char)ch);
                vt->state = ST_GROUND;
            } else if (ch == 0x1b) {
                vt->state = ST_ESC;
            }
            continue;
        }

        /* ST_GROUND */
        if (ch == 0x1b) {
            vt->utf8_rem = 0;
            vt->state = ST_ESC;
            continue;
        }
        if (ch < 0x20 || ch == 0x7F) {
            vt->utf8_rem = 0;
            if (ch == '\r') {
                vt->cx = 0;
                vt->wrap_pending = 0;
            } else if (ch == '\n' || ch == '\v' || ch == '\f') {
                put_newline(vt);
            } else if (ch == '\b') {
                vt->wrap_pending = 0;
                if (vt->cx > 0) vt->cx--;
            } else if (ch == '\t') {
                vt->wrap_pending = 0;
                int next = (vt->cx + 8) & ~7;
                vt->cx = next < vt->cols ? next : vt->cols - 1;
            }
            continue;
        }

        /* UTF-8 decoding */
        if (vt->utf8_rem > 0) {
            if ((ch & 0xC0) == 0x80) {
                vt->utf8_cp = (vt->utf8_cp << 6) | (ch & 0x3F);
                vt->utf8_rem--;
                if (vt->utf8_rem == 0)
                    put_char(vt, vt->utf8_cp);
                continue;
            } else {
                vt->utf8_rem = 0;
            }
        }

        if (ch < 0x80) {
            put_char(vt, ch);
        } else if ((ch & 0xE0) == 0xC0) {
            vt->utf8_cp = ch & 0x1F;
            vt->utf8_rem = 1;
        } else if ((ch & 0xF0) == 0xE0) {
            vt->utf8_cp = ch & 0x0F;
            vt->utf8_rem = 2;
        } else if ((ch & 0xF8) == 0xF0) {
            vt->utf8_cp = ch & 0x07;
            vt->utf8_rem = 3;
        }
    }
}

void vt_scroll_view(Vt *vt, int delta)
{
    if (vt->in_alt) {
        vt->view_offset = 0;
        return;
    }
    vt->view_offset += delta;
    if (vt->view_offset < 0) vt->view_offset = 0;
    if (vt->view_offset > vt->hist_len) vt->view_offset = vt->hist_len;
}

void vt_scroll_bottom(Vt *vt)
{
    vt->view_offset = 0;
}

const VtCell *vt_view_cell(const Vt *vt, int row, int col)
{
    static const VtCell empty = { ' ', VT_COLOR_DEFAULT, VT_COLOR_DEFAULT, 0 };
    if (row < 0 || row >= vt->rows || col < 0 || col >= vt->cols)
        return &empty;
    if (vt->in_alt || vt->view_offset == 0)
        return &vt->grid[(size_t)row * (size_t)vt->cols + (size_t)col];

    int offset = vt->view_offset;
    if (offset > vt->hist_len) offset = vt->hist_len;
    if (row < offset) {
        int h_from_end = offset - row; /* 1 = most recent history line */
        int h_idx = (vt->hist_head + vt->hist_len - h_from_end) % VT_SCROLLBACK;
        const VtHistLine *hl = &vt->hist[h_idx];
        if (hl->cells && col < hl->len)
            return &hl->cells[col];
        return &empty;
    }
    int grid_row = row - offset;
    return &vt->grid[(size_t)grid_row * (size_t)vt->cols + (size_t)col];
}
