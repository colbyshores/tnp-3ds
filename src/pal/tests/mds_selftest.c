/* mds_selftest.c — .MDS parser + synth. With file arguments: scan and render each.
 * Provenance: original. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../common/mds_synth.h"
static int checks, fails;
#define CHECK(c, m) do { checks++; if (!(c)) { fails++; printf("  FAIL %s\n", m); } } while (0)
static uint8_t f[256]; static size_t n;
static void w32(uint32_t v) { int i; for (i = 0; i < 4; i++) f[n++] = (uint8_t)(v >> 8 * i); }
static void tag(const char *t) { memcpy(f + n, t, 4); n += 4; }
int main(int argc, char **argv)
{
    MdsSynth s; uint32_t notes, bad; double t; int i; static int32_t mix[2 * 22050]; size_t dl;
    tag("RIFF"); w32(0); tag("MIDS"); tag("fmt "); w32(12); w32(100); w32(64); w32(0);
    tag("data"); dl = n; w32(0); w32(2);
    w32(0); w32(12 + 12 + 16);                                       /* block 1 */
    w32(0); w32(0); w32(0x01000000u | 250000u);                      /* tempo   */
    w32(100); w32(0); w32(0x00643c90u);                              /* note on */
    w32(0); w32(0); w32(0x80000003u); w32(0xdeadbeefu);              /* long, 3 bytes padded */
    w32(100); w32(12); w32(200); w32(0); w32(0x00003c80u);           /* block 2: note off */
    f[dl] = (uint8_t)(n - dl - 4);
    t = Mds_Scan(f, n, &notes, &bad);
    CHECK(notes == 1 && bad == 0, "one note, clean stream across two blocks and a long event");
    CHECK(t > 0.7499 && t < 0.7501, "300 ticks at 100 ppq and 250 ms/quarter = 0.75 s");
    CHECK(Mds_Start(&s, f, n, 22050, 0) == 1, "start");
    Mds_Mix(&s, mix, 5000, 256); for (i = 0; i < 10000 && mix[i] == 0; i++) ;
    CHECK(i == 10000, "silent before the note at 0.25 s (5512 samples)");
    Mds_Mix(&s, mix, 2000, 256); for (i = 0; i < 4000 && mix[i] == 0; i++) ;
    CHECK(i >= 1020 && i < 1100, "note starts on its sample");
    f[28] = 1; CHECK(!Mds_Start(&s, f, n, 22050, 0), "packed stream refused, as retail"); f[28] = 0;
    CHECK(Mds_Start(&s, f, n, 4000, 0) == 1, "lowest rate");
    n = dl - 4; dl = n + 4; tag("data"); w32(0); w32(1);             /* loop: tempo set mid-stream */
    { size_t b = n; w32(0); w32(0); w32(0); w32(0); w32(0x00643c90u);
      w32(100); w32(0); w32(0x01000000u | 250000u); w32(100); w32(0); w32(0x00643e90u);
      f[b + 4] = (uint8_t)(n - b - 8); } f[dl] = (uint8_t)(n - dl - 4);
    CHECK(Mds_Start(&s, f, n, 22050, 1) == 1, "loop stream starts");
    Mds_Mix(&s, mix, 15000, 256); CHECK(s.tempo == 250000, "0.68 s: the second tempo is active");
    Mds_Mix(&s, mix, 9500, 256); CHECK(s.tempo == 500000, "1.11 s: the loop starts at the default tempo");
    for (i = 0, notes = 0; i < MDS_VOICES; i++) notes += s.v[i].on && !s.v[i].releasing;
    CHECK(notes == 1, "only the new pass's note is held after the seam");
    f[16] = 0; CHECK(!Mds_Start(&s, f, 10, 22050, 0), "short file refused"); f[8] = 'X';
    CHECK(!Mds_Start(&s, f, n, 22050, 0), "wrong form type refused");
    for (i = 1; i < argc; i++) {
        FILE *fp = fopen(argv[i], "rb"); uint8_t *b; long len; int k, peak = 0; const char *nm = strrchr(argv[i], '/');
        if (!fp) continue;
        fseek(fp, 0, SEEK_END); len = ftell(fp); rewind(fp); b = malloc((size_t)len); if (fread(b, 1, (size_t)len, fp) != (size_t)len) return 1; fclose(fp);
        t = Mds_Scan(b, (size_t)len, &notes, &bad);
        if (Mds_Start(&s, b, (size_t)len, 22050, 1)) { int sec; for (sec = 0; sec < 20; sec++) { memset(mix, 0, sizeof mix); Mds_Mix(&s, mix, 22050, 256); for (k = 0; k < 2 * 22050; k++) if (abs(mix[k]) > peak) peak = abs(mix[k]); } }
        printf("  %-14s %6.1f s %6u notes bad=%u peak=%d\n", nm ? nm + 1 : argv[i], t, notes, bad, peak);
        CHECK(t > 5.0 && notes > 50 && bad == 0 && peak > 500, "shipped track"); free(b);
    }
    printf("mds_selftest: %d checks, %d failures\n", checks, fails); return fails != 0;
}
