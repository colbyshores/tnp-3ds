/*
 * main_n3ds.c — 3DS entry point: hands the engine the command line a console lacks.
 * Extra arguments may be put in sdmc:/3ds/tnp/tnp.args (one line, space separated),
 * which is how tests select a map, a frame count or an input script.
 *
 * Provenance: original.
 */
#include <3ds.h>
#include <stdio.h>
#include <string.h>

int Engine_Main(int argc, char **argv);

int main(void)
{
    static char  line[512];
    static char *argv[48] = {
        "tnp", "--vpk", "sdmc:/3ds/tnp/TNP.VPK", "--vpk", "sdmc:/3ds/tnp/MAPS.VPK",
        "--window"
    };
    int   argc = 6, custom = 0;
    FILE *f = fopen("sdmc:/3ds/tnp/tnp.args", "r");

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
