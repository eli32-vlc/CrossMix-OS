#include "icons.h"

#include <SDL2/SDL_image.h>
#include <stdio.h>
#include <string.h>

static const char *NAMES[ICON_COUNT] = {
#define ICON_NAME(id, name) name,
    ICON_LIST(ICON_NAME)
#undef ICON_NAME
};

static SDL_Renderer *R;
static SDL_Texture *tex[ICON_COUNT][2];

/* App folder in Apps/ -> glyph. Apps not listed get APP_FALLBACK. */
static const struct { const char *dir; IconId icon; } APP_ICONS[] = {
    {"Activities", ICON_ACTIVITY},     {"BootLogo", ICON_IMAGE},
    {"NAS", ICON_HARD_DRIVE},
    {"EbookReader", ICON_BOOK_OPEN},   {"EmuCleaner", ICON_ERASER},
    {"FileManager", ICON_FOLDER},      {"MusicPlayer", ICON_MUSIC},
    {"OTA-update", ICON_DOWNLOAD},     {"PortMaster", ICON_SAILBOAT},
    {"Reboot", ICON_ROTATE_CCW},       {"RetroArch", ICON_GAMEPAD_2},
    {"Scraper", ICON_IMAGE_DOWN},      {"ScreenRecorder", ICON_VIDEO},
    {"ScreencapTK", ICON_CAMERA},      {"SmartLed", ICON_LIGHTBULB},
    {"SystemTools", ICON_WRENCH},      {"Terminal", ICON_TERMINAL},
    {"random", ICON_DICES},            {"user_guide", ICON_BOOK_OPEN_TEXT},
};
#define APP_FALLBACK ICON_APP_WINDOW

int icons_init(SDL_Renderer *r, const char *dir)
{
    R = r;
    static const int sizes[2] = {ICON_SM, ICON_LG};
    for (int i = 0; i < ICON_COUNT; i++)
        for (int s = 0; s < 2; s++) {
            char path[1024];
            snprintf(path, sizeof path, "%s/%s-%d.png", dir, NAMES[i], sizes[s]);
            SDL_Surface *surf = IMG_Load(path);
            if (!surf) {
                fprintf(stderr, "launcher: icon %s: %s\n", path, IMG_GetError());
                return -1;
            }
            tex[i][s] = SDL_CreateTextureFromSurface(R, surf);
            SDL_FreeSurface(surf);
            if (!tex[i][s]) {
                fprintf(stderr, "launcher: icon texture %s: %s\n", path, SDL_GetError());
                return -1;
            }
            SDL_SetTextureBlendMode(tex[i][s], SDL_BLENDMODE_BLEND);
        }
    return 0;
}

void icons_quit(void)
{
    for (int i = 0; i < ICON_COUNT; i++)
        for (int s = 0; s < 2; s++)
            if (tex[i][s])
                SDL_DestroyTexture(tex[i][s]);
}

void draw_icon(IconId id, float x, float y, int size, Col c)
{
    SDL_Texture *t = tex[id][size == ICON_LG];
    SDL_SetTextureColorMod(t, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(t, c.a);
    int px = size == ICON_LG ? ICON_LG : ICON_SM;
    SDL_Rect dst = {(int)(x + 0.5f), (int)(y + 0.5f), px, px};
    SDL_RenderCopy(R, t, NULL, &dst);
}

IconId app_icon(const char *app_dir)
{
    const char *base = strrchr(app_dir, '/');
    base = base ? base + 1 : app_dir;
    for (size_t i = 0; i < sizeof APP_ICONS / sizeof APP_ICONS[0]; i++)
        if (!strcmp(APP_ICONS[i].dir, base))
            return APP_ICONS[i].icon;
    return APP_FALLBACK;
}
