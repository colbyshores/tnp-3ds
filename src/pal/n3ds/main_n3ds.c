/*
 * main_n3ds.c — 3DS entry point: hands the engine the command line a console lacks.
 * Extra arguments may be put in sdmc:/3ds/tnp/tnp.args (one line, space separated),
 * which is how tests select a map, a frame count or an input script.
 *
 * The installed game (make cia) carries the game's files in itself, as romfs:/; the .3dsx and the published one
 * (make public) read them from sdmc:/3ds/tnp/. What lies
 * beside the packs, movies, music, textures and recordings, is looked for where they are. Settings, saved games and the log are on the
 * card either way.
 *
 * Provenance: original.
 */
#include <3ds.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int Engine_Main(int argc, char **argv);

/* 1 = the game's files are on the card. Otherwise the screen says what to do, until START. */
static int files_there(void)
{
    const int vpk = access("sdmc:/3ds/tnp/TNP.VPK", F_OK) == 0, maps = access("sdmc:/3ds/tnp/MAPS.VPK", F_OK) == 0;

    if (vpk && maps)
        return 1;
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/tnp", 0777);
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);
    printf("\n  TAKE NO PRISONERS\n\n"
           "  You need your own copy of the PC game.\n"
           "  These files are missing on the SD card:\n\n%s%s\n"
           "  Copy from the game's folder on the PC\n"
           "  into the folder 3ds/tnp of the SD card:\n\n"
           "    TNP.VPK and MAPS.VPK    (needed)\n"
           "    DEMO1.DEM to DEMO3.DEM  (behind the menu)\n"
           "    the folder TNP/AVIS     (movies)\n\n"
           "  Then start the game again.\n\n"
           "  START: quit\n",
           vpk ? "" : "    3ds/tnp/TNP.VPK\n", maps ? "" : "    3ds/tnp/MAPS.VPK\n");
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START)
            break;
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }
    gfxExit();
    return 0;
}

int main(void)
{
    static char  line[512];
    static char *argv[48] = {
        "tnp", "--vpk", "sdmc:/3ds/tnp/TNP.VPK", "--vpk", "sdmc:/3ds/tnp/MAPS.VPK",
        "--window"
    };
    int   argc = 6, custom = 0;
    FILE *f = fopen("sdmc:/3ds/tnp/tnp.args", "r");

    if (R_SUCCEEDED(romfsInit()) && access("romfs:/TNP.VPK", F_OK) == 0) {
        argv[2] = "romfs:/TNP.VPK";
        argv[4] = "romfs:/MAPS.VPK";
    } else if (!files_there()) {
        return 0;
    }

    if (f != NULL) {
        char *tok;
        if (fgets(line, sizeof line, f) != NULL)
            for (tok = strtok(line, " \t\r\n"); tok != NULL && argc < 46; tok = strtok(NULL, " \t\r\n")) {
                argv[argc++] = tok;
                custom = 1;
            }
        fclose(f);
    }
    if (!custom) {
        argv[argc++] = "--map";    argv[argc++] = "MAPS\\COMPANY.VBM";
        argv[argc++] = "--menu";
        argv[argc++] = "--frames"; argv[argc++] = "2000000000";
    }
    return Engine_Main(argc, argv);
}
