/*
 * pal_n3ds.c — Nintendo 3DS (libctru) backend of pal.h: core, memory, time, video,
 * input, files, and the absent subsystems (CD, DirectPlay). Sound and music live in
 * pal_n3ds_audio.c, movies in pal_n3ds_avi.c.
 *
 * Provenance: original code for this port; no retail counterpart.
 *
 * DECISIONS (PROJECT-SPEC §4.1)
 *   Resolution  The engine draws its native 320x200 INDEX8 frame; the present scales
 *               it to the full 400x240 top screen (x1.25, x1.2, nearest). That is
 *               within 4% of uniform, fills the screen, and keeps every pinned HUD
 *               coordinate valid.
 *   Colour      Palette lookup to RGB565 at present time, so palette effects cost
 *               nothing in the renderer.
 *   CD audio    Dropped: the console has no drive. Music is the MIDI path only.
 *   Cutscenes   The game's own AVI files, from sdmc:/3ds/tnp/AVIS (pal_n3ds_avi.c).
 *   Networking  pal_n3ds_net.c; the original's own transport does not exist (its UDP calls fail cleanly).
 *   Assets      Read from sdmc:/3ds/tnp/, or from the program itself when it was built with them (make cia, main_n3ds.c).
 */
#include <3ds.h>
#include <dirent.h>
#include <malloc.h>
#include <signal.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../pal.h"
#include "../common/jobs.h"
#include "pal_n3ds_net.h"
#include "pal_n3ds_audio.h"
#include "pal_n3ds_gpu.h"

#define N3DS_ROOT "sdmc:/3ds/tnp/"
#define TOP_W 400
#define TOP_H 240

/* ---- log ---------------------------------------------------------------- *
 * PAL_Log only copies the line into memory (logbuf.h); a thread of its own puts it on the card,
 * so the game never waits for an SD write. That happens
 *   - every ten seconds while there is anything to write (LOG_EVERY), also when the game hangs,
 *   - as soon as that thread gets to run, which is ahead of the game, for a line that reports a
 *     failure and when a buffer is half full,
 *   - before the call returns, in PAL_FatalError, PAL_Shutdown, exit() and abort().
 * A write that fails is tried again with the next; meanwhile lines pile up, and when there is
 * no room left they are counted instead, and the count is logged.
 * A crash: log_crash is installed as the process's exception handler, log file or not. It runs
 * on its own stack, writes what the buffers hold plus a line with the fault and its addresses,
 * and passes on to the system's error screen. It uses the FS service directly, no libc, since
 * the fault may have come from inside it. Should the console's firmware not deliver exceptions
 * to the process (thread.h: it depends on how the kernel was started), the last ten seconds are
 * lost, except for reported failures. Every line also goes to the debugger as it is made.
 */
#include "logbuf.h"
#include "pace.h"
static struct {
    Handle       file;
    volatile int up;                    /* there is a file; changes under `card` */
    LightLock    text, card;            /* `b`; the file and the half on its way there */
    LightEvent   wake;
    Thread       thread;
    volatile int quit;
    LogBuf       b;
} g_log;

/* Write out what there is. 0 = no file, or it did not take everything; that stays in memory. */
static int log_flush(void)
{
    int half, ok = 1, i;

    LightLock_Lock(&g_log.card);
    ok = g_log.up;
    for (i = 0; ok && i < 2; i++) {     /* what was left over, then the new lines */
        u32 n, wrote = 0;

        LightLock_Lock(&g_log.text);
        half = logbuf_take(&g_log.b);
        n = half < 0 ? 0 : g_log.b.used[half];
        LightLock_Unlock(&g_log.text);
        if (n == 0)
            break;
        if (R_FAILED(FSFILE_Write(g_log.file, &wrote, g_log.b.at, g_log.b.buf[half], n,
                                  FS_WRITE_FLUSH)))
            wrote = 0;
        LightLock_Lock(&g_log.text);
        logbuf_wrote(&g_log.b, half, wrote);
        LightLock_Unlock(&g_log.text);
        ok = wrote >= n;
    }
    LightLock_Unlock(&g_log.card);
    return ok;
}

/* A lock for a dying process: whoever has it gets a fifth of a second to finish. If it is not
 * free then, its owner is the thread that crashed, or stuck; go on without. */
static void log_seize(LightLock *lock)
{
    int i;

    for (i = 0; i < 40 && LightLock_TryLock(lock) != 0; i++)
        svcSleepThread(5000000LL);
}

/* The last write: everything in memory, then `line`. The locks are not given back. (If a write
 * was under way after all, this repeats it: same bytes, same place.) */
static void log_die(const char *line, u32 n)
{
    u64 at;
    u32 wrote;
    int i;

    log_seize(&g_log.card);
    log_seize(&g_log.text);
    if (!g_log.up)
        return;
    at = g_log.b.at;
    for (i = 1; i >= 0; i--) {          /* the older half first */
        const int half = g_log.b.now ^ i;

        if (g_log.b.used[half] != 0 &&
            R_SUCCEEDED(FSFILE_Write(g_log.file, &wrote, at, g_log.b.buf[half],
                                     g_log.b.used[half], FS_WRITE_FLUSH)))
            at += wrote;
    }
    if (n != 0)
        FSFILE_Write(g_log.file, &wrote, at, line, n, FS_WRITE_FLUSH);
}

/* Seldom: a card that is written to every second stops now and then to put itself in order, 0.7 to 3.8 s on the one
 * measured, and the game's next read waits for that. What a crash leaves in memory is written by its handler. */
#define LOG_EVERY 10000000000LL           /* ns */
static void log_writer(void *arg)
{
    (void)arg;
    while (!g_log.quit) {
        LightEvent_WaitTimeout(&g_log.wake, LOG_EVERY);
        (void)log_flush();
    }
}

static int log_urgent(const char *msg)
{
    static const char *const word[] = { "fail", "error", "fault", "fatal", "out of memory",
                                        "cannot", "refused" };
    size_t i, n;

    for (; *msg != '\0'; msg++)
        for (i = 0; i < sizeof word / sizeof word[0]; i++) {
            n = strlen(word[i]);
            if ((*msg | 32) == word[i][0] && strncasecmp(msg, word[i], n) == 0)
                return 1;
        }
    return 0;
}

static void log_append(const char *msg, u32 n)
{
    int full = 0, stuck = 0;

    while (g_log.up) {
        int added;

        LightLock_Lock(&g_log.text);
        added = logbuf_add(&g_log.b, msg, n);
        if (added)
            full = g_log.b.used[g_log.b.now] > LOG_BYTES / 2;
        else if (stuck)
            g_log.b.lost++;             /* the card does not take it, and there is no room */
        LightLock_Unlock(&g_log.text);
        if (added || stuck)
            break;
        stuck = !log_flush();           /* the writer is behind; even a failed one may free a half */
    }
    if (full)
        LightEvent_Signal(&g_log.wake);
}

static char *put_hex(char *p, const char *name, u32 v)
{
    int i;

    while (*name != '\0')
        *p++ = *name++;
    for (i = 28; i >= 0; i -= 4)
        *p++ = "0123456789abcdef"[(v >> i) & 15];
    return p;
}

/* svc-level code only: see above. Does not return. */
static void log_crash(ERRF_ExceptionInfo *e, CpuRegisters *r)
{
    static char line[160];
    char       *p = line;

    p = put_hex(p, "CRASH: type ", (u32)e->type);
    p = put_hex(p, " pc ", r->pc);
    p = put_hex(p, " lr ", r->lr);
    p = put_hex(p, " sp ", r->sp);
    p = put_hex(p, " far ", e->far);
    p = put_hex(p, " fsr ", e->fsr);
    *p++ = '\n';
    log_die(line, (u32)(p - line));
    ERRF_ExceptionHandler(e, r);
}

static void log_close(void)
{
    if (!g_log.up)
        return;
    g_log.quit = 1;
    LightEvent_Signal(&g_log.wake);
    if (g_log.thread != NULL) {
        threadJoin(g_log.thread, U64_MAX);
        threadFree(g_log.thread);
        g_log.thread = NULL;
    }
    (void)log_flush();
    LightLock_Lock(&g_log.card);        /* nobody is writing; who comes later finds it shut */
    g_log.up = 0;
    FSFILE_Close(g_log.file);
    LightLock_Unlock(&g_log.card);
}

static void log_abort(int sig) { (void)sig; log_die(NULL, 0); }

static void log_open(void)
{
    static u8                 stack[8192] __attribute__((aligned(8)));
    static ERRF_ExceptionData data;
    static int                hooked;
    s32                       prio = 0x30;

    memset(&g_log, 0, sizeof g_log);
    LightLock_Init(&g_log.text);
    LightLock_Init(&g_log.card);
    LightEvent_Init(&g_log.wake, RESET_ONESHOT);
    threadOnException(log_crash, stack + sizeof stack, &data);
    signal(SIGABRT, log_abort);
    if (!hooked)
        atexit(log_close);
    hooked = 1;
    if (R_FAILED(FSUSER_OpenFileDirectly(&g_log.file, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
                                         fsMakePath(PATH_ASCII, "/3ds/tnp/tnp.log"),
                                         FS_OPEN_WRITE | FS_OPEN_CREATE, 0)))
        return;                         /* the debugger still gets every line */
    FSFILE_SetSize(g_log.file, 0);
    g_log.up = 1;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    /* Ahead of the game: it hands the write to the FS service and sleeps until it is done. */
    g_log.thread = threadCreate(log_writer, NULL, 4096, prio - 1, -2, false);
}

/* ---- the second core ----------------------------------------------------- */

/*
 * An Old 3DS lends a program part of the system's core, once it asks (APT); the system keeps the
 * rest and comes first. The helper there turns the picture into the panel's colours while the game
 * is at the next frame, and draws (PAL_Jobs_*). Without it, everything is done here as before.
 */
static Thread g_helper;
int N3ds_SecondCore;

/* The system's file service lives on that core as well. Measured on an Old 3DS: with 80 % lent to us a request to
 * the card takes 26 ms, with 30 % 11. So whoever reads a lot between two pictures, as when a level is loaded, gives
 * the share back until the next one. All of this, and so PAL_FS_Read, is for the thread that runs the game. */
#define SHARE_READING 30u
#define SHARE_NET     45u               /* pal_n3ds_net.c */
static struct { u32 share, alone; int requests, less; } g_core;      /* alone: without a network */

static void reading(void)
{
    if (N3ds_SecondCore && !g_core.less && g_core.share > SHARE_READING && ++g_core.requests % 3 == 0)
        g_core.less = R_SUCCEEDED(APT_SetAppCpuTimeLimit(SHARE_READING));
}

static void reading_over(void)
{
    if (g_core.less && R_SUCCEEDED(APT_SetAppCpuTimeLimit(g_core.share)))
        g_core.less = 0;                  /* else again with the next picture */
    g_core.requests = 0;
}

void N3ds_NetShare(int on)
{
    if (!N3ds_SecondCore)
        return;
    g_core.share = on && g_core.alone > SHARE_NET ? SHARE_NET : g_core.alone;
    g_core.less = 0;
    if (R_FAILED(APT_SetAppCpuTimeLimit(g_core.share)))
        PAL_Log("PAL: the second core's share stays as it is");
}

static void helper_main(void *arg) { (void)arg; jobs_run(); }

static void helper_start(void)
{
    static const u32 share[] = { 80, 50, 30 };   /* percent; what a launcher allows differs */
    char   line[96];
    size_t i;

    for (i = 0; i < sizeof share / sizeof share[0]; i++)
        if (R_SUCCEEDED(APT_SetAppCpuTimeLimit(share[i])))
            break;
    if (i < sizeof share / sizeof share[0]) {
        N3ds_SecondCore = 1;
        g_core.share = g_core.alone = share[i];
        jobs_start();
        g_helper = threadCreate(helper_main, NULL, 128 * 1024, 0x30, 1, false);     /* the walk through the BSP goes deep */
        if (g_helper == NULL)
            jobs_quit();
    }
    snprintf(line, sizeof line, "PAL: second core %s%lu%%", g_helper != NULL ? "" : "not to be had, ",
             g_helper != NULL ? share[i] : 0);
    PAL_Log(line);
}

static void helper_stop(void)
{
    if (g_helper == NULL)
        return;
    jobs_wait();
    jobs_quit();
    threadJoin(g_helper, U64_MAX);       /* its stack goes next; it has nothing left to do */
    threadFree(g_helper);
    g_helper = NULL;
}

/* ---- the top screen's buffers and refreshes (pace.h) ---- */

static struct {
    LightLock  lock;
    LightEvent room;                     /* a ready picture has been sent */
    Pace       pace;
    u16       *buffer[3], *right[3];     /* for both eyes or the left, and for the right */
    int        kind[3];                  /* N3DS_FLAT and so on */
    int        newest;                   /* the last one that was finished, -1 = none */
    unsigned   bank;                     /* the system keeps two; it is given the other one each time */
    int        up;
} top;

/* Measured on an Old 3DS: the graphics service takes 0.8 to 2 ms for one of these, however little it is, and several
 * times that when the game keeps its core busy; the kernel itself 0.01 to 0.07 ms, up to all of the memory. The
 * second way is open to programs that Luma's loader has started (it has the port hb:ldr), and to the installed game, whose
 * app.rsf asks for that call. */
static int g_direct;

static void flush_open(void)
{
    Handle h;

    if (!envIsHomebrew()) {
        g_direct = 1;
        return;
    }
    g_direct = R_SUCCEEDED(svcConnectToPort(&h, "hb:ldr"));
    if (g_direct)
        svcCloseHandle(h);
}

void n3ds_flush(const void *p, u32 size)
{
    if (!g_direct || R_FAILED(svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)p, size)))
        GSPGPU_FlushDataCache(p, size);
}

/* The mode gfxPresentFramebuffer uses for a buffer in linear memory without the 3D effect. */
#define TOP_MODE (GSP_RGB565_OES | BIT(6) | BIT(8))
#define TOP_MODE_DEEP (GSP_RGB565_OES | BIT(5) | BIT(8))         /* and with it */
#define TOP_MODE_WIDE (GSP_RGB565_OES | BIT(8))                  /* and after gfxSetWide: 800 lines of half the height */

/* With top.lock held. */
static void top_send(int i)
{
    static const u32 mode[] = { [N3DS_FLAT] = TOP_MODE, [N3DS_DEEP] = TOP_MODE_DEEP, [N3DS_WIDE] = TOP_MODE_WIDE };

    top.bank ^= 1u;
    gspPresentBuffer(GSP_SCREEN_TOP, top.bank, top.buffer[i], top.kind[i] == N3DS_DEEP ? top.right[i] : top.buffer[i],
                     TOP_H * sizeof (u16), mode[top.kind[i]]);
}

/* In libctru's event thread, at every refresh. */
static void on_refresh(void *unused)
{
    int i;

    (void)unused;
    LightLock_Lock(&top.lock);
    i = top.up ? pace_refresh(&top.pace, gspIsPresentPending(GSP_SCREEN_TOP)) : -1;
    if (i >= 0)
        top_send(i);
    LightLock_Unlock(&top.lock);
    if (i >= 0)
        LightEvent_Signal(&top.room);
}

static void top_open(void)
{
    int i;

    LightLock_Init(&top.lock);
    LightEvent_Init(&top.room, RESET_ONESHOT);
    /* Our own three, each with room for the right eye's picture right behind the left one's: the chip copies both at once.
     * (libctru's two are not used for the top screen.) */
    for (i = 0; i < 3; i++) {
        top.buffer[i] = (u16 *)linearAlloc(2u * TOP_W * TOP_H * sizeof (u16));
        if (top.buffer[i] == NULL)
            svcBreak(USERBREAK_PANIC);   /* the first thing taken of 14 MB */
        memset(top.buffer[i], 0, 2u * TOP_W * TOP_H * sizeof (u16));
        n3ds_flush(top.buffer[i], 2u * TOP_W * TOP_H * sizeof (u16));
        top.right[i] = top.buffer[i] + TOP_W * TOP_H;
    }
}

/* After consoleInit, which swaps the buffers of both screens once more: the second one is on. */
static void top_start(void)
{
    pace_init(&top.pace, 0u, -1);
    top.bank = 0u;
    top.newest = -1;
    top.up = 1;
    gspSetEventCallback(GSPGPU_EVENT_VBlank0, on_refresh, NULL, false);
}

/* No more pictures. A callback may be under way: it finds top.up, or is done before the lock is ours. */
static void top_stop(void)
{
    gspSetEventCallback(GSPGPU_EVENT_VBlank0, NULL, NULL, false);
    LightLock_Lock(&top.lock);
    top.up = 0;
    LightLock_Unlock(&top.lock);
}

/* The HOME menu, the keyboard or sleep is over: both screens are told again what to show. citro3d comes back first and
 * takes the refresh for itself (C3Di_AptEventHook): without that handler no picture would be shown any more. */
static void top_back(void)
{
    int i;

    if (top.up)
        gspSetEventCallback(GSPGPU_EVENT_VBlank0, on_refresh, NULL, false);
    LightLock_Lock(&top.lock);
    i = top.up ? pace_back(&top.pace) : -1;
    if (i >= 0)
        top_send(i);
    LightLock_Unlock(&top.lock);
    if (i >= 0)
        gfxScreenSwapBuffers(GFX_BOTTOM, false);
}

void PAL_Video_SetPace(int refreshes)
{
    char line[96];

    LightLock_Lock(&top.lock);
    top.pace.period = refreshes > 0 ? (unsigned)refreshes : 0u;
    LightLock_Unlock(&top.lock);
    if (refreshes > 1)
        snprintf(line, sizeof line, "PAL: a picture stays for %d refreshes, %d a second at most",
                 refreshes, 60 / refreshes);
    else
        snprintf(line, sizeof line, "PAL: pictures as fast as they come, the game does not wait");
    PAL_Log(line);
}

/* With a pace the game must not get further ahead than one finished picture. Only the thread that
 * runs the game waits here; what is to be waited for comes with a refresh, so 0.1 s without any means
 * that there are none (the system has the screens), and then it goes on. */
static void top_wait(void)
{
    const u64 from = svcGetSystemTick();
    int       full = 1;

    while (full) {
        LightLock_Lock(&top.lock);
        full = top.pace.period > 1u && pace_full(&top.pace);
        LightLock_Unlock(&top.lock);
        if (full && LightEvent_WaitTimeout(&top.room, 100000000LL) != 0) {
            if (svcGetSystemTick() - from > SYSCLOCK_ARM11 / 12)
                break;
            svcSleepThread(100000LL);     /* it can say so at once, see n3ds_gpu_idle */
        }
    }
}

/* ---- the system's keyboard beside a game that goes on -------------------------- */

/*
 * The keyboard is a program of the system's (an applet). Whoever calls it is stopped until it is closed, gives up the right to
 * the chip and gets it back afterwards (aptLaunchLibraryApplet). A network game cannot stand still for that, least of all at
 * the host. So a thread of its own makes the call, and the one that runs the game goes on without a picture (`away`): it must
 * not touch the chip, nor wait for a refresh or call aptMainLoop, whose messages the other thread is waiting for.
 *
 * The thread comes after the game's: all it does itself is to turn the last picture into the keyboard's background (libctru,
 * some 700 KB byte by byte), and the game sleeps in every frame (away_turn). The keyboard lives on the second core, of which we
 * lent ourselves a part; it gets most of that back (g_core), since nothing is drawn.
 *
 * HOME closes the keyboard, as in other programs, and the next aptMainLoop goes there. The lid: the console sleeps, all of it.
 * POWER, or the system closing the program: the keyboard goes, and the game ends in order.
 */
static struct {
    Thread       thread;
    volatile int done;                    /* the thread's last word */
    int          away;                    /* only the game's thread asks */
    size_t       most;
    char         hint[65], text[3 * 65];
    int          with;
    u64          turn;
} board;
static int g_quit;
static void last_resort_start(void);
static void last_resort_stop(void);
static void last_resort_ending(void);

static void board_main(void *unused)
{
    SwkbdState state;

    (void)unused;
    swkbdInit(&state, SWKBD_TYPE_QWERTY, 2, (int)board.most);
    swkbdSetHintText(&state, board.hint);
    swkbdSetFeatures(&state, SWKBD_DARKEN_TOP_SCREEN | SWKBD_ALLOW_HOME | SWKBD_ALLOW_POWER);
    swkbdSetValidation(&state, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    swkbdSetButton(&state, SWKBD_BUTTON_RIGHT, "Send", true);
    board.with = (int)swkbdInputText(&state, board.text, sizeof board.text);     /* on_apt gives the screens back their pictures */
    __atomic_store_n(&board.done, 1, __ATOMIC_RELEASE);
}

void n3ds_board_wait(void)
{
    if (board.thread == NULL)
        return;
    threadJoin(board.thread, U64_MAX);
    threadFree(board.thread);
    board.thread = NULL;
}

/* A frame that nobody sees: the pace of those that are, and time for the threads behind this one. */
static void away_turn(void)
{
    const u64 each = (u64)SYSCLOCK_ARM11 / 60u * (top.pace.period > 1u ? top.pace.period : 1u), now = svcGetSystemTick();
    s64       left = (s64)(board.turn + each - now);

    board.turn = left > 0 ? board.turn + each : now;
    left = left > 0 ? left * 1000 / (SYSCLOCK_ARM11 / 1000000) : 0;
    svcSleepThread(left > 2000000LL ? left : 2000000LL);
}

int PAL_Video_Away(void) { return board.away; }

/* ---- core --------------------------------------------------------------- */

static int          g_up;
static u64          g_tick0;
static PrintConsole g_bottom;

pal_result PAL_Init(void)
{
    bool isNew = false;

    if (g_up)
        return PAL_OK;
    g_up = 1;
    g_tick0 = svcGetSystemTick();
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/tnp", 0777);
    log_open();
    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    flush_open();
    top_open();
    consoleInit(GFX_BOTTOM, &g_bottom);
    top_start();
    APT_CheckNew3DS(&isNew);
    if (isNew)
        osSetSpeedupEnable(true);        /* 804 MHz + L2 where the hardware has it */
    printf("Take No Prisoners\n%s 3DS\n", isNew ? "New" : "Old");
    {
        char line[96];

        snprintf(line, sizeof line, "PAL: %s 3DS, heap %lu KB, linear heap %lu KB", isNew ? "New" : "Old", envGetHeapSize() / 1024u,
                 envGetLinearHeapSize() / 1024u);
        PAL_Log(line);
    }
    gfxFlushBuffers();
    helper_start();
    last_resort_start();
    return PAL_OK;
}

void PAL_Shutdown(void)
{
    int i;

    last_resort_ending();
    PAL_UpdateDrop();
    last_resort_stop();
    n3ds_board_wait();
    PAL_Gpu_Close();                     /* nothing when the engine has done it; not so after a fatal error */
    helper_stop();
    if (g_up) {
        const Pace *p = &top.pace;
        char        line[128];

        top_stop();
        snprintf(line, sizeof line,
                 "PAL: pictures that stayed 1/2/3/more refreshes: %u/%u/%u/%u, %u not shown",
                 p->stayed[0], p->stayed[1], p->stayed[2], p->stayed[3], p->lost);
        PAL_Log(line);
    }
    log_close();
    if (g_up) {
        gfxExit();
        for (i = 0; i < 3; i++) {        /* one of them may have been on the screen until now */
            linearFree(top.buffer[i]);
            top.buffer[i] = top.right[i] = NULL;
        }
    }
    g_up = 0;
}

int PAL_QuitRequested(void) { return g_quit; }

void PAL_Log(const char *msg)
{
    u32 n;

    if (msg == NULL)
        return;
    n = (u32)strlen(msg);
    svcOutputDebugString(msg, (s32)n);
    log_append(msg, n);
    if (log_urgent(msg))
        LightEvent_Signal(&g_log.wake);
}

void PAL_FatalError(const char *msg)
{
    n3ds_board_wait();
    jobs_wait();
    PAL_Log(msg);
    (void)log_flush();
    printf("\nFATAL: %s\nPress START to exit.\n", msg != NULL ? msg : "?");
    gfxFlushBuffers();
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START)
            break;
        gspWaitForVBlank();
    }
    PAL_Shutdown();
    exit(1);
}

void *PAL_Mem_Alloc(size_t n)           { return calloc(1, n ? n : 1); }   /* contract: zeroed */
void *PAL_Mem_Realloc(void *p, size_t n) { return realloc(p, n); }
void  PAL_Mem_Free(void *p)             { free(p); }

double PAL_Time_Seconds(void)
{
    return (double)(svcGetSystemTick() - g_tick0) / (double)SYSCLOCK_ARM11;
}
int  PAL_Time_Milliseconds(void)        { return (int)(PAL_Time_Seconds() * 1000.0); }
void PAL_Time_Sleep(unsigned int ms)    { svcSleepThread((s64)ms * 1000000LL); }
/* Contract: the original compiler's generator, bit-identical on every platform. */
static uint32_t g_seed = 1;
void PAL_Srand(unsigned int seed)       { g_seed = seed; }
int  PAL_Rand(void)
{
    g_seed = g_seed * 0x343fdu + 0x269ec3u;
    return (int)((g_seed >> 16) & 0x7fffu);
}

/* VFP11 has no x87 precision/rounding split: single-precision arithmetic already
 * matches the 24-bit half of the original's render bracket. */
void PAL_FpuBeginRender(void) { }
void PAL_FpuEndRender(void)   { }

/* ---- video -------------------------------------------------------------- */

static struct {
    uint8_t *fb;
    int      w, h, gate;
    u16      pal[256];
    uint16_t srcx[TOP_W];               /* column map, rebuilt per source size */
    int      mapw;
} vid = { NULL, 0, 0, 1, {0}, {0}, 0 };

pal_result PAL_Video_Init(int width, int height, int fullscreen)
{
    int i;

    (void)fullscreen;
    jobs_wait();
    for (i = 0; i < 256; i++)            /* grey ramp until the game sets a palette */
        vid.pal[i] = (u16)((i >> 3) << 11 | (i >> 2) << 5 | i >> 3);
    if (width <= 0 || height <= 0 || PAL_Init() != PAL_OK)
        return PAL_ERROR;
    free(vid.fb);
    vid.fb = (uint8_t *)calloc((size_t)width, (size_t)height);
    if (vid.fb == NULL)
        return PAL_ERROR;
    vid.w = width;
    vid.h = height;
    return PAL_OK;
}

void PAL_Video_Shutdown(void) { jobs_wait(); free(vid.fb); vid.fb = NULL; }
void PAL_Video_Show(int visible) { (void)visible; }

int PAL_Video_ListModes(pal_mode *out, int max)
{
    if (out == NULL || max < 1)
        return 0;
    out[0].width = 320; out[0].height = 200; out[0].bpp = 8;
    return 1;
}
pal_result PAL_Video_SetMode(int i) { return i == 0 ? PAL_OK : PAL_ERROR; }

pal_result PAL_Video_GetFramebuffer(uint8_t **pixels, int *stride, int *height)
{
    if (vid.fb == NULL)
        return PAL_NOTREADY;
    jobs_wait();                   /* the last picture may still be on its way out */
    if (pixels != NULL) *pixels = vid.fb;
    if (stride != NULL) *stride = vid.w;
    if (height != NULL) *height = vid.h;
    return PAL_OK;
}

pal_result PAL_Video_SetPalette(const uint8_t *rgb)
{
    int i;
    if (rgb == NULL)
        return PAL_ERROR;
    jobs_wait();
    for (i = 0; i < 256; i++, rgb += 3)
        vid.pal[i] = (u16)(((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3));
    return PAL_OK;
}

/* The LCD is mounted sideways: framebuffer columns are screen rows, bottom first. The
 * picture is stretched to the panel by repeating pixels, so a screen column that shows the
 * same source column as its neighbour is copied from it. */
static void present_top(void)
{
    const uint8_t *src = vid.fb;
    const int      sw = vid.w, sh = vid.h;
    static u32     row[TOP_H];           /* source offset of output pixel i of a column */
    static int     rowh, roww;
    static int     sixes;                /* output pixels in groups of 6, each 5 rows on, see below */
    u16 *dst;
    int  x, i, buffer;

    if (src == NULL)
        return;
    LightLock_Lock(&top.lock);
    buffer = pace_take(&top.pace);
    LightLock_Unlock(&top.lock);
    dst = top.buffer[buffer];
    if (vid.mapw != sw) {
        for (x = 0; x < TOP_W; x++)
            vid.srcx[x] = (uint16_t)(x * sw / TOP_W);
        vid.mapw = sw;
    }
    if (rowh != sh || roww != sw) {
        const unsigned step = ((unsigned)sh << 16) / TOP_H;

        for (i = 0; i < TOP_H; i++)
            row[i] = (((unsigned)(TOP_H - 1 - i) * step) >> 16) * (unsigned)sw;
        /* 200 rows on 240: pixels 6n..6n+5 show rows r, r-1..r-5, and the next group starts with
         * r-5 again. Only the very last pixel does not fit in. */
        for (i = 0; i < TOP_H - 6; i++)
            if (row[i] != row[0] - (u32)(i / 6 * 5 + i % 6) * (u32)sw)
                break;
        sixes = i / 6 * 6;
        rowh = sh;
        roww = sw;
    }
    for (x = 0; x < TOP_W; x++) {
        const uint8_t *col = src + vid.srcx[x];
        u16           *out = dst + x * TOP_H;
        const u32     *r = row + sixes, *end = row + (TOP_H & ~1);

        if (x > 0 && vid.srcx[x] == vid.srcx[x - 1]) {
            memcpy(out, out - TOP_H, TOP_H * sizeof *out);
            continue;
        }
        if (sixes != 0) {
            const uint8_t *from = col + row[0];
            const u16     *pal = vid.pal;
            u32           *to = (u32 *)(void *)out;     /* a column begins on a word */

            for (i = 0; i < sixes; i += 6, to += 3) {
                u32 a, b;

                a = pal[*from]; from -= sw;
                b = pal[*from]; from -= sw;
                to[0] = a | b << 16;
                a = pal[*from]; from -= sw;
                b = pal[*from]; from -= sw;
                to[1] = a | b << 16;
                a = pal[*from]; from -= sw;
                b = pal[*from];
                to[2] = a | b << 16;
            }
            out += sixes;
        }
        for (; r < end; r += 2, out += 2) {     /* two pixels per store */
            const u32 pair = vid.pal[col[r[0]]] | (u32)vid.pal[col[r[1]]] << 16;

            memcpy(out, &pair, sizeof pair);
        }
    }
    n3ds_flush(dst, TOP_W * TOP_H * sizeof *dst);
    n3ds_top_ready(buffer, N3DS_FLAT);
}

#define BOTTOM_W 320
int PAL_Video_SecondScreen(int *width, int *height)
{
    if (width != NULL)  *width = BOTTOM_W;
    if (height != NULL) *height = TOP_H;
    return 1;
}

/* The bottom screen stays single-buffered (consoleInit), so it is written in place: by whoever makes the picture for the
 * top, after that. */
static struct { const uint8_t *src; int from, to; } second;

void n3ds_second(void)
{
    u16 *dst = (u16 *)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    int  left, x, y;

    if (second.src == NULL || dst == NULL)
        return;
    /* A cache line of the picture is 32 columns: so many at a time, two rows for each word of the screen. */
    for (left = 0; left < BOTTOM_W; left += 32)
        for (y = second.from; y < second.to; y += 2) {
            const uint8_t *up = second.src + y * BOTTOM_W + left, *low = up + BOTTOM_W;
            u32           *to = (u32 *)(void *)(dst + left * TOP_H + TOP_H - 2 - y);

            for (x = 0; x < 32; x++, to += TOP_H / 2)
                *to = vid.pal[low[x]] | (u32)vid.pal[up[x]] << 16;
        }
    second.src = NULL;
    n3ds_flush(dst, BOTTOM_W * TOP_H * sizeof *dst);
}

void PAL_Video_SecondWait(void) { jobs_wait(); }          /* mostly nothing to wait for: PAL_Gpu_Wait has been */

pal_result PAL_Video_PresentSecond(const uint8_t *src, int w, int h, int from, int to)
{
    if (src == NULL || w != BOTTOM_W || h != TOP_H || from < 0 || to > h || from >= to)
        return PAL_ERROR;
    jobs_wait();
    if (second.src != NULL) {            /* no picture has taken the last ones along */
        from = from < second.from ? from : second.from;
        to = to > second.to ? to : second.to;
    }
    second.src = src;
    second.from = from & ~1;
    second.to = (to + 1) & ~1;
    return PAL_OK;
}

static void present(void *unused)
{
    (void)unused;
    present_top();
    n3ds_second();
}

/*
 * The system wants the program closed (HOME, then "Close" or another program; POWER). It has taken the chip away by then and does not
 * give it back: whoever draws one more picture waits for it for ever, and the whole console with him, at "Closing suspended software". So
 * no picture is begun any more once g_quit is set: PAL_Gpu_Show, PAL_Video_Update, the movies. (What top_back does is only
 * written down in memory shared with the graphics service; nobody waits for it.)
 *
 * Should the way out get stuck all the same, the program ends itself: a last resort, by a thread of its own that asks the system, since
 * the game's own may be the one that is stuck, before it has heard of it. The time is long: settings and log are written on the way
 * out, and a card has been seen to stand still for 3.8 seconds.
 */
#define CLOSING_MOST 20                   /* s */
static struct {
    Thread        thread;
    LightEvent    enough;
    volatile int  ending;                 /* PAL_Shutdown waits for the updater, which may wait for the network */
} last;

static void last_resort(void *unused)
{
    int seconds = 0;

    (void)unused;
    while (seconds < CLOSING_MOST) {
        if (LightEvent_WaitTimeout(&last.enough, 1000000000LL) == 0)
            return;
        seconds = aptShouldClose() || last.ending ? seconds + 1 : 0;
    }
    svcExitProcess();
}

static void last_resort_start(void)
{
    LightEvent_Init(&last.enough, RESET_STICKY);
    last.thread = threadCreate(last_resort, NULL, 4096, 0x18, -2, false);
}

/* When the system closes us it stays until the end. Otherwise somebody else goes on in this process: the Homebrew Launcher. */
static void last_resort_stop(void)
{
    if (last.thread == NULL || aptShouldClose())
        return;
    LightEvent_Signal(&last.enough);
    threadJoin(last.thread, U64_MAX);
    threadFree(last.thread);
    last.thread = NULL;
}

static void last_resort_ending(void) { last.ending = 1; }

static void closing(const char *how)
{
    PAL_Log(how);
    g_quit = 1;
}

static void system_turn(void)
{
    if (board.away) {
        away_turn();
        return;
    }
    reading_over();
    jobs_wait();                         /* the system may take the screens away in aptMainLoop */
    n3ds_gpu_idle();
    top_wait();
    if (!g_quit && !aptMainLoop())       /* HOME > close: the engine shuts down in order */
        closing("APT: exit requested");
}

/* For pal_gpu_n3ds.c */
void n3ds_top_turn(void) { system_turn(); }
u16 *n3ds_top_buffer(int i) { return top.buffer[i]; }
u16 *n3ds_top_right(int i) { return top.right[i]; }

int n3ds_top_take(void)
{
    int i;

    LightLock_Lock(&top.lock);
    i = pace_take(&top.pace);
    LightLock_Unlock(&top.lock);
    return i;
}

u16 *n3ds_top_newest(int *wide)
{
    *wide = top.newest >= 0 && top.kind[top.newest] == N3DS_WIDE;
    return top.newest >= 0 ? top.buffer[top.newest] : NULL;
}

void n3ds_top_ready(int i, int kind)
{
    LightLock_Lock(&top.lock);
    top.kind[i] = kind;
    top.newest = i;
    pace_ready(&top.pace, i);
    LightLock_Unlock(&top.lock);
}

void n3ds_top_refresh(void) { gspSetEventCallback(GSPGPU_EVENT_VBlank0, on_refresh, NULL, false); }

void PAL_Video_Update(void)
{
    system_turn();
    if (board.away || g_quit)
        return;
    jobs_later(present, NULL);
}

static void (*g_last)(void *ctx);
static void finish(void *ctx)
{
    g_last(ctx);
    present(NULL);
}

void PAL_Video_UpdateAfter(pal_job_fn fn, int n, void (*last)(void *ctx), void *ctx)
{
    system_turn();
    if (board.away || g_quit)
        return;
    g_last = last;
    jobs_row(fn, n, finish, ctx);
}

pal_result PAL_Video_ReadPixels(uint8_t *dst, int dstStride)
{
    int y;

    jobs_wait();
    if (vid.fb == NULL || dst == NULL || dstStride < vid.w)
        return PAL_ERROR;
    for (y = 0; y < vid.h; y++)
        memcpy(dst + (size_t)y * (size_t)dstStride, vid.fb + (size_t)y * (size_t)vid.w,
               (size_t)vid.w);
    return PAL_OK;
}

void PAL_Present_SetBlitGate(int gate)   { vid.gate = gate ? 1 : 0; }
int  PAL_Present_GetBlitGate(void)       { return vid.gate; }
int  PAL_Video_SupportsOverlayBlits(void) { return 1; }   /* the software-path value */

pal_result PAL_Video_PresentSubRect(const uint8_t *src, int srcW, int srcH,
                                    int x, int y, uint8_t bg)
{
    int64_t x0 = x < 0 ? 0 : x, x1 = (int64_t)x + srcW;
    int64_t r  = y < 0 ? 0 : y, y1 = (int64_t)y + srcH;

    if (vid.fb == NULL || src == NULL)
        return PAL_NOTREADY;
    jobs_wait();
    if (x1 > vid.w) x1 = vid.w;
    if (y1 > vid.h) y1 = vid.h;
    memset(vid.fb, bg, (size_t)vid.w * (size_t)vid.h);
    for (; r < y1 && x0 < x1; r++)
        memcpy(vid.fb + (size_t)r * (size_t)vid.w + x0,
               src + (size_t)(r - y) * (size_t)srcW + (size_t)(x0 - x), (size_t)(x1 - x0));
    return PAL_OK;
}

/* ---- input: buttons in padkeys.h; a drag on the bottom screen is mouse look -------------- *
 * There are no characters (g_charfn never fires): the console is not reachable, and a saved
 * game gets the level's name. Names, addresses and chat are written with the system's keyboard.
 */
#include "padkeys.h"
static pal_key_fn   g_keyfn;
static pal_char_fn  g_charfn;
static pal_mouse_fn g_mousefn;

static aptHookCookie g_apt;
static void on_apt(APT_HookType type, void *user)      /* HOME, or the lid */
{
    (void)user;
    if (type == APTHOOK_ONSUSPEND || type == APTHOOK_ONSLEEP)
        padkeys_suspend();
    else if ((type == APTHOOK_ONRESTORE || type == APTHOOK_ONWAKEUP) && gspHasGpuRight())
        top_back();                       /* without the right the screens belong to somebody else still: the keyboard */
}

pal_result PAL_Input_Init(void)     { aptHook(&g_apt, on_apt, NULL); return PAL_Init(); }
void PAL_Input_Shutdown(void)       { aptUnhook(&g_apt); g_keyfn = NULL; g_charfn = NULL; g_mousefn = NULL; }
void PAL_Input_SetKeyHandler(pal_key_fn fn)     { g_keyfn = fn; }
void PAL_Input_SetCharHandler(pal_char_fn fn)   { g_charfn = fn; }
void PAL_Input_SetMouseHandler(pal_mouse_fn fn) { g_mousefn = fn; }
void PAL_Input_SetGrab(int on)      { (void)on; }
void PAL_Input_SetText(int on)      { (void)on; }        /* no characters, see above */

void PAL_Input_Pump(void)
{
    static touchPosition last;
    static int           touching;
    touchPosition        t;
    u32                  held;

    if (board.away)                       /* what is pressed is the keyboard's */
        return;
    hidScanInput();
    held = hidKeysHeld();
    padkeys_step(held, g_keyfn);
    if (held & ~g_stale & KEY_TOUCH) {
        hidTouchRead(&t);
        if (touching && g_mousefn != NULL && (t.px != last.px || t.py != last.py))
            g_mousefn((int)t.px - (int)last.px, (int)t.py - (int)last.py, 0);
        last = t;
        touching = 1;
    } else {
        touching = 0;
    }
}

int PAL_Input_Touch(int *x, int *y)
{
    touchPosition t;

    if (board.away || (hidKeysHeld() & ~g_stale & KEY_TOUCH) == 0)
        return 0;
    hidTouchRead(&t);
    if (x != NULL) *x = t.px;
    if (y != NULL) *y = t.py;
    return 1;
}

/* libctru gives the keyboard the picture that is on the screen as its background, and takes it for 400 columns: of a wide one
 * that would be the left half. So the last one is shown once more, two columns made one. */
static void top_narrow(void)
{
    int        wide, i, n;
    const u16 *from = n3ds_top_newest(&wide);
    u16       *to;

    if (!wide || g_quit)
        return;
    GSPGPU_InvalidateDataCache(from, 2u * TOP_W * TOP_H * sizeof *from);
    i = n3ds_top_take();
    to = top.buffer[i];
    for (n = 0; n < TOP_W * TOP_H; n++) {
        const u16 a = from[n / TOP_H * 2 * TOP_H + n % TOP_H], b = from[(n / TOP_H * 2 + 1) * TOP_H + n % TOP_H];

        to[n] = (u16)((a & b) + ((a ^ b) >> 1 & 0x7bef));       /* the mean of each of the three */
    }
    n3ds_flush(to, TOP_W * TOP_H * sizeof *to);
    n3ds_top_ready(i, N3DS_FLAT);
    for (n = 0; n < 4; n++)              /* one until it is sent, one until it is there; 30 a second */
        gspWaitForVBlank();
}

/* Every picture is on the screen, and nothing goes on behind this thread's back. */
static void board_before(void)
{
    reading_over();
    jobs_wait();
    n3ds_gpu_idle();
    top_wait();
    top_narrow();
}

/* What the keyboard was closed with, a touch or a button, is no press for the game. */
static void board_after(void)
{
    if (!g_quit && !aptMainLoop())       /* HOME > close, from there */
        closing("APT: exit requested");
    hidScanInput();
    padkeys_back(hidKeysHeld());
}

int PAL_Input_KeyboardOpen(const char *hint, size_t most)
{
    s32 prio = 0x30;

    if (board.away || g_quit || most < 1u || most * 3u >= sizeof board.text)
        return 0;
    board_before();
    padkeys_suspend();
    padkeys_step(0u, g_keyfn);           /* whoever walks stops: his fingers are elsewhere now */
    snprintf(board.hint, sizeof board.hint, "%s", hint);
    board.text[0] = '\0';
    board.most = most;
    board.done = 0;
    board.turn = svcGetSystemTick();
    if (N3ds_SecondCore && g_core.share > SHARE_READING)
        g_core.less = R_SUCCEEDED(APT_SetAppCpuTimeLimit(SHARE_READING));        /* reading_over takes it back with the next picture */
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    board.away = 1;                      /* before the thread: from here on the chip is not ours */
    board.thread = threadCreate(board_main, NULL, 16 * 1024, prio + 1, -2, false);
    if (board.thread == NULL) {
        board.away = 0;
        PAL_Log("PAL: no thread for the keyboard");
        return 0;
    }
    PAL_Log("PAL: the keyboard is up, the game goes on without a picture");
    return 1;
}

int PAL_Input_KeyboardDone(char *text, size_t cap)
{
    if (!board.away || !__atomic_load_n(&board.done, __ATOMIC_ACQUIRE))
        return 0;
    n3ds_board_wait();
    if (!gspHasGpuRight()) {             /* the program is being closed, and the chip does not come back */
        closing("APT: exit requested, from the keyboard");
        return board.done = 0, -1;       /* and it stays away */
    }
    board.away = 0;
    board_after();
    PAL_Log("PAL: the keyboard is closed");
    if (board.with != SWKBD_BUTTON_CONFIRM)
        return -1;
    snprintf(text, cap, "%s", board.text);
    return 1;
}

/* The one that everything waits for. It takes both screens. */
int PAL_Input_Keyboard(const char *hint, char *text, size_t cap, int digits)
{
    SwkbdState  state;
    SwkbdButton with;
    char        written[64];

    if (text == NULL || cap < 2u || cap > sizeof written)
        return -1;
    if (board.away)
        return 0;
    board_before();
    swkbdInit(&state, digits ? SWKBD_TYPE_NUMPAD : SWKBD_TYPE_QWERTY, 2, (int)cap - 1);
    swkbdSetInitialText(&state, text);
    swkbdSetHintText(&state, hint);
    swkbdSetValidation(&state, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    if (digits)
        swkbdSetNumpadKeys(&state, L'.', 0);
    with = swkbdInputText(&state, written, sizeof written);     /* on_apt gives the screens back their pictures */
    board_after();
    if (with != SWKBD_BUTTON_CONFIRM)
        return 0;
    snprintf(text, cap, "%s", written);
    return 1;
}

int PAL_Input_Gamepad(int index, float axes[6], unsigned int *buttons)
{
    if (index != 0)
        return 0;
    if (axes != NULL)
        padkeys_menu(board.away ? 0u : hidKeysHeld(), axes);
    if (buttons != NULL)
        *buttons = 0;
    return 2;
}

/* ---- files -------------------------------------------------------------- */

#define MAX_FILES 16
static FILE *g_files[MAX_FILES];              /* written ones */
/* Read ones. The card takes milliseconds to answer, whatever the size, and 4 ms more when a request does not begin
 * on one of its blocks, which the files in a pack never do. So everything is read from a block's beginning into a
 * buffer, at least READ_LEAST at a time (neighbours in a pack are often wanted together), but for the middle of a
 * large file, which goes straight to its place in one request. */
#define CARD_BLOCK  512u
#define READ_LEAST  (32u * 1024u)
#define READ_BUFFER (128u * 1024u)
static struct { int open, fd; size_t at, from, have; uint8_t *buf; } g_reads[MAX_FILES];

/* Relative paths live under N3DS_ROOT; DOS separators are accepted. */
static void fix_path(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    const char *p = in;

    if (strchr(in, ':') == NULL && in[0] != '/')
        for (p = N3DS_ROOT; *p != '\0' && n + 1 < cap; p++) out[n++] = *p;
    for (p = in; *p != '\0' && n + 1 < cap; p++)
        out[n++] = (*p == '\\') ? '/' : *p;
    out[n] = '\0';
}

/* 1 = there is a file `full`. A PAL_FS_Rename that was cut short left it as "<full>~": that is
 * completed here, or, on a card that cannot be written, `full` becomes the name it has. */
static int settled(char *full, size_t cap)
{
    char old[258];

    if (access(full, F_OK) == 0)
        return 1;
    snprintf(old, sizeof old, "%s~", full);
    if (access(old, F_OK) != 0)
        return 0;
    if (rename(old, full) != 0)
        snprintf(full, cap, "%s", old);
    return 1;
}

pal_result PAL_FS_OpenMode(const char *path, pal_file *out, size_t *outSize, int mode)
{
    char full[256];
    int  i;

    if (path == NULL || out == NULL)
        return PAL_ERROR;
    *out = PAL_FILE_NONE;
    fix_path(path, full, sizeof full);
    for (i = 0; i < MAX_FILES && (g_files[i] != NULL || g_reads[i].open); i++) ;
    if (i == MAX_FILES)
        return PAL_ERROR;
    if (outSize != NULL)
        *outSize = 0;
    if (mode == PAL_FS_WRITE) {
        g_files[i] = fopen(full, "wb");
        if (g_files[i] == NULL)
            return PAL_NOTFOUND;
        setvbuf(g_files[i], NULL, _IOFBF, READ_BUFFER);
    } else {
        int   fd = open(full, O_RDONLY);
        off_t n;

        if (fd < 0 && settled(full, sizeof full))
            fd = open(full, O_RDONLY);
        if (fd < 0)
            return PAL_NOTFOUND;
        if ((n = lseek(fd, 0, SEEK_END)) < 0 || lseek(fd, 0, SEEK_SET) != 0) {
            close(fd);
            return PAL_ERROR;
        }
        memset(&g_reads[i], 0, sizeof g_reads[i]);
        g_reads[i].open = 1;
        g_reads[i].fd = fd;
        if (outSize != NULL)
            *outSize = (size_t)n;
    }
    *out = i;
    return PAL_OK;
}
pal_result PAL_FS_Open(const char *path, pal_file *out, size_t *outSize)
{ return PAL_FS_OpenMode(path, out, outSize, PAL_FS_READ); }

static FILE *file_of(pal_file f) { return (f >= 0 && f < MAX_FILES) ? g_files[f] : NULL; }
static int reads(pal_file f) { return f >= 0 && f < MAX_FILES && g_reads[f].open; }
/* A full card shows here, when the buffer goes out. */
pal_result PAL_FS_Flush(pal_file f)
{
    return file_of(f) != NULL && fflush(g_files[f]) == 0 && !ferror(g_files[f]) &&
           fsync(fileno(g_files[f])) == 0 ? PAL_OK : PAL_ERROR;
}
void PAL_FS_Close(pal_file f)
{
    if (file_of(f) != NULL) {
        fclose(g_files[f]);
        g_files[f] = NULL;
    } else if (reads(f)) {
        close(g_reads[f].fd);
        free(g_reads[f].buf);
        memset(&g_reads[f], 0, sizeof g_reads[f]);
    }
}
pal_result PAL_FS_Seek(pal_file f, long off)
{
    if (reads(f) && off >= 0) {
        g_reads[f].at = (size_t)off;
        return PAL_OK;
    }
    return file_of(f) != NULL && fseek(g_files[f], off, SEEK_SET) == 0 ? PAL_OK : PAL_ERROR;
}
/* From the file itself. */
static size_t read_direct(pal_file f, size_t at, uint8_t *dst, size_t n)
{
    size_t got = 0;

    reading();
    if (lseek(g_reads[f].fd, (off_t)at, SEEK_SET) < 0)
        return 0;
    while (got < n) {
        ssize_t r = read(g_reads[f].fd, dst + got, n - got);

        if (r <= 0)
            break;
        got += (size_t)r;
    }
    return got;
}
size_t PAL_FS_Read(pal_file f, void *dst, size_t n)
{
    uint8_t *to = dst;
    size_t   done = 0;

    if (!reads(f) || dst == NULL)
        return 0;
    while (done < n) {
        const size_t left = n - done;
        size_t       got;

        if (g_reads[f].at >= g_reads[f].from && g_reads[f].at < g_reads[f].from + g_reads[f].have) {
            const size_t off = g_reads[f].at - g_reads[f].from;

            got = g_reads[f].have - off < left ? g_reads[f].have - off : left;
            memcpy(to + done, g_reads[f].buf + off, got);
        } else if (g_reads[f].buf == NULL && (g_reads[f].buf = malloc(READ_BUFFER)) == NULL) {
            got = read_direct(f, g_reads[f].at, to + done, left);
        } else if (g_reads[f].at % CARD_BLOCK == 0u && left >= READ_BUFFER) {
            got = read_direct(f, g_reads[f].at, to + done, left - left % CARD_BLOCK);
        } else {
            const size_t skip = g_reads[f].at % CARD_BLOCK;
            size_t       want = (skip + left + CARD_BLOCK - 1u) / CARD_BLOCK * CARD_BLOCK;

            want = want < READ_LEAST ? READ_LEAST : want > READ_BUFFER ? READ_BUFFER : want;
            g_reads[f].from = g_reads[f].at - skip;
            g_reads[f].have = read_direct(f, g_reads[f].from, g_reads[f].buf, want);
            if (g_reads[f].have <= skip)
                break;
            continue;
        }
        if (got == 0)
            break;
        done += got;
        g_reads[f].at += got;
    }
    return done;
}
size_t PAL_FS_Write(pal_file f, const void *src, size_t n)
{ return file_of(f) != NULL ? fwrite(src, 1, n, g_files[f]) : 0; }

pal_result PAL_FS_LoadFile(const char *path, void **out, size_t *outSize)
{
    pal_file   f;
    size_t     n = 0;
    char      *buf;
    pal_result r = PAL_FS_Open(path, &f, &n);

    if (out != NULL) *out = NULL;
    if (r != PAL_OK)
        return r;
    buf = (char *)malloc(n + 1);
    if (buf == NULL || PAL_FS_Read(f, buf, n) != n) {
        r = buf == NULL ? PAL_ERROR : PAL_TRUNCATED;
        free(buf);
        PAL_FS_Close(f);
        return r;
    }
    buf[n] = '\0';
    PAL_FS_Close(f);
    if (out != NULL) *out = buf; else free(buf);
    if (outSize != NULL) *outSize = n;
    return PAL_OK;
}
void PAL_FS_FreeFile(void *p) { free(p); }

pal_result PAL_FS_MakeDir(const char *path)
{
    char        full[256];
    struct stat st;

    if (path == NULL)
        return PAL_ERROR;
    fix_path(path, full, sizeof full);
    return mkdir(full, 0777) == 0 || (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) ? PAL_OK : PAL_ERROR;
}

/* FAT cannot replace a file in one step. The old one steps aside to "<to>~" first, and
 * settled() gives it its name back if power is lost before the new one has it. */
pal_result PAL_FS_Rename(const char *from, const char *to)
{
    char src[256], dst[256], old[258];

    if (from == NULL || to == NULL)
        return PAL_ERROR;
    fix_path(from, src, sizeof src);
    fix_path(to, dst, sizeof dst);
    if (access(src, F_OK) != 0)
        return PAL_NOTFOUND;
    snprintf(old, sizeof old, "%s~", dst);
    if (access(dst, F_OK) == 0) {
        remove(old);
        if (rename(dst, old) != 0)
            return PAL_ERROR;
    }
    if (rename(src, dst) != 0) {
        rename(old, dst);
        return PAL_ERROR;
    }
    remove(old);
    return PAL_OK;
}
int  PAL_FS_Exists(const char *path)
{
    char full[256];
    if (path == NULL) return 0;
    fix_path(path, full, sizeof full);
    return settled(full, sizeof full);
}
pal_result PAL_FS_Remove(const char *path)
{
    char full[256];
    if (path == NULL) return PAL_ERROR;
    fix_path(path, full, sizeof full);
    return remove(full) == 0 ? PAL_OK : PAL_ERROR;
}

static struct { DIR *d; char prefix[64]; const char *suffix; } g_find[4];
int PAL_FS_FindNext(pal_find h, char *outName, size_t cap)
{
    struct dirent *e;
    if (h < 0 || h >= 4 || g_find[h].d == NULL || outName == NULL || cap == 0)
        return 0;
    while ((e = readdir(g_find[h].d)) != NULL) {
        size_t n = strlen(e->d_name), a = strlen(g_find[h].prefix);
        size_t b = g_find[h].suffix != NULL ? strlen(g_find[h].suffix) : 0;

        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        if (n >= a + b && (g_find[h].suffix != NULL || n == a) &&
            strncasecmp(e->d_name, g_find[h].prefix, a) == 0 &&
            (b == 0 || strcasecmp(e->d_name + n - b, g_find[h].suffix) == 0)) {
            strncpy(outName, e->d_name, cap - 1);
            outName[cap - 1] = '\0';
            return 1;
        }
    }
    return 0;
}
void PAL_FS_FindClose(pal_find h)
{ if (h >= 0 && h < 4 && g_find[h].d != NULL) { closedir(g_find[h].d); g_find[h].d = NULL; } }
pal_find PAL_FS_FindFirst(const char *pattern, char *outName, size_t cap)
{
    char  full[256], *slash, *star;
    int   h;

    if (pattern == NULL)
        return PAL_FIND_NONE;
    fix_path(pattern, full, sizeof full);
    for (h = 0; h < 4 && g_find[h].d != NULL; h++) ;
    if (h == 4 || (slash = strrchr(full, '/')) == NULL)
        return PAL_FIND_NONE;
    strncpy(g_find[h].prefix, slash + 1, sizeof g_find[h].prefix - 1);
    g_find[h].prefix[sizeof g_find[h].prefix - 1] = '\0';
    g_find[h].suffix = NULL;             /* no wildcard: the whole name must match */
    if ((star = strchr(g_find[h].prefix, '*')) != NULL) {
        *star = '\0';
        g_find[h].suffix = strcmp(star + 1, ".*") == 0 ? "" : star + 1;    /* *.* = all */
    }
    *slash = '\0';
    g_find[h].d = opendir(full);
    if (g_find[h].d == NULL)
        return PAL_FIND_NONE;
    if (!PAL_FS_FindNext(h, outName, cap)) {
        PAL_FS_FindClose(h);
        return PAL_FIND_NONE;
    }
    return h;
}

/* ---- absent hardware ---------------------------------------------------- */

pal_result PAL_Net_Init(int port) { (void)port; return PAL_NOTAVAILABLE; }
void PAL_Net_Shutdown(void)       { }
const pal_transport_t *PAL_Net_Transport(void) { return NULL; }
pal_result PAL_UDP_Open(pal_udp_socket *s) { if (s) { s->fd = -1; s->bound = 0; } return PAL_NOTAVAILABLE; }
pal_result PAL_UDP_Bind(pal_udp_socket *s, int p, int *o) { (void)s; (void)p; (void)o; return PAL_NOTAVAILABLE; }
void PAL_UDP_Close(pal_udp_socket *s) { if (s) { s->fd = -1; s->bound = 0; } }
int PAL_UDP_Send(pal_udp_socket *s, const void *d, int n, const pal_udp_addr *a) { (void)s; (void)d; (void)n; (void)a; return -1; }
int PAL_UDP_Recv(pal_udp_socket *s, void *d, int n, pal_udp_addr *a) { (void)s; (void)d; (void)n; (void)a; return -1; }
pal_result PAL_UDP_SetAddr(pal_udp_addr *a, const char *h, int p) { (void)a; (void)h; (void)p; return PAL_NOTAVAILABLE; }
int PAL_UDP_AddrPort(const pal_udp_addr *a) { (void)a; return -1; }
int PAL_UDP_AddrEqual(const pal_udp_addr *a, const pal_udp_addr *b) { return memcmp(a, b, sizeof *a) == 0; }

