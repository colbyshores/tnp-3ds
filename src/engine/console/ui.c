/*
 * ui.c — see ui.h. The ring is 256 rows x 64 columns (63-char wrap); control
 * bytes <= 0x1f are dropped. Output/input text is C-string terminated in each
 * row; unused cells are spaces.
 *
 * Provenance: spec-derived (GPL v2 posture), see ui.h.
 */
#include "ui.h"

#include <string.h>

static char g_rows[CONUI_ROWS][CONUI_COLS + 1];
static int  g_first;          /* oldest retained row */
static int  g_count;          /* retained rows, 0..CONUI_ROWS */
static int  g_col;            /* write column in the current row */
static int  g_just_wrapped;   /* a 63-column wrap just advanced the row */
static int  g_row;            /* current write row */
static int  g_open;

static char g_input[CONUI_LINE_MAX];
static int  g_inlen;
static char g_hist[CONUI_HISTORY][CONUI_LINE_MAX];
static int  g_hist_count, g_hist_pos;
static int  g_submitted;
static char g_submit[CONUI_LINE_MAX];

static TextFont g_font;
static int      g_font_ok;

static void ui_clear_row(int row)
{
    int i;
    for (i = 0; i < CONUI_COLS; i++)
        g_rows[row][i] = ' ';
    g_rows[row][CONUI_COLS] = '\0';
}

static void ui_newline(void)
{
    g_rows[g_row][g_col] = '\0';
    g_just_wrapped = 0;
    g_row = (g_row + 1) % CONUI_ROWS;
    g_col = 0;
    ui_clear_row(g_row);
    if (g_count < CONUI_ROWS)
        g_count++;
    else
        g_first = (g_first + 1) % CONUI_ROWS;
}

void ConsoleUI_Init(void)
{
    int i;
    for (i = 0; i < CONUI_ROWS; i++)
        ui_clear_row(i);
    g_first = 0;
    g_row = 0;
    g_col = 0;
    g_count = 1;                 /* the initial empty row is a visible line */
    g_just_wrapped = 0;
    g_open = 0;
    g_input[0] = '\0';
    g_inlen = 0;
    g_hist_count = 0;
    g_hist_pos = 0;
    g_submitted = 0;
    g_submit[0] = '\0';
    if (g_font_ok) {
        Text_FontFree(&g_font);
        g_font_ok = 0;
    }
    g_font_ok = Text_FontLoad("fonts\\console.sfd", 0x20, &g_font);
}

void ConsoleUI_Shutdown(void)
{
    if (g_font_ok) {
        Text_FontFree(&g_font);
        g_font_ok = 0;
    }
    g_open = 0;
}

void ConsoleUI_Clear(void)
{
    int i;
    for (i = 0; i < CONUI_ROWS; i++)
        ui_clear_row(i);
    g_first = 0;
    g_row = 0;
    g_col = 0;
    g_count = 1;
    g_just_wrapped = 0;
}

void ConsoleUI_Write(const char *text)
{
    if (text == NULL)
        return;
    for (; *text != '\0'; text++) {
        unsigned char c = (unsigned char)*text;
        if (c == '\n') {
            if (g_just_wrapped) {
                g_just_wrapped = 0;   /* the wrap already started this line */
            } else {
                ui_newline();
            }
            continue;
        }
        if (c < 0x20)              /* control bytes dropped (console §3) */
            continue;
        g_rows[g_row][g_col] = (char)c;
        g_col++;
        g_just_wrapped = 0;
        if (g_col >= CONUI_WRAP) { /* wrap at 63 columns */
            g_rows[g_row][g_col] = '\0';
            ui_newline();
            g_just_wrapped = 1;
        }
    }
    g_rows[g_row][g_col] = '\0';
}

int ConsoleUI_IsOpen(void) { return g_open; }
void ConsoleUI_Open(void) { g_open = 1; }
void ConsoleUI_Close(void) { g_open = 0; }
void ConsoleUI_Toggle(void) { g_open = !g_open; }

const TextFont *ConsoleUI_Font(void) { return g_font_ok ? &g_font : NULL; }
const char *ConsoleUI_InputLine(void) { return g_input; }

int ConsoleUI_LineCount(void) { return g_count; }

const char *ConsoleUI_Line(int index)
{
    if (index < 0 || index >= g_count)
        return "";
    return g_rows[(g_first + index) % CONUI_ROWS];
}

static void ui_hist_push(const char *line)
{
    if (line[0] == '\0')
        return;
    if (g_hist_count < CONUI_HISTORY) {
        strncpy(g_hist[g_hist_count], line, CONUI_LINE_MAX - 1);
        g_hist[g_hist_count][CONUI_LINE_MAX - 1] = '\0';
        g_hist_count++;
    } else {
        int i;
        for (i = 1; i < CONUI_HISTORY; i++)
            memcpy(g_hist[i - 1], g_hist[i], CONUI_LINE_MAX);
        strncpy(g_hist[CONUI_HISTORY - 1], line, CONUI_LINE_MAX - 1);
        g_hist[CONUI_HISTORY - 1][CONUI_LINE_MAX - 1] = '\0';
    }
    g_hist_pos = g_hist_count;
}

int ConsoleUI_KeyChar(int ch)
{
    if (ch < 0x20 || ch > 0x7e)
        return 0;
    if (g_inlen + 1 >= CONUI_LINE_MAX)
        return 0;
    g_input[g_inlen++] = (char)ch;
    g_input[g_inlen] = '\0';
    return 1;
}

int ConsoleUI_KeyBackspace(void)
{
    if (g_inlen <= 0)
        return 0;
    g_inlen--;
    g_input[g_inlen] = '\0';
    return 1;
}

int ConsoleUI_KeyEnter(void)
{
    if (g_inlen <= 0)
        return 0;
    g_input[g_inlen] = '\0';
    ui_hist_push(g_input);
    ConsoleUI_Write("> ");
    ConsoleUI_Write(g_input);
    ConsoleUI_Write("\n");
    strncpy(g_submit, g_input, CONUI_LINE_MAX - 1);
    g_submit[CONUI_LINE_MAX - 1] = '\0';
    g_submitted = 1;
    g_inlen = 0;
    g_input[0] = '\0';
    return 1;
}

int ConsoleUI_KeyHistory(int up)
{
    if (g_hist_count <= 0)
        return 0;
    if (up) {
        if (g_hist_pos > 0)
            g_hist_pos--;
    } else {
        if (g_hist_pos < g_hist_count)
            g_hist_pos++;
    }
    if (g_hist_pos >= g_hist_count) {
        g_input[0] = '\0';
        g_inlen = 0;
    } else {
        strncpy(g_input, g_hist[g_hist_pos], CONUI_LINE_MAX - 1);
        g_input[CONUI_LINE_MAX - 1] = '\0';
        g_inlen = (int)strlen(g_input);
    }
    return 1;
}

int ConsoleUI_TakeLine(char *out, size_t cap)
{
    if (!g_submitted || out == NULL || cap == 0)
        return 0;
    strncpy(out, g_submit, cap - 1);
    out[cap - 1] = '\0';
    g_submitted = 0;
    g_submit[0] = '\0';
    return 1;
}

int ConsoleUI_Draw(uint8_t *fb, int w, int h, const TextFont *font,
                   int backdrop, int ink)
{
    const TextFont *f = font;
    int lh = (f != NULL && f->lineHeight > 0) ? f->lineHeight : 8;
    int panel_h = h * 2 / 3;
    int max_lines, start, i, y, prompt_y, drawn = 0;
    char prompt[CONUI_LINE_MAX + 4];

    if (fb == NULL || w <= 0 || h <= 0)
        return 0;
    if (panel_h < lh * 2)
        panel_h = h;
    if (panel_h > h)
        panel_h = h;
    for (y = 0; y < panel_h; y++) {
        int x;
        for (x = 0; x < w; x++)
            fb[y * w + x] = (uint8_t)backdrop;
    }
    if (f == NULL || f->count == 0)
        return 0;

    /* Reserve the last panel line for the input prompt; clamp both so a tiny
     * panel cannot draw the prompt below its backdrop. */
    prompt_y = panel_h - lh;
    if (prompt_y < 0)
        prompt_y = 0;
    max_lines = (prompt_y - 2) / lh;
    if (max_lines < 0)
        max_lines = 0;
    start = g_count > max_lines ? g_count - max_lines : 0;
    y = 2;
    for (i = start; i < g_count && i < start + max_lines; i++) {
        drawn += Text_Draw(fb, w, h, 4, y, ConsoleUI_Line(i), f, ink);
        y += lh;
    }
    prompt[0] = '>';
    prompt[1] = ' ';
    strncpy(prompt + 2, g_input, sizeof(prompt) - 3);
    prompt[sizeof(prompt) - 1] = '\0';
    drawn += Text_Draw(fb, w, h, 4, prompt_y, prompt, f, ink);
    return drawn;
}
