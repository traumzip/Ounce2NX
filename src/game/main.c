#include <switch.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "o2n/boot.h"
#include "o2n/config.h"
#include "o2n/loader.h"
#include "o2n/log.h"
#include "o2n/util.h"
#include "o2n/version.h"

/*
 * Main of a game's installed title. It boots straight into the game, like the
 * game's own title would: no menu. The title finds its game files through
 * games/<folder>/game.ini, which names this title's program ID: in its own
 * RomFS when its NSP carries them (O2N_ROMFS_GAMES_DIR), else on the SD card.
 * Settings and logs are in games/<folder> on the SD card either way.
 * The screen is used only to report a boot that could not start.
 */

extern uint64_t g_o2n_launcher_tid;
extern uint64_t g_o2n_self_start, g_o2n_self_end;

static bool g_console_up;

static void print_line(const char *line, size_t len)
{
    if (!g_console_up) {
        return;
    }
    printf("%.*s\n", (int)(len > 79 ? 79 : len), line);
    consoleUpdate(NULL);
}

static void release_display(void)
{
    if (g_console_up) {
        consoleExit(NULL);
        g_console_up = false;
    }
}

/* Shows a message and waits for a button; the title then closes normally. */
static void message_screen(const char *title, const char *text)
{
    if (!g_console_up) {
        consoleInit(NULL);
        g_console_up = true;
    }
    consoleClear();
    printf("%s\n", title);
    printf("==============================================================================\n");
    printf("%s\n\n", text);
    printf("Log: %s/last.log\n\nPress any button to close.\n", o2n_log_dir());
    consoleUpdate(NULL);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad)) {
            break;
        }
        svcSleepThread(16000000ULL);
    }
    consoleExit(NULL);
    g_console_up = false;
}

/* Copies the RomFS game.ini to the SD folder when missing or different, for
   the settings app. */
static void copy_game_info(const char *folder)
{
    char src[O2N_PATH_MAX], dst[O2N_PATH_MAX], tmp[O2N_PATH_MAX];
    if (snprintf(src, sizeof(src), "%s/%s/%s", O2N_ROMFS_GAMES_DIR, folder,
                 O2N_GAME_INFO_NAME) >= (int)sizeof(src) ||
        snprintf(dst, sizeof(dst), "%s/%s/%s", O2N_GAMES_DIR, folder,
                 O2N_GAME_INFO_NAME) >= (int)sizeof(dst) ||
        snprintf(tmp, sizeof(tmp), "%s.tmp", dst) >= (int)sizeof(tmp)) {
        return;
    }
    struct stat ss, ds;
    if (stat(src, &ss) != 0 || ss.st_size <= 0 || ss.st_size > (16 << 20)) {
        return;
    }
    size_t n = (size_t)ss.st_size;
    char *a = malloc(n), *b = malloc(n);
    FILE *f = a && b ? fopen(src, "rb") : NULL;
    bool ok = f && fread(a, 1, n, f) == n;
    if (f) {
        fclose(f);
    }
    if (ok && stat(dst, &ds) == 0 && (size_t)ds.st_size == n) {
        f = fopen(dst, "rb");
        bool same = f && fread(b, 1, n, f) == n && memcmp(a, b, n) == 0;
        if (f) {
            fclose(f);
        }
        if (same) {
            free(a);
            free(b);
            return;
        }
    }
    if (ok) {
        f = fopen(tmp, "wb");
        ok = f && fwrite(a, 1, n, f) == n;
        if (f) {
            ok = fclose(f) == 0 && ok;
        }
        remove(dst); /* rename doesn't replace a file on the card */
        ok = ok && rename(tmp, dst) == 0;
    }
    free(a);
    free(b);
    if (ok) {
        O2N_INFO("game.ini copied to %s for the settings app", dst);
    } else {
        remove(tmp);
        O2N_ERR("could not copy game.ini to %s", dst);
    }
}

/* The folder under games_dir whose game.ini names program ID pid. */
static bool find_game(const char *games_dir, uint64_t pid, char *folder, size_t folder_sz,
                      O2nGameInfo *gi)
{
    DIR *d = opendir(games_dir);
    if (!d) {
        return false;
    }
    bool found = false;
    struct dirent *e;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.') {
            continue;
        }
        char p[O2N_PATH_MAX];
        snprintf(p, sizeof(p), "%s/%s/%s", games_dir, e->d_name, O2N_GAME_INFO_NAME);
        if (o2n_game_info_load(gi, p) && gi->title_id == pid) {
            o2n_strlcpy(folder, e->d_name, folder_sz);
            found = true;
        }
    }
    closedir(d);
    return found;
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    svcGetThreadId(&g_o2n_launcher_tid, CUR_THREAD_HANDLE);
    o2n_loader_launcher_image(&g_o2n_self_start, &g_o2n_self_end);
    mkdir(O2N_SD_ROOT, 0777);
    mkdir(O2N_GAMES_DIR, 0777);
    mkdir(O2N_LOG_DIR, 0777);

    u64 pid = 0;
    svcGetInfo(&pid, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    char folder[O2N_NAME_MAX];
    /* Static: with its patch and log tables it is too large for this stack. */
    static O2nGameInfo gi;
    bool rom = R_SUCCEEDED(romfsInit());
    bool found = rom && find_game(O2N_ROMFS_GAMES_DIR, pid, folder, sizeof(folder), &gi);
    if (!found && rom) {
        romfsExit();
    }
    if (!found && !find_game(O2N_GAMES_DIR, pid, folder, sizeof(folder), &gi)) {
        char text[400];
        snprintf(text, sizeof(text),
                 "No game files for this title (program ID %016lx).\n\n"
                 "No folder in %s has a %s with that title_id.\n"
                 "Upload the game with: scripts/sdftp.py push-game <profile>",
                 (unsigned long)pid, O2N_GAMES_DIR, O2N_GAME_INFO_NAME);
        message_screen("Ounce2NX " O2N_VERSION, text);
        return 0;
    }

    char path[O2N_PATH_MAX];
    /* Written files (settings, logs) go to the SD folder. */
    snprintf(path, sizeof(path), "%s/%s", O2N_GAMES_DIR, folder);
    mkdir(path, 0777);
    snprintf(path, sizeof(path), "%s/%s/%s", O2N_GAMES_DIR, folder, O2N_SETTINGS_NAME);
    O2nConfig cfg;
    o2n_config_load(&cfg, path);
    o2n_config_game_defaults(&cfg, &gi);
    o2n_log_set_level(cfg.log_level);
    if (found) {
        copy_game_info(folder);
    }

    char err[256];
    O2nBootHooks hooks = {print_line, release_display};
    int rc = o2n_boot(&cfg, &gi, folder, &hooks, err, sizeof(err));
    /* o2n_boot returns only when the game was not entered. */
    char title[200], text[400];
    snprintf(title, sizeof(title), "%s - Ounce2NX %s", gi.name[0] ? gi.name : folder,
             O2N_VERSION);
    if (rc != 0) {
        snprintf(text, sizeof(text), "The game could not start:\n%s", err);
    } else {
        snprintf(text, sizeof(text),
                 "Stopped before the game, as set (boot_stop = %s).\n"
                 "Change it in the Ounce2NX settings app.",
                 o2n_stop_name(cfg.boot_stop));
    }
    message_screen(title, text);
    return 0;
}
