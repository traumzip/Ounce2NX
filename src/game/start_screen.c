/* A title's start screen on the console: the frames of o2n/splash.h
   on libnx's default window, the system font from pl, + and - from any
   controller. */

#include <switch.h>

#include <stdio.h>
#include <string.h>

#include "o2n/dumpscreen.h"
#include "o2n/hbnro.h"
#include "o2n/log.h"
#include "o2n/splash.h"
#include "title.h"

bool o2n_title_settings_ok(const char *path)
{
    O2nHbNro h;
    char version[O2N_HBNRO_VERSION_MAX], err[96];
    uint64_t size;
    if (o2n_hbnro_read(path, &h, version, &size, err, sizeof(err)) != 0) {
        O2N_INFO("start screen: no settings app at %s (%s)", path, err);
        return false;
    }
    O2N_INFO("start screen: settings app %s, version %s", path, version[0] ? version : "(none)");
    return true;
}

/* The screen's text, rasterised once. The system font's memory is pl's:
   it is gone after plExit, so everything is made before that. */
static bool prepare(O2nSplash *s, const char *game, bool settings, const char *line1,
                    const char *line2)
{
    PlFontData font;
    memset(&font, 0, sizeof(font));
    Result rc = plInitialize(PlServiceType_User);
    if (R_SUCCEEDED(rc)) {
        rc = plGetSharedFontByType(&font, PlSharedFontType_Standard);
    }
    if (R_FAILED(rc)) {
        O2N_INFO("start screen: no system font (pl 0x%x); the console font is used", rc);
    }
    O2nFont f16 = {NULL, 0, 0};
    const PrintConsole *con = consoleGetDefault();
    if (con && con->font.gfx && con->font.tileWidth == O2N_GLYPH_W &&
        con->font.tileHeight == O2N_GLYPH_H) {
        f16.glyphs = con->font.gfx;
        f16.first = con->font.asciiOffset;
        f16.count = con->font.numChars;
    }
    O2nSplashSetup in = {R_SUCCEEDED(rc) ? font.address : NULL,
                         R_SUCCEEDED(rc) ? font.size : 0,
                         f16.glyphs ? &f16 : NULL,
                         game,
                         settings,
                         line1,
                         line2};
    char err[96];
    int ok = o2n_splash_init(s, &in, err, sizeof(err)) == 0;
    plExit();
    if (!ok) {
        O2N_ERR("start screen: %s; the game starts without it", err);
    }
    return ok;
}

/* libnx nv.h: the driver's memory (gfx_service.c sets it for the game). */
extern u32 __nx_nv_transfermem_size;

/* The start screen on its own thread (o2n_title_screen_begin). */
static struct {
    Thread thread;
    bool up;
    const char *game;
    bool settings;
    O2nStartChoice choice;
    bool left;
} g_side;

static void leave_for(O2nStartChoice choice)
{
    if (choice != O2N_START_GAME) {
        __atomic_store_n(&g_side.left, true, __ATOMIC_RELEASE);
    }
}

static O2nStartChoice show(const char *game, bool settings, const char *line1,
                           const char *line2)
{
    static O2nSplash s;
    if (!prepare(&s, game, settings, line1, line2)) {
        return O2N_START_GAME;
    }
    Framebuffer fb;
    memset(&fb, 0, sizeof(fb));
    /* Two pictures need little of the GPU driver's memory, which the title's
       heap pays while the boot beside this screen uses it too: libnx's own
       size here, the runtime's again for the game. */
    const u32 driver = __nx_nv_transfermem_size;
    __nx_nv_transfermem_size = 8u << 20;
    Result rc = framebufferCreate(&fb, nwindowGetDefault(), O2N_SPLASH_W, O2N_SPLASH_H,
                                  PIXEL_FORMAT_RGBA_8888, 2);
    __nx_nv_transfermem_size = driver;
    if (R_SUCCEEDED(rc)) {
        rc = framebufferMakeLinear(&fb);
    }
    if (R_FAILED(rc)) {
        O2N_ERR("start screen: framebuffer: 0x%x; the game starts without it", rc);
        framebufferClose(&fb);
        o2n_splash_free(&s);
        return O2N_START_GAME;
    }

    PadState pad;
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&pad);

    O2nStartChoice choice = O2N_START_GAME;
    const uint64_t t0 = armGetSystemTick();
    uint32_t frames = 0;
    double t = 0.0;
    for (;;) {
        if (!appletMainLoop()) {
            choice = O2N_START_CLOSE;
            leave_for(choice);
            break;
        }
        t = (double)armTicksToNs(armGetSystemTick() - t0) / 1e9;
        padUpdate(&pad);
        /* Held counts too: + held while the title starts opens the settings. */
        if (settings && choice == O2N_START_GAME &&
            (padGetButtons(&pad) & (HidNpadButton_Plus | HidNpadButton_Minus))) {
            choice = O2N_START_SETTINGS;
            leave_for(choice);
            o2n_splash_leave(&s, t);
            O2N_INFO("start screen: + or - at %u ms: the settings app opens",
                     (unsigned)(t * 1000.0));
        }
        u32 stride = 0;
        uint32_t *px = framebufferBegin(&fb, &stride);
        o2n_splash_draw(&s, t, px, stride / 4);
        framebufferEnd(&fb);
        frames++;
        /* The frame drawn at the end is black: that one stays on screen. */
        if (o2n_splash_over(&s, t)) {
            break;
        }
    }
    framebufferClose(&fb);
    O2N_INFO("start screen: %u frames in %u ms (%s font)", frames, (unsigned)(t * 1000.0),
             s.ttf ? "the system" : "the console");
    o2n_splash_free(&s);
    return choice;
}

O2nStartChoice o2n_title_start_screen(const char *game, bool settings)
{
    return show(game, settings, NULL, NULL);
}

static void side_main(void *arg)
{
    (void)arg;
    g_side.choice = show(g_side.game, g_side.settings, NULL, NULL);
}

bool o2n_title_screen_begin(const char *game, bool settings)
{
    g_side.game = game;
    g_side.settings = settings;
    g_side.choice = O2N_START_GAME;
    g_side.left = false;
    /* Core 1: the boot, on the main thread, has core 0 to itself. */
    Result rc = threadCreate(&g_side.thread, side_main, NULL, NULL, 256u << 10, 0x2C, 1);
    if (R_SUCCEEDED(rc) && R_FAILED(rc = threadStart(&g_side.thread))) {
        threadClose(&g_side.thread);
    }
    if (R_FAILED(rc)) {
        O2N_INFO("start screen: no thread of its own (0x%x); the boot follows it", rc);
        return false;
    }
    g_side.up = true;
    return true;
}

bool o2n_title_screen_left(void)
{
    return __atomic_load_n(&g_side.left, __ATOMIC_ACQUIRE);
}

O2nStartChoice o2n_title_screen_end(void)
{
    if (g_side.up) {
        threadWaitForExit(&g_side.thread);
        threadClose(&g_side.thread);
        g_side.up = false;
    }
    return g_side.choice;
}

O2nStartChoice o2n_title_dump_intro(const char *game)
{
    bool fits = game && game[0] && strlen(game) <= 64;
    return show(game, false, O2N_DUMP_INTRO, fits ? game : O2N_DUMP_INTRO_ANY);
}
