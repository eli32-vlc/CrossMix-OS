#define _GNU_SOURCE
#include "osk.h"

#include <math.h>
#include <string.h>

#define W 1280
#define H 720
#define HINT_BAR_H 52

#define OSK_COLS 12
#define OSK_ROWS 5
#define KEY_W    95
#define KEY_H    48
#define KEY_GAP  6
#define SHEET_PAD_X 17
#define SHEET_PAD_Y 14
#define SHEET_MARGIN_X 20
#define SHEET_W (W - 2 * SHEET_MARGIN_X)
#define SHEET_H (OSK_ROWS * KEY_H + (OSK_ROWS - 1) * KEY_GAP + 2 * SHEET_PAD_Y)
#define SHEET_OPEN_Y (H - HINT_BAR_H - SHEET_H - 4)

static const Col C_SHEET     = {20, 20, 22, 248};
static const Col C_BORDER    = {58, 58, 60, 140};
static const Col C_KEY       = {32, 32, 34, 255};
static const Col C_KEY_MOD   = {46, 46, 49, 255};
static const Col C_PILL      = {242, 242, 247, 255};
static const Col C_PILL_TEXT = {0, 0, 0, 255};
static const Col C_LABEL     = {255, 255, 255, 255};
static const Col C_ACCENT    = {10, 132, 255, 255};

typedef enum {
    KT_CHAR,
    KT_ESC,
    KT_TAB,
    KT_CTRL,
    KT_SHIFT,
    KT_LAYER,
    KT_BKSP,
    KT_ENTER,
    KT_SPACE,
    KT_CTRL_C,
    KT_UP,
    KT_DOWN,
    KT_LEFT,
    KT_RIGHT
} KeyType;

typedef struct {
    KeyType type;
    int row, col, span;
    char ch[OSK_LAYER_COUNT];
    const char *label[OSK_LAYER_COUNT];
} OskKey;

static OskKey keys[64];
static int nkeys;

static void add_key(KeyType type, int row, int col, int span,
                    char c0, char c1, char c2,
                    const char *l0, const char *l1, const char *l2)
{
    if (nkeys >= 64) return;
    OskKey *k = &keys[nkeys++];
    k->type = type;
    k->row = row;
    k->col = col;
    k->span = span;
    k->ch[0] = c0; k->ch[1] = c1; k->ch[2] = c2;
    k->label[0] = l0; k->label[1] = l1; k->label[2] = l2;
}

static char char_labels[64][OSK_LAYER_COUNT][2];

static void add_char_key(int row, int col, char c0, char c1, char c2)
{
    int idx = nkeys;
    char_labels[idx][0][0] = c0; char_labels[idx][0][1] = 0;
    char_labels[idx][1][0] = c1; char_labels[idx][1][1] = 0;
    char_labels[idx][2][0] = c2; char_labels[idx][2][1] = 0;
    add_key(KT_CHAR, row, col, 1, c0, c1, c2,
            char_labels[idx][0], char_labels[idx][1], char_labels[idx][2]);
}

static void build_keys(void)
{
    if (nkeys > 0) return;

    /* Row 0: Esc | 1..0 | Bksp */
    add_key(KT_ESC, 0, 0, 1, 0, 0, 0, "Esc", "Esc", "Esc");
    static const char r0_lo[] = "1234567890";
    static const char r0_hi[] = "!@#$%^&*()";
    static const char r0_sy[] = "`~-_=+[]{}";
    for (int i = 0; i < 10; i++)
        add_char_key(0, 1 + i, r0_lo[i], r0_hi[i], r0_sy[i]);
    add_key(KT_BKSP, 0, 11, 1, 0, 0, 0, "", "", "");

    /* Row 1: Tab | qwertyuiop | / */
    add_key(KT_TAB, 1, 0, 1, 0, 0, 0, "Tab", "Tab", "Tab");
    static const char r1_lo[] = "qwertyuiop";
    static const char r1_hi[] = "QWERTYUIOP";
    static const char r1_sy[] = "\\|;:'\",.<>";
    for (int i = 0; i < 10; i++)
        add_char_key(1, 1 + i, r1_lo[i], r1_hi[i], r1_sy[i]);
    add_char_key(1, 11, '/', '|', '/');

    /* Row 2: Ctrl | asdfghjkl | - | Enter */
    add_key(KT_CTRL, 2, 0, 1, 0, 0, 0, "Ctrl", "Ctrl", "Ctrl");
    static const char r2_lo[] = "asdfghjkl";
    static const char r2_hi[] = "ASDFGHJKL";
    static const char r2_sy[] = "?!@#$%^&*";
    for (int i = 0; i < 9; i++)
        add_char_key(2, 1 + i, r2_lo[i], r2_hi[i], r2_sy[i]);
    add_char_key(2, 10, '-', '_', '~');
    add_key(KT_ENTER, 2, 11, 1, 0, 0, 0, "", "", "");

    /* Row 3: Shift | zxcvbnm | . | : | Up | ~ */
    add_key(KT_SHIFT, 3, 0, 1, 0, 0, 0, "", "", "");
    static const char r3_lo[] = "zxcvbnm";
    static const char r3_hi[] = "ZXCVBNM";
    static const char r3_sy[] = "()[]{}=+";
    for (int i = 0; i < 7; i++)
        add_char_key(3, 1 + i, r3_lo[i], r3_hi[i], r3_sy[i]);
    add_char_key(3, 8, '.', ';', '+');
    add_char_key(3, 9, ':', '"', '-');
    add_key(KT_UP, 3, 10, 1, 0, 0, 0, "\xE2\x86\x91", "\xE2\x86\x91", "\xE2\x86\x91");
    add_char_key(3, 11, '~', '\'', '_');

    /* Row 4: #+= (2) | ^C (1) | Space (5) | | (1) | Left | Down | Right */
    add_key(KT_LAYER, 4, 0, 2, 0, 0, 0, "#+=", "#+=", "abc");
    add_key(KT_CTRL_C, 4, 2, 1, 0, 0, 0, "^C", "^C", "^C");
    add_key(KT_SPACE, 4, 3, 5, ' ', ' ', ' ', "", "", "");
    add_char_key(4, 8, '|', '\\', '=');
    add_key(KT_LEFT,  4, 9,  1, 0, 0, 0, "\xE2\x86\x90", "\xE2\x86\x90", "\xE2\x86\x90");
    add_key(KT_DOWN,  4, 10, 1, 0, 0, 0, "\xE2\x86\x93", "\xE2\x86\x93", "\xE2\x86\x93");
    add_key(KT_RIGHT, 4, 11, 1, 0, 0, 0, "\xE2\x86\x92", "\xE2\x86\x92", "\xE2\x86\x92");
}

static void place_pill(Osk *o, int snap)
{
    const OskKey *k = &keys[o->key];
    spring_set(&o->kx, (float)k->col);
    spring_set(&o->ky, (float)k->row);
    spring_set(&o->kw, (float)k->span);
    if (snap) {
        spring_snap(&o->kx, o->kx.target);
        spring_snap(&o->ky, o->ky.target);
        spring_snap(&o->kw, o->kw.target);
    }
}

static int key_at(int row, int col)
{
    for (int i = 0; i < nkeys; i++)
        if (keys[i].row == row && col >= keys[i].col && col < keys[i].col + keys[i].span)
            return i;
    return -1;
}

void osk_init(Osk *o)
{
    build_keys();
    memset(o, 0, sizeof *o);
    /* Start focus near the center ('g' on row 2, col 5). */
    int def = key_at(2, 5);
    o->key = def >= 0 ? def : 0;
    o->col_hint = keys[o->key].col;
    spring_snap(&o->slide, 0);
    place_pill(o, 1);
}

void osk_set_open(Osk *o, int open)
{
    o->open = open ? 1 : 0;
    spring_set(&o->slide, (float)o->open);
}

void osk_toggle(Osk *o)
{
    osk_set_open(o, !o->open);
}

void osk_cycle_layer(Osk *o)
{
    o->layer = (OskLayer)((o->layer + 1) % OSK_LAYER_COUNT);
}

void osk_toggle_ctrl(Osk *o)
{
    o->ctrl_armed = !o->ctrl_armed;
}

int osk_step(Osk *o, float dt)
{
    int moved = osk_moving(o);
    spring_step(&o->slide, dt, SPRING_MOVE);
    spring_step(&o->kx, dt, SPRING_MOVE);
    spring_step(&o->ky, dt, SPRING_MOVE);
    spring_step(&o->kw, dt, SPRING_MOVE);
    return moved || osk_moving(o);
}

int osk_moving(const Osk *o)
{
    return spring_moving(&o->slide) || spring_moving(&o->kx) ||
           spring_moving(&o->ky) || spring_moving(&o->kw);
}

static void emit_str(OskEmit *e, const char *s, int len)
{
    if (len > (int)sizeof e->bytes) len = (int)sizeof e->bytes;
    memcpy(e->bytes, s, (size_t)len);
    e->len = len;
}

static void emit_char(Osk *o, char ch, OskEmit *e)
{
    if (o->ctrl_armed) {
        char ctrl = 0;
        if (ch >= 'a' && ch <= 'z') ctrl = (char)(ch - 'a' + 1);
        else if (ch >= 'A' && ch <= 'Z') ctrl = (char)(ch - 'A' + 1);
        else if (ch == '[') ctrl = 0x1b;
        else if (ch == '\\') ctrl = 0x1c;
        else if (ch == ']') ctrl = 0x1d;
        else if (ch == '^' || ch == '6') ctrl = 0x1e;
        else if (ch == '_' || ch == '-') ctrl = 0x1f;
        else if (ch == ' ') ctrl = 0x00;
        else ctrl = ch;
        o->ctrl_armed = 0;
        emit_str(e, &ctrl, 1);
        return;
    }
    emit_str(e, &ch, 1);
}

static void press_key(Osk *o, const OskKey *k, int app_cursor_keys, OskEmit *e)
{
    char pfx = app_cursor_keys ? 'O' : '[';
    char seq[3] = { 0x1b, pfx, 0 };
    switch (k->type) {
    case KT_CHAR:
        emit_char(o, k->ch[o->layer], e);
        break;
    case KT_SPACE:
        emit_char(o, ' ', e);
        break;
    case KT_ESC:
        o->ctrl_armed = 0;
        emit_str(e, "\x1b", 1);
        break;
    case KT_TAB:
        emit_str(e, "\t", 1);
        break;
    case KT_CTRL:
        o->ctrl_armed = !o->ctrl_armed;
        break;
    case KT_SHIFT:
        o->layer = (o->layer == OSK_LAYER_UPPER) ? OSK_LAYER_LOWER : OSK_LAYER_UPPER;
        break;
    case KT_LAYER:
        o->layer = (o->layer == OSK_LAYER_SYM) ? OSK_LAYER_LOWER : OSK_LAYER_SYM;
        break;
    case KT_BKSP:
        emit_str(e, "\x7f", 1);
        break;
    case KT_ENTER:
        o->ctrl_armed = 0;
        emit_str(e, "\r", 1);
        break;
    case KT_CTRL_C:
        o->ctrl_armed = 0;
        emit_str(e, "\x03", 1);
        break;
    case KT_UP:    seq[2] = 'A'; emit_str(e, seq, 3); break;
    case KT_DOWN:  seq[2] = 'B'; emit_str(e, seq, 3); break;
    case KT_RIGHT: seq[2] = 'C'; emit_str(e, seq, 3); break;
    case KT_LEFT:  seq[2] = 'D'; emit_str(e, seq, 3); break;
    }
}

static void move_focus(Osk *o, int dx, int dy)
{
    const OskKey *k = &keys[o->key];
    int row = k->row;
    int col = k->col;
    if (dx < 0) {
        col = k->col - 1;
        if (col < 0) col = OSK_COLS - 1;
        o->col_hint = col;
    } else if (dx > 0) {
        col = k->col + k->span;
        if (col >= OSK_COLS) col = 0;
        o->col_hint = col;
    }
    if (dy != 0) {
        row = (row + dy + OSK_ROWS) % OSK_ROWS;
        col = o->col_hint;
    }
    int idx = key_at(row, col);
    if (idx >= 0) {
        o->key = idx;
        place_pill(o, 0);
    }
}

int osk_handle(Osk *o, Button b, int app_cursor_keys, OskEmit *emit)
{
    memset(emit, 0, sizeof *emit);
    if (!o->open)
        return 0;

    switch (b) {
    case PAD_LEFT:  move_focus(o, -1, 0); return 1;
    case PAD_RIGHT: move_focus(o,  1, 0); return 1;
    case PAD_UP:    move_focus(o,  0, -1); return 1;
    case PAD_DOWN:  move_focus(o,  0,  1); return 1;
    case PAD_A:
        press_key(o, &keys[o->key], app_cursor_keys, emit);
        return 1;
    case PAD_X:
        emit_str(emit, "\x7f", 1);
        return 1;
    case PAD_Y:
        osk_cycle_layer(o);
        return 1;
    case PAD_L:
        osk_toggle_ctrl(o);
        return 1;
    case PAD_R:
        emit_str(emit, "\t", 1);
        return 1;
    case PAD_START:
        o->ctrl_armed = 0;
        emit_str(emit, "\r", 1);
        return 1;
    case PAD_B:
    case PAD_SELECT:
        osk_set_open(o, 0);
        emit->close_osk = 1;
        return 1;
    default:
        return 0;
    }
}

float osk_top_y(const Osk *o)
{
    float s = o->slide.x;
    if (s < 0) s = 0;
    if (s > 1) s = 1;
    return (float)H - (float)(H - SHEET_OPEN_Y) * s;
}

int osk_open_height(void)
{
    return SHEET_H + 10;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void osk_draw(const Osk *o)
{
    if (o->slide.x <= 0.005f)
        return;

    float alpha = clampf(o->slide.x * 1.25f, 0, 1);
    float sy = osk_top_y(o);

    /* Subtle top border + flat dark sheet */
    fill_rrect(SHEET_MARGIN_X - 1, sy - 1, SHEET_W + 2, SHEET_H + 2, 17, col_alpha(C_BORDER, alpha));
    fill_rrect(SHEET_MARGIN_X, sy, SHEET_W, SHEET_H, 16, col_alpha(C_SHEET, alpha));

    float kx0 = SHEET_MARGIN_X + SHEET_PAD_X;
    float ky0 = sy + SHEET_PAD_Y;

    /* Pass 1: key tiles */
    for (int i = 0; i < nkeys; i++) {
        const OskKey *k = &keys[i];
        float x = kx0 + k->col * (KEY_W + KEY_GAP);
        float y = ky0 + k->row * (KEY_H + KEY_GAP);
        float w = k->span * (KEY_W + KEY_GAP) - KEY_GAP;
        Col bg = (k->type == KT_CHAR || k->type == KT_SPACE) ? C_KEY : C_KEY_MOD;
        if ((k->type == KT_CTRL && o->ctrl_armed) ||
            (k->type == KT_SHIFT && o->layer == OSK_LAYER_UPPER) ||
            (k->type == KT_LAYER && o->layer == OSK_LAYER_SYM)) {
            bg = C_ACCENT;
        }
        fill_rrect(x, y, w, KEY_H, 10, col_alpha(bg, alpha));
    }

    /* Pass 2: spring-gliding focus pill */
    float hx = kx0 + o->kx.x * (KEY_W + KEY_GAP);
    float hy = ky0 + o->ky.x * (KEY_H + KEY_GAP);
    float hw = o->kw.x * (KEY_W + KEY_GAP) - KEY_GAP;
    fill_rrect(hx - 2, hy - 2, hw + 4, KEY_H + 4, 12, col_alpha(C_PILL, alpha));

    /* Pass 3: labels and Lucide icons (invert to dark as the pill passes under) */
    for (int i = 0; i < nkeys; i++) {
        const OskKey *k = &keys[i];
        float x = kx0 + k->col * (KEY_W + KEY_GAP);
        float y = ky0 + k->row * (KEY_H + KEY_GAP);
        float w = k->span * (KEY_W + KEY_GAP) - KEY_GAP;

        float over = clampf(1.0f - fabsf(x - hx) / (KEY_W + KEY_GAP), 0, 1) *
                     clampf(1.0f - fabsf(y - hy) / (KEY_H + KEY_GAP), 0, 1);
        Col fg = col_alpha(col_mix(C_LABEL, C_PILL_TEXT, over), alpha);

        if (k->type == KT_BKSP) {
            draw_icon(ICON_DELETE, x + (w - ICON_SM) / 2.0f, y + (KEY_H - ICON_SM) / 2.0f, fg);
        } else if (k->type == KT_SHIFT) {
            draw_icon(ICON_SHIFT, x + (w - ICON_SM) / 2.0f, y + (KEY_H - ICON_SM) / 2.0f, fg);
        } else if (k->type == KT_ENTER) {
            draw_icon(ICON_ENTER, x + (w - ICON_SM) / 2.0f, y + (KEY_H - ICON_SM) / 2.0f, fg);
        } else if (k->type == KT_SPACE) {
            draw_icon(ICON_SPACE, x + (w - ICON_SM) / 2.0f, y + (KEY_H - ICON_SM) / 2.0f, fg);
        } else {
            const char *lbl = k->label[o->layer];
            int fnt = (k->type == KT_CHAR) ? F_KEY : F_SMALL;
            draw_text(fnt, lbl, x + w / 2.0f, y + (KEY_H - font_height(fnt)) / 2.0f, fg, ALIGN_CENTER, 0);
        }
    }
}
