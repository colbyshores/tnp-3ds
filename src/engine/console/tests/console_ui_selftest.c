/* console_ui_selftest.c — ring/wrap/input/history/draw (synthetic font).
 * Provenance: original. */
#include "console/ui.h"
#include "text/text.h"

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

static void put32(uint8_t *p, int32_t v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);p[2]=(uint8_t)(v>>16);p[3]=(uint8_t)(v>>24);}
static void put16(uint8_t *p, int v){p[0]=(uint8_t)v;p[1]=(uint8_t)(v>>8);}

int main(void)
{
    uint8_t blob[4 + 4 * 4 + 4 * (8 + 4)];
    uint8_t fb[80 * 60];
    char line[CONUI_LINE_MAX];
    TextFont f;
    int i, off;

    put32(blob, 4);
    for (i = 0; i < 4; i++) put32(blob + 4 + 4 * i, 20 + i * 12);
    for (i = 0; i < 4; i++) {
        off = 20 + i * 12;
        put16(blob + off, 2); put16(blob + off + 2, 2);
        put16(blob + off + 4, 0); put16(blob + off + 6, 0);
        blob[off+8]=1; blob[off+9]=0; blob[off+10]=0; blob[off+11]=1;
    }
    check(Text_FontFromSFD(blob, sizeof(blob), 'a', &f), "synthetic draw font");

    ConsoleUI_Init();
    check(!ConsoleUI_IsOpen(), "closed initially");
    ConsoleUI_Toggle();
    check(ConsoleUI_IsOpen(), "toggle opens");
    ConsoleUI_Close();

    ConsoleUI_Clear();
    ConsoleUI_Write("hello\nworld\n");
    check(ConsoleUI_LineCount() >= 2 && strcmp(ConsoleUI_Line(0), "hello") == 0 &&
          strcmp(ConsoleUI_Line(1), "world") == 0, "write splits lines");

    ConsoleUI_Clear();
    ConsoleUI_Write("abc\x01" "de\r\n");   /* 0x01 and \r dropped */
    check(strcmp(ConsoleUI_Line(0), "abcde") == 0, "control bytes dropped");

    ConsoleUI_Clear();
    for (i = 0; i < 70; i++) ConsoleUI_KeyChar(0); /* no-op */
    {
        char big[71];
        for (i = 0; i < 70; i++) big[i] = 'a';
        big[70] = '\0';
        ConsoleUI_Write(big);
    }
    check(strlen(ConsoleUI_Line(0)) == 63, "wrap at 63 columns");
    check(ConsoleUI_LineCount() >= 2 && strlen(ConsoleUI_Line(1)) == 7,
          "remainder on the next row");

    ConsoleUI_Clear();
    {
        char exact[65];
        for (i = 0; i < 63; i++) exact[i] = 'b';
        exact[63] = '\n';
        exact[64] = '\0';
        ConsoleUI_Write(exact);
        check(ConsoleUI_LineCount() == 2 && strlen(ConsoleUI_Line(0)) == 63 &&
              ConsoleUI_Line(1)[0] == '\0',
              "63 chars + newline does not add a blank row");
    }

    /* ring rollover: 300 one-line writes retain the newest 256 rows */
    ConsoleUI_Clear();
    {
        char msg[16];
        int found = 0;
        for (i = 0; i < 300; i++) {
            snprintf(msg, sizeof(msg), "L%d\n", i);
            ConsoleUI_Write(msg);
        }
        for (i = 0; i < ConsoleUI_LineCount(); i++)
            if (strcmp(ConsoleUI_Line(i), "L299") == 0)
                found = 1;
        check(ConsoleUI_LineCount() == 256 && found,
              "ring rollover keeps the newest 256 rows");
    }

    /* input + submit */
    ConsoleUI_KeyChar('e'); ConsoleUI_KeyChar('c'); ConsoleUI_KeyChar('h'); ConsoleUI_KeyChar('o');
    check(strcmp(ConsoleUI_InputLine(), "echo") == 0, "input line");
    ConsoleUI_KeyBackspace();
    check(strcmp(ConsoleUI_InputLine(), "ech") == 0, "backspace");
    ConsoleUI_KeyChar('o');
    check(ConsoleUI_KeyEnter() == 1, "enter submits");
    check(ConsoleUI_TakeLine(line, sizeof(line)) == 1 && strcmp(line, "echo") == 0,
          "submitted line returned");
    check(ConsoleUI_TakeLine(line, sizeof(line)) == 0, "line consumed once");
    check(strcmp(ConsoleUI_InputLine(), "") == 0, "input cleared after submit");

    /* history */
    ConsoleUI_KeyChar('o'); ConsoleUI_KeyChar('n'); ConsoleUI_KeyChar('e');
    ConsoleUI_KeyEnter();
    ConsoleUI_KeyChar('t'); ConsoleUI_KeyChar('w'); ConsoleUI_KeyChar('o');
    ConsoleUI_KeyEnter();
    ConsoleUI_TakeLine(line, sizeof(line));
    ConsoleUI_TakeLine(line, sizeof(line));
    ConsoleUI_KeyHistory(1);
    check(strcmp(ConsoleUI_InputLine(), "two") == 0, "history up recalls two");
    ConsoleUI_KeyHistory(1);
    check(strcmp(ConsoleUI_InputLine(), "one") == 0, "history up recalls one");
    ConsoleUI_KeyHistory(0);
    check(strcmp(ConsoleUI_InputLine(), "two") == 0, "history down returns");
    ConsoleUI_KeyHistory(0);
    check(strcmp(ConsoleUI_InputLine(), "") == 0, "history down clears at the end");

    /* draw */
    memset(fb, 0x7f, sizeof(fb));
    check(ConsoleUI_Draw(fb, 80, 60, &f, 3, 9) > 0, "draw writes text");
    check(fb[0] == 3, "panel backdrop drawn");
    check(fb[(60 - 1) * 80] == 0x7f, "rows below the panel untouched");
    check(ConsoleUI_Draw(NULL, 80, 60, &f, 3, 9) == 0, "NULL fb no-op");

    ConsoleUI_Shutdown();
    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
