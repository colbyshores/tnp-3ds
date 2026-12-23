/* text_selftest.c — synthetic + real .sfd text fonts.
 * Provenance: original. */
#include "text/text.h"
#include "resource.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

static void put32(uint8_t *p, int32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void put16(uint8_t *p, int v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
}

int main(int argc, char **argv)
{
    uint8_t  blob[4 + 3 * 4 + 3 * (8 + 4)];
    uint8_t  fb[8 * 6];
    TextFont f;
    int      off, i, n;

    /* 3 glyphs A,B,C: 2x2 each, offsets 16,28,40 */
    put32(blob, 3);
    put32(blob + 4, 16);
    put32(blob + 8, 28);
    put32(blob + 12, 40);
    for (i = 0; i < 3; i++) {
        off = 16 + i * 12;
        put16(blob + off, 2); put16(blob + off + 2, 2);
        put16(blob + off + 4, 0); put16(blob + off + 6, 0);
        blob[off + 8] = (uint8_t)(1 + i);
        blob[off + 9] = 0;
        blob[off + 10] = 0;
        blob[off + 11] = (uint8_t)(1 + i);
    }
    check(Text_FontFromSFD(blob, sizeof(blob), 'A', &f), "parse synthetic font");
    check(f.count == 3 && f.lineHeight == 2 && f.firstChar == 'A',
          "font count/line height/first char");
    check(Text_Measure("ABC", &f) == 6, "measure 3 x 2px glyphs");
    check(Text_Measure("A\nBC", &f) == 4, "measure newline takes the longest line");

    memset(fb, 0, sizeof(fb));
    n = Text_Draw(fb, 8, 6, 0, 0, "ABC", &f, 5);
    check(n == 6 && fb[0] == 5 && fb[1 * 8 + 1] == 5 &&
          fb[2] == 5 && fb[1 * 8 + 3] == 5 &&
          fb[4] == 5 && fb[1 * 8 + 5] == 5,
          "draw glyphs at width advances with ink override");

    memset(fb, 0, sizeof(fb));
    n = Text_Draw(fb, 8, 6, -1, -1, "A", &f, -1);
    check(n == 1 && fb[0] == 1, "draw clips and uses the glyph pixel value");

    n = Text_Draw(fb, 8, 6, 0, 0, "D", &f, 5);
    check(n == 0, "unknown glyph draws nothing");

    /* real sheets */
    if (argc >= 2) {
        TextFont real;
        if (Resource_Init(argv[1]) != RESOURCE_OK) {
            check(0, "mount pack");
        } else {
            if (Text_FontLoad("fonts\\scifnt.sfd", 0x20, &real)) {
                check(real.count >= 90 && real.lineHeight > 4, "load scifnt.sfd (>=90 glyphs)");
                memset(fb, 0, sizeof(fb));
                {
                    uint8_t big[320 * 200];
                    memset(big, 0, sizeof(big));
                    n = Text_Draw(big, 320, 200, 4, 4, "HELLO", &real, 15);
                    check(n > 50, "draw a real string from scifnt.sfd");
                }
                Text_FontFree(&real);
            } else {
                check(0, "load scifnt.sfd");
            }
            if (Text_FontLoad("fonts\\console.sfd", 0x20, &real)) {
                check(real.count > 0, "load console.sfd");
                Text_FontFree(&real);
            } else {
                check(0, "load console.sfd");
            }
            Resource_Shutdown();
        }
    }

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
