/*
 * pal_n3ds_update.cpp — the game's own updates (pal.h, 8d), by the library that the owner's 3DS ports share
 * (src/third_party/3ds-updater), so that they all do it the same way. The library speaks C++, so this one file does too.
 *
 * Only the installed game has it: a .3dsx cannot replace itself. One check a start, on the library's thread. While it is up it
 * holds 1.1 MB of the main heap (up to 1.5 MB more in a download) and the socket service, which a network game needs as well;
 * so it goes as soon as there is nothing to offer, and before a level is loaded or a network game begins.
 *
 * Provenance: original, after the owner's N2O port (n2o_3ds/src/update_3ds.cpp).
 */
extern "C" {
#include "pal.h"
#include "pal_n3ds_net.h"
}
#ifdef THREEDS_UPDATER                  /* the Makefile found curl and mbedtls */
#include "3ds_updater/updater.h"
#include "tnp_version.h"

#include <3ds.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define DIR      "sdmc:/3ds/tnp"
#define ITEM     "tnp-3ds"
#define META     "https://archive.org/metadata/" ITEM
#define FILE_URL "https://archive.org/download/" ITEM "/tnp.cia"
#define GITHUB   "https://api.github.com/repos/colbyshores/tnp-3ds/releases/latest"

static const UpdaterHostInfo k_host = {
    DIR, DIR "/updater.cfg", DIR "/updater_ca.pem", DIR "/update_tmp.cia", META, FILE_URL, "tnp.cia", GITHUB,
    "User-Agent: TNP-3DS-Updater/1.0 (Nintendo 3DS)",
};

static bool g_up, g_asked, g_failed;    /* asked: the player said yes, so from now on a failure is told */
static uint64_t g_pack;                 /* of the complete program: the size of the game's pack inside it; 0 = the game is on the card */

/* ---- what the library asks of its host ---- */

/* As every thread that uses floats: flush to zero, default NaN. */
void updater_host_thread_init(void)
{
    unsigned fpscr;

    __asm__ volatile("vmrs %0, fpscr" : "=r"(fpscr));
    __asm__ volatile("vmsr fpscr, %0" : : "r"(fpscr | 3u << 24));
}

/* A file of its own: this is the library's thread, and PAL_Log is for the game's. */
void updater_host_log(const char *message)
{
    FILE *f = message != nullptr ? fopen(DIR "/updater.log", "a") : nullptr;

    if (f == nullptr)
        return;
    const size_t n = strlen(message);
    fprintf(f, "%s%s", message, n > 0 && message[n - 1] == '\n' ? "" : "\n");
    fclose(f);
}

void updater_host_local_version(int out[3])
{
    out[0] = TNP_VERSION_MAJOR;
    out[1] = TNP_VERSION_COUNTER;
    out[2] = 0;
}

/* The library looks only if this file says so. It is written once; from then on it is the player's. */
static void first_settings(void)
{
    FILE *f = fopen(k_host.cfg_path, "rb");

    if (f == nullptr && (f = fopen(k_host.cfg_path, "wb")) != nullptr)
        fputs("# Updates of Take No Prisoners. checked=0: never look for one.\n"
              "checked=1\n"
              "timeout_sec=30\n"
              "# archive.org is asked first, GitHub only when it cannot answer.\n"
              "archive_url=" META "\n"
              "archive_download_url=" FILE_URL "\n"
              "github_url=" GITHUB "\n"
              "ca_path=" DIR "/updater_ca.pem\n"
              "# what is installed (written after an update)\n"
              "installed_size=0\n"
              "installed_mtime=0\n", f);
    if (f != nullptr && fclose(f) != 0)
        remove(k_host.cfg_path);        /* the card is full: half a file would switch it off for good */
}

static bool wireless(void)
{
    u32        wifi = 0;
    const bool ac = R_SUCCEEDED(acInit());

    if (ac) {
        if (R_FAILED(ACU_GetWifiStatus(&wifi)))
            wifi = 0;
        acExit();
    }
    return wifi != 0;
}

/* archive.org has the complete program, a release on GitHub may be the program alone. That one would replace the game's files with
 * nothing, so the complete program takes only what is bigger than its own pack. */
static bool keeps_the_game(void)
{
    UpdaterResult r;

    updater_get_result(&r);
    return g_pack == 0 || r.size > g_pack;
}

/* ---- pal.h ---- */

extern "C" void PAL_UpdateCheck(void)
{
    static bool done;

    if (done || envIsHomebrew())
        return;
    done = true;
    struct stat pack;
    if (stat("romfs:/TNP.VPK", &pack) == 0)
        g_pack = (uint64_t)pack.st_size;
    if (!wireless()) {
        PAL_Log("UPDATE: version " TNP_VERSION ", no wireless network, so no check");
        return;
    }
    remove(DIR "/updater.log");
    first_settings();
    N3ds_NetShare(1);                   /* the socket service needs its part of the second core, before the first word to it */
    g_up = updater_init(&k_host);
    if (g_up)
        updater_start_check();
    else
        N3ds_NetShare(0);
    PAL_Log(g_up && updater_status() == UpdaterStatus::Checking ? "UPDATE: version " TNP_VERSION ", asking for a newer one" : "UPDATE: version " TNP_VERSION ", no check");
}

extern "C" void PAL_UpdateDrop(void)
{
    if (!g_up)
        return;
    updater_shutdown();                 /* breaks off whatever is going on, and waits for it */
    g_up = false;
    N3ds_NetShare(0);
    PAL_Log("UPDATE: done with it");
}

extern "C" void PAL_UpdateInstall(void)
{
    if (g_up && updater_status() == UpdaterStatus::UpdateAvailable) {
        g_asked = true;
        updater_start_install();
    }
}

extern "C" void PAL_UpdateCancel(void)
{
    if (g_up && updater_status() != UpdaterStatus::Installing && updater_status() != UpdaterStatus::ReadyToRelaunch)
        updater_cancel();
}

/* The system starts the new version when this one has ended as always. */
extern "C" void PAL_UpdateRestart(void)
{
    if (g_up && updater_status() == UpdaterStatus::ReadyToRelaunch)
        updater_relaunch();
}

extern "C" pal_update PAL_Update(void)
{
    pal_update u = { g_failed ? PAL_UPDATE_FAILED : PAL_UPDATE_NONE, -1 };

    if (!g_up)
        return u;
    switch (updater_status()) {
    case UpdaterStatus::Checking:
        u.state = PAL_UPDATE_CHECKING;
        break;
    case UpdaterStatus::UpdateAvailable:
        if (!g_asked && !keeps_the_game()) {
            PAL_Log("UPDATE: the newer version comes without the game's files, so it is not offered");
            PAL_UpdateDrop();
            break;
        }
        u.state = g_asked ? PAL_UPDATE_LOADING : PAL_UPDATE_OFFERED;    /* the thread takes a moment to begin */
        break;
    case UpdaterStatus::Downloading: {
        uint64_t got = 0, all = 0;

        updater_get_progress(&got, &all);
        u.state = PAL_UPDATE_LOADING;
        if (all > 255) {                /* GitHub's answer has the size in a form the library does not read */
            const float part = (float)(uint32_t)(got >> 8) / (float)(uint32_t)(all >> 8);
            u.percent = part < 0.99f ? (int)(100.0f * part) : 99;
        }
        break;
    }
    case UpdaterStatus::Installing:
        u.state = PAL_UPDATE_INSTALLING;
        break;
    case UpdaterStatus::ReadyToRelaunch:
        u.state = PAL_UPDATE_READY;
        break;
    case UpdaterStatus::Failed: {
        UpdaterResult r;
        char          line[128];

        updater_get_result(&r);
        snprintf(line, sizeof line, "UPDATE: failed: %s (%d)", r.error_text, (int)r.error);
        PAL_Log(line);
        g_failed = g_asked;             /* a check that fails is nobody's concern */
        PAL_UpdateDrop();
        u.state = g_failed ? PAL_UPDATE_FAILED : PAL_UPDATE_NONE;
        break;
    }
    default:                            /* nothing newer, switched off, or broken off */
        PAL_UpdateDrop();
        break;
    }
    return u;
}

/* Edges of its own: what is a key of the game is in padkeys.h, and there B accepts. */
extern "C" unsigned PAL_UpdateButtons(void)
{
    static u32 before;
    const u32  held = hidKeysHeld(), now = held & ~before;

    before = held;
    return (now & KEY_Y ? PAL_UPDATE_Y : 0u) | (now & KEY_B ? PAL_UPDATE_B : 0u) | (now & KEY_A ? PAL_UPDATE_A : 0u);
}

#else

extern "C" {
pal_update PAL_Update(void)      { return { PAL_UPDATE_NONE, 0 }; }
void PAL_UpdateCheck(void)       { }
void PAL_UpdateInstall(void)     { }
void PAL_UpdateCancel(void)      { }
void PAL_UpdateRestart(void)     { }
void PAL_UpdateDrop(void)        { }
unsigned PAL_UpdateButtons(void) { return 0u; }
}
#endif
