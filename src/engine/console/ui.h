/*
 * ui.h — the console's 256x64 character ring and overlay renderer (subsystem
 * 11's UI model, console-config.md §3).
 *
 * Pinned model:
 *   - CON_Init's output model is 256 rows x 64 columns (the retail 16384-byte
 *     ring; this lane stores 256 NUL-terminated 64-column rows instead of the
 *     literal byte buffer). Wrap is at 63 columns and control bytes <= 0x1f are
 *     dropped on write.
 *   - a separate input-history ring (the note records 32 x 256 B), recalled with
 *     Up/Down.
 *   - text is drawn with fonts/console.sfd; this lane loads it best-effort and
 *     also accepts a caller font (tests/headless). The backdrop is a solid
 *     palette index (the retail console background art is not reproduced).
 *
 * This lane is PAL-free: key events are delivered as characters/actions by the
 * engine's input pump, and drawing takes an indexed-8 framebuffer. The engine
 * toggles it with the retail backquote key (PAL_KEY_BACKQUOTE) and routes the
 * submitted line through Console_StuffCmd(..., from_user=1).
 *
 * Provenance: spec-derived (GPL v2 posture), from console-config.md.
 */
#ifndef TNP_CONSOLE_UI_H
#define TNP_CONSOLE_UI_H

#include <stddef.h>
#include "text/text.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CONUI_ROWS       256
#define CONUI_COLS       64
#define CONUI_WRAP       63
#define CONUI_LINE_MAX   256
#define CONUI_HISTORY    32

void ConsoleUI_Init(void);       /* reset; loads console.sfd best-effort */
void ConsoleUI_Shutdown(void);

void ConsoleUI_Write(const char *text);   /* ring output, '\n' aware */
void ConsoleUI_Clear(void);

int  ConsoleUI_IsOpen(void);
void ConsoleUI_Open(void);
void ConsoleUI_Close(void);
void ConsoleUI_Toggle(void);

/* Key events. Return 1 when the event consumed/changed state. */
int  ConsoleUI_KeyChar(int ch);
int  ConsoleUI_KeyEnter(void);
int  ConsoleUI_KeyBackspace(void);
int  ConsoleUI_KeyHistory(int up);

/* Pop the submitted command line (empty buffer afterwards). Returns 1 when a
 * line was submitted since the last call. */
int  ConsoleUI_TakeLine(char *out, size_t cap);

/* Last N visible lines, for tests/introspection. Returns the line text ("" when
 * index is out of range). index 0 is the oldest of the retained lines. */
int         ConsoleUI_LineCount(void);
const char *ConsoleUI_Line(int index);
const char *ConsoleUI_InputLine(void);

/* Draw the panel over the framebuffer: a filled backdrop, the last visible
 * output lines, and the "> input" line (the caller passes ConsoleUI_Font()).
 * A NULL font draws the backdrop only and returns 0; the return counts text
 * pixels, not the backdrop. Never writes outside [0,w)x[0,h). */
int  ConsoleUI_Draw(uint8_t *fb, int w, int h, const TextFont *font,
                    int backdrop, int ink);

const TextFont *ConsoleUI_Font(void);   /* loaded console.sfd, or NULL */

#ifdef __cplusplus
}
#endif

#endif /* TNP_CONSOLE_UI_H */
