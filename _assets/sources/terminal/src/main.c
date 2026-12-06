#define _GNU_SOURCE
#include "anim.h"
#include "gfx.h"
#include "input.h"
#include "osk.h"
#include "pty.h"
#include "vt.h"

#include <SDL2/SDL.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define W 1280
#define H 720
#define TOP_BAR_H 52
#define HINT_BAR_H 52
#define CARD_MARGIN_X 20
#define CARD_W (W - 2 * CARD_MARGIN_X)
#define CARD_PAD_X 14
#define CARD_PAD_Y 10

static const Col C_BG        = {0, 0, 0, 255};
static const Col C_TERM_BG   = {16, 16, 18, 255};
static const Col C_BORDER    = {44, 44, 46, 255};
static const Col C_CARD_F    = {58, 58, 60, 255};
static const Col C_LABEL     = {255, 255, 255, 255};
static const Col C_FG        = {242, 242, 247, 255};
static const Col C_SECOND    = {235, 235, 245, 153};
static const Col C_ACCENT    = {10, 132, 255, 255};

static volatile sig_atomic_t quit_requested;

static void on_signal(int sig)
{
    (void)sig;
    quit_requested = 1;
}

static Col rgb_col(uint32_t rgb, Uint8 a)
{
    Col c = {
        (Uint8)((rgb >> 16) & 0xFF),
        (Uint8)((rgb >> 8) & 0xFF),
        (Uint8)(rgb & 0xFF),
        a
    };
    return c;
}

static void vt_reply_cb(const char *data, size_t len, void *ctx)
{
    Pty *p = (Pty *)ctx;
    pty_write(p, data, len);
}

static int find_resource_dirs(const char *override_sd,
                              char *ui_dir, size_t ui_sz,
                              char *mono_dir, size_t mono_sz,
                              char *icon_dir, size_t icon_sz)
{
    const char *candidates[6];
    int nc = 0;
    if (override_sd && *override_sd)
        candidates[nc++] = override_sd;
    const char *env_sd = getenv("CROSSMIX_SD");
    if (env_sd && *env_sd)
        candidates[nc++] = env_sd;
    candidates[nc++] = "/mnt/SDCARD";
    candidates[nc++] = ".";
    candidates[nc++] = "../..";
    candidates[nc++] = "../../..";

    for (int i = 0; i < nc; i++) {
        char probe[1100];
        snprintf(probe, sizeof probe, "%s/System/resources/launcher/Inter-Regular.ttf", candidates[i]);
        if (access(probe, R_OK) == 0) {
            snprintf(ui_dir, ui_sz, "%s/System/resources/launcher", candidates[i]);
            snprintf(icon_dir, icon_sz, "%s/System/resources/launcher/icons", candidates[i]);
            snprintf(mono_dir, mono_sz, "%s/Apps/Terminal/resources", candidates[i]);
            snprintf(probe, sizeof probe, "%s/JetBrainsMono-Regular.ttf", mono_dir);
            if (access(probe, R_OK) == 0)
                return 0;
        }
    }
    return -1;
}

static void draw_hint(float *x, const char *btn, const char *label)
{
    float y = H - HINT_BAR_H + (HINT_BAR_H - font_height(F_SMALL)) / 2.0f;
    float lw = (float)text_width(F_SMALL, label);
    *x -= lw;
    draw_text(F_SMALL, label, *x, y, C_SECOND, ALIGN_LEFT, 0);
    float bw = (float)text_width(F_SMALL, btn) + 14.0f;
    if (bw < 28.0f) bw = 28.0f;
    *x -= bw + 8.0f;
    fill_rrect(*x, y + font_height(F_SMALL) / 2.0f - 13.0f, bw, 26.0f, 13.0f, C_CARD_F);
    draw_text(F_SMALL, btn, *x + bw / 2.0f, y, C_LABEL, ALIGN_CENTER, 0);
    *x -= 24.0f;
}

static void draw_badge(float *x, float cy, const char *text, Col bg, Col fg)
{
    float tw = (float)text_width(F_BADGE, text);
    float bw = tw + 16.0f;
    float bh = 24.0f;
    fill_rrect(*x, cy - bh / 2.0f, bw, bh, 12.0f, bg);
    draw_text(F_BADGE, text, *x + bw / 2.0f, cy - font_height(F_BADGE) / 2.0f, fg, ALIGN_CENTER, 0);
    *x += bw + 10.0f;
}

static void draw_top_bar(const Vt *vt, const Osk *osk, const Pty *pty)
{
    float cy = TOP_BAR_H / 2.0f;
    float x = CARD_MARGIN_X + 4.0f;

    draw_icon(ICON_TERMINAL, x, cy - ICON_SM / 2.0f, C_SECOND);
    x += ICON_SM + 10.0f;

    const char *title = vt->title[0] ? vt->title : "Terminal";
    draw_text(F_TITLE, title, x, cy - font_height(F_TITLE) / 2.0f, C_LABEL, ALIGN_LEFT, 520);
    int tw = text_width(F_TITLE, title);
    if (tw > 520) tw = 520;
    x += (float)tw + 16.0f;

    if (osk->ctrl_armed)
        draw_badge(&x, cy, "CTRL", C_ACCENT, C_LABEL);

    if (vt->view_offset > 0) {
        char sb[32];
        snprintf(sb, sizeof sb, "SCROLL -%d", vt->view_offset);
        draw_badge(&x, cy, sb, C_CARD_F, C_LABEL);
    }

    if (pty->exited) {
        char ex[32];
        snprintf(ex, sizeof ex, "EXITED (%d)", pty->exit_code);
        draw_badge(&x, cy, ex, C_CARD_F, C_SECOND);
    }

    /* Right side: battery (on device) + clock, matching launcher */
    float rx = W - CARD_MARGIN_X - 4.0f;
    float ty = cy - font_height(F_SMALL) / 2.0f;
    FILE *f = fopen("/sys/class/power_supply/axp2202-battery/capacity", "r");
    int cap = -1;
    if (f) {
        if (fscanf(f, "%d", &cap) != 1) cap = -1;
        fclose(f);
    }
    if (cap >= 0) {
        char st[16] = "";
        f = fopen("/sys/class/power_supply/axp2202-battery/status", "r");
        if (f) {
            if (!fgets(st, sizeof st, f)) st[0] = 0;
            fclose(f);
        }
        IconId bi = !strncmp(st, "Charging", 8) ? ICON_BATTERY_CHARGING
                  : cap >= 70 ? ICON_BATTERY_FULL
                  : cap >= 30 ? ICON_BATTERY_MEDIUM
                  : ICON_BATTERY_LOW;
        char b[16];
        snprintf(b, sizeof b, "%d%%", cap);
        draw_text(F_SMALL, b, rx, ty, C_SECOND, ALIGN_RIGHT, 0);
        rx -= (float)text_width(F_SMALL, b) + 6.0f + ICON_SM;
        draw_icon(bi, rx, cy - ICON_SM / 2.0f, C_SECOND);
        rx -= 16.0f;
    }

    char clk[16];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(clk, sizeof clk, "%H:%M", &tm);
    draw_text(F_SMALL, clk, rx, ty, C_SECOND, ALIGN_RIGHT, 0);
}

static void draw_terminal_card(SDL_Renderer *R, const Vt *vt, const Osk *osk, Uint32 now)
{
    float card_y = (float)TOP_BAR_H;
    float bottom_limit = (osk->slide.x > 0.005f) ? osk_top_y(osk) - 8.0f : (float)(H - HINT_BAR_H - 4);
    float card_h = bottom_limit - card_y;
    if (card_h < 64.0f) card_h = 64.0f;

    /* 1px border + dark terminal card */
    fill_rrect(CARD_MARGIN_X - 1, card_y - 1, CARD_W + 2, card_h + 2, 15, C_BORDER);
    fill_rrect(CARD_MARGIN_X, card_y, CARD_W, card_h, 14, C_TERM_BG);

    int cw = mono_cell_w();
    int ch = mono_cell_h();
    int gx = CARD_MARGIN_X + CARD_PAD_X;
    int gy = (int)card_y + CARD_PAD_Y;

    SDL_Rect clip = {
        CARD_MARGIN_X + 4,
        (int)card_y + 4,
        CARD_W - 8,
        (int)card_h - 8
    };
    SDL_RenderSetClipRect(R, &clip);

    int vis_rows = ((int)card_h - 2 * CARD_PAD_Y) / ch;
    if (vis_rows > vt->rows) vis_rows = vt->rows;

    for (int r = 0; r < vis_rows; r++) {
        int py = gy + r * ch;
        for (int c = 0; c < vt->cols; c++) {
            const VtCell *cell = vt_view_cell(vt, r, c);
            int px = gx + c * cw;

            Col fg = (cell->fg == VT_COLOR_DEFAULT) ? C_FG : rgb_col(cell->fg, 255);
            Col bg = (cell->bg == VT_COLOR_DEFAULT) ? C_TERM_BG : rgb_col(cell->bg, 255);
            int has_bg = (cell->bg != VT_COLOR_DEFAULT);

            if (cell->attr & VT_ATTR_REVERSE) {
                Col tmp = fg;
                fg = bg;
                bg = tmp;
                has_bg = 1;
            }
            if (cell->attr & VT_ATTR_DIM) {
                fg = col_alpha(fg, 0.58f);
            }

            if (has_bg)
                fill_rect(px, py, cw, ch, bg);

            if (!(cell->attr & VT_ATTR_INVISIBLE) && cell->cp > 0x20)
                draw_glyph(cell->cp, (cell->attr & VT_ATTR_BOLD) != 0, px, py, fg);

            if (cell->attr & VT_ATTR_UNDERLINE)
                fill_rect(px, py + ch - 2, cw, 1, fg);
        }
    }

    /* Cursor */
    if (vt->cursor_visible && vt->view_offset == 0 && vt->cy >= 0 && vt->cy < vis_rows &&
        vt->cx >= 0 && vt->cx < vt->cols) {
        int cx = gx + vt->cx * cw;
        int cy = gy + vt->cy * ch;
        int blink_on = (now % 1000) < 620;
        if (blink_on) {
            fill_rrect((float)cx, (float)(cy + 1), (float)cw, (float)(ch - 2), 3.0f, col_alpha(C_ACCENT, 0.35f));
            fill_rrect((float)cx, (float)(cy + 1), 3.0f, (float)(ch - 2), 1.5f, C_ACCENT);
        }
    }

    /* Subtle scrollbar indicator when scrollback exists */
    if (!vt->in_alt && vt->hist_len > 0) {
        float track_x = CARD_MARGIN_X + CARD_W - 8.0f;
        float track_y = card_y + 12.0f;
        float track_h = card_h - 24.0f;
        float total = (float)(vt->hist_len + vt->rows);
        float thumb_h = track_h * ((float)vt->rows / total);
        if (thumb_h < 20.0f) thumb_h = 20.0f;
        float frac = 1.0f - (float)vt->view_offset / (float)vt->hist_len;
        float thumb_y = track_y + (track_h - thumb_h) * frac;
        Col tc = vt->view_offset > 0 ? col_alpha(C_ACCENT, 0.85f) : col_alpha(C_SECOND, 0.30f);
        fill_rrect(track_x, thumb_y, 3.0f, thumb_h, 1.5f, tc);
    }

    SDL_RenderSetClipRect(R, NULL);
}

static void draw_hints(const Osk *osk)
{
    float hx = W - CARD_MARGIN_X - 4.0f;
    if (osk->open) {
        draw_hint(&hx, "B", "Hide");
        draw_hint(&hx, "START", "Enter");
        draw_hint(&hx, "R", "Tab");
        draw_hint(&hx, "L", osk->ctrl_armed ? "Ctrl On" : "Ctrl");
        draw_hint(&hx, "Y", osk->layer == OSK_LAYER_LOWER ? "ABC"
                          : osk->layer == OSK_LAYER_UPPER ? "#+=" : "abc");
        draw_hint(&hx, "X", "Delete");
        draw_hint(&hx, "A", "Type");
    } else {
        draw_hint(&hx, "MENU", "Exit");
        draw_hint(&hx, "SELECT", "Keyboard");
        draw_hint(&hx, "L/R", "Scroll");
        draw_hint(&hx, "Y", "Tab");
        draw_hint(&hx, "X", "^C");
        draw_hint(&hx, "A", "Enter");
    }
}

static void calc_grid_size(int osk_open, int *cols_out, int *rows_out)
{
    int cw = mono_cell_w();
    int ch = mono_cell_h();
    int card_h = (H - HINT_BAR_H - 4 - TOP_BAR_H) - (osk_open ? osk_open_height() : 0);
    int cols = (CARD_W - 2 * CARD_PAD_X - 6) / cw;
    int rows = (card_h - 2 * CARD_PAD_Y) / ch;
    if (cols < 20) cols = 20;
    if (rows < 4) rows = 4;
    *cols_out = cols;
    *rows_out = rows;
}

static void handle_terminal_button(Button b, Vt *vt, Pty *pty, Osk *osk, int *running)
{
    if (b == PAD_MENU) {
        *running = 0;
        return;
    }

    if (osk->open) {
        OskEmit em;
        if (osk_handle(osk, b, vt->app_cursor_keys, &em)) {
            if (em.len > 0) {
                vt_scroll_bottom(vt);
                pty_write(pty, em.bytes, (size_t)em.len);
            }
            if (em.close_osk) {
                int cols, rows;
                calc_grid_size(0, &cols, &rows);
                vt_resize(vt, cols, rows);
                pty_resize(pty, cols, rows);
            }
        }
        return;
    }

    char pfx = vt->app_cursor_keys ? 'O' : '[';
    char seq[3] = { 0x1b, pfx, 0 };

    switch (b) {
    case PAD_SELECT: {
        osk_set_open(osk, 1);
        int cols, rows;
        calc_grid_size(1, &cols, &rows);
        vt_resize(vt, cols, rows);
        pty_resize(pty, cols, rows);
        break;
    }
    case PAD_UP:    seq[2] = 'A'; vt_scroll_bottom(vt); pty_write(pty, seq, 3); break;
    case PAD_DOWN:  seq[2] = 'B'; vt_scroll_bottom(vt); pty_write(pty, seq, 3); break;
    case PAD_RIGHT: seq[2] = 'C'; vt_scroll_bottom(vt); pty_write(pty, seq, 3); break;
    case PAD_LEFT:  seq[2] = 'D'; vt_scroll_bottom(vt); pty_write(pty, seq, 3); break;
    case PAD_A:
    case PAD_START:
        vt_scroll_bottom(vt);
        pty_write(pty, "\r", 1);
        break;
    case PAD_B:
        vt_scroll_bottom(vt);
        pty_write(pty, "\x7f", 1);
        break;
    case PAD_X:
        vt_scroll_bottom(vt);
        pty_write(pty, "\x03", 1);
        break;
    case PAD_Y:
        vt_scroll_bottom(vt);
        pty_write(pty, "\t", 1);
        break;
    case PAD_L:
        vt_scroll_view(vt, 5);
        break;
    case PAD_R:
        vt_scroll_view(vt, -5);
        break;
    default:
        break;
    }
}

static void handle_sdl_key(const SDL_KeyboardEvent *e, Vt *vt, Pty *pty, Osk *osk, int *running)
{
    if (e->type != SDL_KEYDOWN)
        return;
    SDL_Keycode sym = e->keysym.sym;
    Uint16 mod = e->keysym.mod;

    if (sym == SDLK_F1) {
        handle_terminal_button(PAD_SELECT, vt, pty, osk, running);
        return;
    }
    if (sym == SDLK_F12) {
        *running = 0;
        return;
    }
    if (sym == SDLK_PAGEUP) {
        vt_scroll_view(vt, 8);
        return;
    }
    if (sym == SDLK_PAGEDOWN) {
        vt_scroll_view(vt, -8);
        return;
    }

    if (osk->open) {
        switch (sym) {
        case SDLK_UP:        handle_terminal_button(PAD_UP, vt, pty, osk, running); return;
        case SDLK_DOWN:      handle_terminal_button(PAD_DOWN, vt, pty, osk, running); return;
        case SDLK_LEFT:      handle_terminal_button(PAD_LEFT, vt, pty, osk, running); return;
        case SDLK_RIGHT:     handle_terminal_button(PAD_RIGHT, vt, pty, osk, running); return;
        case SDLK_RETURN:    handle_terminal_button(PAD_A, vt, pty, osk, running); return;
        case SDLK_ESCAPE:    handle_terminal_button(PAD_B, vt, pty, osk, running); return;
        case SDLK_BACKSPACE: handle_terminal_button(PAD_X, vt, pty, osk, running); return;
        case SDLK_TAB:       handle_terminal_button(PAD_Y, vt, pty, osk, running); return;
        default: break;
        }
        return;
    }

    /* Direct keyboard input to PTY when OSK is closed */
    if ((mod & KMOD_CTRL) && sym >= SDLK_a && sym <= SDLK_z) {
        char c = (char)(sym - SDLK_a + 1);
        vt_scroll_bottom(vt);
        pty_write(pty, &c, 1);
        return;
    }

    char pfx = vt->app_cursor_keys ? 'O' : '[';
    char seq[3] = { 0x1b, pfx, 0 };
    switch (sym) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER: vt_scroll_bottom(vt); pty_write(pty, "\r", 1); break;
    case SDLK_BACKSPACE: vt_scroll_bottom(vt); pty_write(pty, "\x7f", 1); break;
    case SDLK_TAB:      vt_scroll_bottom(vt); pty_write(pty, "\t", 1); break;
    case SDLK_ESCAPE:   vt_scroll_bottom(vt); pty_write(pty, "\x1b", 1); break;
    case SDLK_UP:       seq[2] = 'A'; vt_scroll_bottom(vt); pty_write(pty, seq, 3); break;
    case SDLK_DOWN:     seq[2] = 'B'; vt_scroll_bottom(vt); pty_write(pty, seq, 3); break;
    case SDLK_RIGHT:    seq[2] = 'C'; vt_scroll_bottom(vt); pty_write(pty, seq, 3); break;
    case SDLK_LEFT:     seq[2] = 'D'; vt_scroll_bottom(vt); pty_write(pty, seq, 3); break;
    case SDLK_HOME:     vt_scroll_bottom(vt); pty_write(pty, "\x1b[H", 3); break;
    case SDLK_END:      vt_scroll_bottom(vt); pty_write(pty, "\x1b[F", 3); break;
    case SDLK_DELETE:   vt_scroll_bottom(vt); pty_write(pty, "\x1b[3~", 4); break;
    default: break;
    }
}

#ifdef TERMINAL_DEV
typedef struct {
    int frame;
    char cmd[256];
} ScriptStep;

static Button parse_button(const char *s)
{
    static const char *names[PAD_COUNT] = {
        "", "UP", "DOWN", "LEFT", "RIGHT",
        "A", "B", "X", "Y", "L", "R",
        "START", "SELECT", "MENU"
    };
    for (int i = 1; i < PAD_COUNT; i++)
        if (!strcmp(s, names[i]))
            return (Button)i;
    return PAD_NONE;
}

static void save_screenshot(SDL_Renderer *R, const char *path)
{
    SDL_Surface *surf = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surf) return;
    if (SDL_RenderReadPixels(R, NULL, SDL_PIXELFORMAT_ARGB8888, surf->pixels, surf->pitch) == 0) {
        SDL_SaveBMP(surf, path);
    }
    SDL_FreeSurface(surf);
}
#endif

int main(int argc, char **argv)
{
    int font_pt = 19;
    int start_osk = 0;
    int cmd_argc = 0;
    char **cmd_argv = NULL;
    const char *override_sd = NULL;
#ifdef TERMINAL_DEV
    const char *script_path = NULL;
#endif

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-e") && i + 1 < argc) {
            cmd_argc = argc - (i + 1);
            cmd_argv = &argv[i + 1];
            break;
        } else if (!strcmp(argv[i], "-s") && i + 1 < argc) {
            int s = atoi(argv[++i]);
            if (s < 12) s = 12;
            if (s > 28) s = 28;
            font_pt = s;
        } else if (!strcmp(argv[i], "-k")) {
            start_osk = 1;
        } else if (!strcmp(argv[i], "--sd") && i + 1 < argc) {
            override_sd = argv[++i];
#ifdef TERMINAL_DEV
        } else if (!strcmp(argv[i], "--script") && i + 1 < argc) {
            script_path = argv[++i];
#endif
        } else if (argv[i][0] != '-') {
            cmd_argc = argc - i;
            cmd_argv = &argv[i];
            break;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "terminal: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }

#ifdef TERMINAL_DEV
    Uint32 wflags = 0;
#else
    Uint32 wflags = SDL_WINDOW_FULLSCREEN;
#endif
    SDL_Window *win = SDL_CreateWindow("Terminal", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, wflags);
    SDL_Renderer *R = win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : NULL;
    if (!R && win)
        R = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!R) {
        fprintf(stderr, "terminal: no renderer: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_RenderSetLogicalSize(R, W, H);
    SDL_ShowCursor(SDL_DISABLE);
    SDL_StartTextInput();

    char ui_dir[1024], mono_dir[1024], icon_dir[1024];
    if (find_resource_dirs(override_sd, ui_dir, sizeof ui_dir,
                           mono_dir, sizeof mono_dir, icon_dir, sizeof icon_dir) != 0) {
        fprintf(stderr, "terminal: resource fonts not found\n");
        SDL_DestroyRenderer(R);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    if (gfx_init(R, ui_dir, mono_dir, icon_dir, font_pt) != 0) {
        SDL_DestroyRenderer(R);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    Osk osk;
    osk_init(&osk);
    if (start_osk) {
        osk_set_open(&osk, 1);
        spring_snap(&osk.slide, 1.0f);
    }

    int cols, rows;
    calc_grid_size(osk.open, &cols, &rows);

    Pty pty;
    Vt vt;
    vt_init(&vt, cols, rows, vt_reply_cb, &pty);

    if (pty_spawn(&pty, cols, rows, cmd_argc, cmd_argv) != 0) {
        vt_free(&vt);
        gfx_quit();
        SDL_DestroyRenderer(R);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    int evfd = input_open();

#ifdef TERMINAL_DEV
    ScriptStep steps[256];
    int nsteps = 0, si = 0, frame = 0;
    if (script_path) {
        FILE *sf = fopen(script_path, "r");
        char line[300];
        while (sf && fgets(line, sizeof line, sf) && nsteps < 256) {
            int fr = 0;
            char rest[256];
            if (sscanf(line, "%d %255[^\r\n]", &fr, rest) == 2) {
                steps[nsteps].frame = fr;
                snprintf(steps[nsteps].cmd, sizeof steps[nsteps].cmd, "%s", rest);
                nsteps++;
            }
        }
        if (sf) fclose(sf);
    }
#endif

    Uint64 last = SDL_GetPerformanceCounter();
    int running = 1;
    int dirty = 1;
    Uint32 last_blink_phase = 0;

    while (running && !quit_requested) {
        Uint32 now = SDL_GetTicks();
        Uint64 perf_now = SDL_GetPerformanceCounter();
        float dt = (float)(perf_now - last) / (float)SDL_GetPerformanceFrequency();
        last = perf_now;
        if (dt > 0.05f) dt = 0.05f;
        if (dt < 0.001f) dt = 0.016f;

#ifdef TERMINAL_DEV
        char snap_path[256] = "";
        while (si < nsteps && steps[si].frame <= frame) {
            const char *c = steps[si].cmd;
            if (!strcmp(c, "END")) {
                running = 0;
            } else if (!strncmp(c, "SNAP:", 5)) {
                snprintf(snap_path, sizeof snap_path, "%s", c + 5);
            } else if (!strncmp(c, "TEXT:", 5)) {
                const char *txt = c + 5;
                pty_write(&pty, txt, strlen(txt));
                pty_write(&pty, "\r", 1);
                dirty = 1;
            } else {
                Button b = parse_button(c);
                if (b != PAD_NONE)
                    input_inject(b);
            }
            si++;
        }
#endif

        /* Read PTY output */
        char buf[4096];
        for (int tries = 0; tries < 8; tries++) {
            ssize_t n = pty_read(&pty, buf, sizeof buf);
            if (n > 0) {
                vt_feed(&vt, buf, (size_t)n);
                dirty = 1;
            } else if (n < 0) {
                pty_check_exit(&pty);
                running = 0;
                break;
            } else {
                break;
            }
        }
        if (pty_check_exit(&pty)) {
            /* Drain any last buffered bytes before exiting. */
            ssize_t n;
            while ((n = pty_read(&pty, buf, sizeof buf)) > 0)
                vt_feed(&vt, buf, (size_t)n);
            running = 0;
        }

        /* SDL events (desktop keyboard / quit) */
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                running = 0;
            } else if (e.type == SDL_KEYDOWN) {
                handle_sdl_key(&e.key, &vt, &pty, &osk, &running);
                dirty = 1;
            } else if (e.type == SDL_TEXTINPUT && !osk.open) {
                vt_scroll_bottom(&vt);
                pty_write(&pty, e.text.text, strlen(e.text.text));
                dirty = 1;
            }
        }

        /* Gamepad input */
        Button bs[32];
        input_set_repeat(PAD_L, !osk.open);
        int nb = input_poll(now, bs, 32);
        for (int i = 0; i < nb; i++) {
            handle_terminal_button(bs[i], &vt, &pty, &osk, &running);
            dirty = 1;
        }

        if (osk_step(&osk, dt))
            dirty = 1;

        Uint32 blink_phase = (now % 1000) < 620 ? 1 : 0;
        if (blink_phase != last_blink_phase) {
            last_blink_phase = blink_phase;
            dirty = 1;
        }

#ifdef TERMINAL_DEV
        if (snap_path[0])
            dirty = 1;
#endif

        if (dirty) {
            gfx_frame();
            SDL_SetRenderDrawColor(R, C_BG.r, C_BG.g, C_BG.b, 255);
            SDL_RenderClear(R);
            draw_top_bar(&vt, &osk, &pty);
            draw_terminal_card(R, &vt, &osk, now);
            osk_draw(&osk);
            draw_hints(&osk);
#ifdef TERMINAL_DEV
            if (snap_path[0])
                save_screenshot(R, snap_path);
#endif
            SDL_RenderPresent(R);
            dirty = 0;
        }

#ifdef TERMINAL_DEV
        if (script_path) {
            frame++;
            SDL_Delay(16);
            continue;
        }
#endif

        if (!running)
            break;

        /* Wait efficiently for PTY output, gamepad input, or animation tick */
        int timeout_ms = osk_moving(&osk) ? 8 : 32;
        int rep = input_next_repeat(now);
        if (rep >= 0 && rep < timeout_ms)
            timeout_ms = rep;

        struct pollfd pfds[2];
        int npfds = 0;
        if (pty.master_fd >= 0) {
            pfds[npfds].fd = pty.master_fd;
            pfds[npfds].events = POLLIN;
            npfds++;
        }
        if (evfd >= 0) {
            pfds[npfds].fd = evfd;
            pfds[npfds].events = POLLIN;
            npfds++;
        }
        if (npfds > 0)
            poll(pfds, (nfds_t)npfds, timeout_ms);
        else
            SDL_Delay((Uint32)timeout_ms);
    }

    input_close();
    pty_close(&pty);
    vt_free(&vt);
    gfx_quit();
    SDL_StopTextInput();
    SDL_DestroyRenderer(R);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
