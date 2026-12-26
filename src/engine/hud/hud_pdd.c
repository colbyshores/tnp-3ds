/*
 * hud_pdd.c — see hud_pdd.h.
 *
 * Retail functions: section tabs 0x41fb60 / 0x41fc70, dossiers 0x41fd80 0x41ff20 0x420100
 * 0x4202a0, maps 0x420480, notes 0x420970, message log 0x420b50, wrapped text 0x41f830,
 * keys 0x41dad0. Tables below are .data: 0x4ee768 weapons, 0x4ee908 armour, 0x4ee9c8 items,
 * 0x4eed88 enemies, 0x4ef170 tabs, 0x4ef1b0 markers, 0x4ef220 maps, 0x518400 levels.
 *
 * Provenance: spec-derived (GPL v2 posture), see hud_pdd.h.
 */
#include "hud_pdd.h"

#include <stdio.h>
#include <string.h>

#include "hud_effects.h"
#include "pal.h"
#include "render/sprite/sprite.h"
#include "resource/resource.h"
#include "world/world_players.h"

#define SHEET_BASE (SPRITE_SHEET_EXTRA + 16)    /* clear of the status bar's 13 sheets */
#define PITCH      6                            /* every PDD text advances by 6 */
#define LINE       6
#define NOTE_ROWS  19                           /* 0x13 */
#define MID_X      64
#define RIGHT_X    262
#define SIDE_MAX   32767                        /* times 320 still fits an int */

enum { S_LEFT, S_MID, S_RIGHT, S_PIECES, S_DOT, S_RED, S_GREEN, S_DULL, S_MAP };
static const char *const k_sheet[S_MAP] = {
    "statbar\\pddleft.sfd", "statbar\\pddmid.sfd", "statbar\\pddright.sfd",
    "statbar\\pieces.sfd", "statbar\\samapdot.sfd",
    "fonts\\pdfntred.sfd", "fonts\\pdfntgrn.sfd", "fonts\\pdfntdul.sfd"
};

typedef struct { uint32_t bit; uint8_t text, wide; } Dossier;
/* `wide` text is 188x63 (over a low picture), the other 89x126 (beside a tall one). */
static const Dossier k_weapon[] = {
    { 1, 1, 1 }, { 2, 8, 1 }, { 4, 2, 1 }, { 8, 3, 1 }, { 0x10, 5, 1 }, { 0x20, 6, 1 },
    { 0x40, 4, 1 }, { 0x80, 7, 1 }, { 0x100, 9, 1 }, { 0x200, 10, 1 }, { 0x400, 11, 1 },
    { 0x800, 12, 1 }, { 0x4000, 13, 1 }
};
static const Dossier k_armour[] = {
    { 1, 2, 0 }, { 2, 3, 0 }, { 4, 4, 0 }, { 8, 5, 0 }, { 0x10, 6, 0 }
};
static const Dossier k_item[] = {
    { 1, 26, 1 }, { 2, 26, 1 }, { 4, 26, 1 }, { 8, 7, 1 }, { 0x10, 2, 0 }, { 0x20, 16, 0 },
    { 0x40, 8, 1 }, { 0x80, 9, 1 }, { 0x100, 11, 1 }, { 0x200, 12, 0 }, { 0x400, 3, 1 },
    { 0x800, 15, 0 }, { 0x1000, 15, 0 }, { 0x2000, 15, 0 }, { 0x4000, 5, 1 }, { 0x8000, 6, 0 },
    { 0x10000, 13, 1 }, { 0x20000, 10, 1 }, { 0x40000, 1, 1 }, { 0x80000, 18, 1 },
    { 0x100000, 22, 1 }, { 0x200000, 23, 0 }, { 0x400000, 17, 1 }, { 0x800000, 19, 0 },
    { 0x1000000, 24, 0 }, { 0x2000000, 20, 0 }, { 0x4000000, 21, 0 }, { 0x8000000, 25, 0 },
    { 0x10000000, 14, 0 }, { 0x20000000, 15, 0 }
};
static const Dossier k_enemy[] = {
    { 1, 1, 0 }, { 2, 2, 0 }, { 4, 3, 0 }, { 8, 4, 1 }, { 0x10, 5, 0 }, { 0x20, 6, 0 },
    { 0x40, 7, 1 }, { 0x100, 8, 0 }, { 0x200, 9, 0 }, { 0x400, 10, 0 }, { 0x1000, 11, 0 },
    { 0x2000, 12, 0 }, { 0x4000, 13, 0 }, { 0x10000, 14, 0 }, { 0x20000, 15, 0 },
    { 0x40000, 16, 0 }, { 0x100000, 17, 1 }, { 0x200000, 18, 0 }, { 0x400000, 19, 0 },
    { 0x1000000, 20, 0 }, { 0x80, 23, 1 }, { 0x2000000, 21, 0 }, { 0x4000000, 22, 0 }
};
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const struct { uint8_t level; const char *file; } k_map[] = {
    { 0, "samap" }, { 2, "prison1" }, { 2, "prison2" }, { 9, "bamc1" }, { 9, "bamc2" },
    { 11, "campus" }, { 11, "campus2" }, { 15, "cathedrl" }, { 19, "dome1" },
    { 3, "downtown" }, { 16, "labs" }, { 13, "mall1" }, { 13, "mall2" }, { 10, "mcc" },
    { 14, "mission" }, { 8, "munition" }, { 7, "nuclear" }, { 12, "riverwlk" },
    { 5, "sewer1" }, { 5, "sewer2" }, { 5, "sewer3" }, { 4, "transit1" }, { 4, "transit2" },
    { 6, "zoo" }
};
_Static_assert(SHEET_BASE + S_MAP + sizeof k_map / sizeof k_map[0] <= SPRITE_SHEET_EXTRA + HUD_PDD_KEYS, "keys of sheets");
/* Where each level lies on the area map. */
static const uint8_t k_place[WORLD_LEVEL_COUNT][2] = {
    { 0, 0 }, { 182, 17 }, { 156, 50 }, { 95, 67 }, { 73, 41 }, { 76, 65 }, { 100, 50 },
    { 48, 17 }, { 118, 51 }, { 115, 45 }, { 110, 52 }, { 89, 56 }, { 88, 71 }, { 78, 98 },
    { 97, 81 }, { 123, 87 }, { 50, 81 }, { 15, 89 }, { 36, 75 }, { 74, 79 }, { 74, 79 }
};

static struct {
    int armour, enemy;              /* rotating table index, 0x5258c8 / 0x5258cc */
    int weapon, item;               /* steps from the one in hand */
    int noteTop, noteOpen;          /* 0x5255b0, 0x6e7e68 */
} V;

/* ---- text tables ------------------------------------------------------------- */

#define TABLES 6
#define TEXTS  256
static struct { char *blob; const char *text[TEXTS]; int tried; } g_table[TABLES];

static void table_load(int t)
{
    static const char *const file[TABLES] = {
        "TEXT\\PDDWEAP.TXT", "TEXT\\PDDITEM.TXT", "TEXT\\PDDARMOR.TXT", "TEXT\\PDDENEMY.TXT",
        "TEXT\\PDDLINK.TXT", "TEXT\\PDD.TXT"
    };
    void  *raw = NULL;
    size_t n = 0;
    char  *p;

    g_table[t].tried = 1;
    if (Resource_LoadFile(file[t], &raw, &n) != RESOURCE_OK || raw == NULL)
        return;
    p = g_table[t].blob = (char *)PAL_Mem_Alloc(n + 1u);
    if (p != NULL) {
        memcpy(p, raw, n);
        while (*p != '\0') {        /* `<id> "<text>"`, ';' comments to the line's end */
            int   id = 0;
            char *end;

            p += strspn(p, " \t\r\n");
            if (*p < '0' || *p > '9') {
                p += strcspn(p, "\n");
                continue;
            }
            for (; *p >= '0' && *p <= '9'; p++)
                id = id < TEXTS ? id * 10 + (*p - '0') : id;
            p += strspn(p, " \t");
            if (*p != '"' || (end = strchr(p + 1, '"')) == NULL)
                continue;
            if (id < TEXTS)
                g_table[t].text[id] = p + 1;
            *end = '\0';
            p = end + 1;
        }
    }
    Resource_Free(raw);
}

const char *Hud_PddText(int table, int id)
{
    int t = table - 2;

    if (t < 0 || t >= TABLES || id < 0 || id >= TEXTS)
        return "";
    if (!g_table[t].tried)
        table_load(t);
    return g_table[t].text[id] != NULL ? g_table[t].text[id] : "";
}

static int g_last = PDD_MAP;        /* section to open on */

void Hud_PddReset(void)
{
    memset(&V, 0, sizeof V);
    g_last = PDD_MAP;
}

void Hud_PddFree(void)
{
    int t;

    for (t = 0; t < TABLES; t++)
        PAL_Mem_Free(g_table[t].blob);
    memset(g_table, 0, sizeof g_table);
    Hud_PddReset();
}

/* ---- drawing in panel coordinates ---------------------------------------------- */

typedef struct Pen {
    uint8_t            *fb;
    int                 w, h, rows;
    const Hud_PddInput *in;
    int                 written;
    short               column[HUD_PDD_W + 1], row[HUD_PDD_H + 1];   /* px, py: a console divides slowly */
} Pen;

static void put(Pen *p, int x, int y, uint8_t v)
{
    if (x >= 0 && x < p->w && y >= 0 && y < p->h && y < p->rows) {
        p->fb[(size_t)y * (size_t)p->w + (size_t)x] = v;
        p->written++;
    }
}

/* Panel pixel x (y) begins at this buffer column (row). */
static int px(const Pen *p, int x) { return x * p->w / HUD_PDD_W; }
static int py(const Pen *p, int y) { return y * p->rows / HUD_PDD_H; }

static void blit(Pen *p, const Hud_Glyph *g, int x, int y)
{
    int u, v, i, k;

    x -= g->originX;
    y -= g->originY;
    for (v = y < 0 ? -y : 0; v < g->height && y + v < HUD_PDD_H; v++) {
        const uint8_t *from = g->pixels + (size_t)v * (size_t)g->width;

        for (k = p->row[y + v]; k < p->row[y + v + 1] && k < p->h; k++)
            for (u = x < 0 ? -x : 0; u < g->width && x + u < HUD_PDD_W; u++)
                if (from[u] != 0u)
                    for (i = p->column[x + u]; i < p->column[x + u + 1]; i++) {
                        p->fb[(size_t)k * (size_t)p->w + (size_t)i] = from[u];
                        p->written++;
                    }
    }
}

static void fill(Pen *p, int x, int y, int w, int h, uint8_t c)
{
    int i, k;

    for (k = py(p, y); k < py(p, y + h); k++)
        for (i = px(p, x); i < px(p, x + w); i++)
            put(p, i, k, c);
}

static int sheet(Pen *p, int key, const char *path, int frame, Hud_Glyph *out)
{
    Hud_IconFrame f;

    memset(&f, 0, sizeof f);
    f.valid = 1;
    f.sheet = SHEET_BASE + key;
    f.sfdFrameIndex = frame;
    snprintf(f.sfd, sizeof f.sfd, "%s", path);
    out->pixels = NULL;
    return p->in->provide != NULL && p->in->provide(p->in->user, &f, out) == 0 &&
           out->pixels != NULL && out->width > 0 && out->height > 0;
}

static int art(Pen *p, int s, int frame, int x, int y)
{
    Hud_Glyph g;

    if (!sheet(p, s, k_sheet[s], frame, &g))
        return 0;
    blit(p, &g, x, y);
    return 1;
}

/* DR_DrawFont 0x438f10, fixed advance; bit 0 of its flags centres on x. */
static void text(Pen *p, int font, const char *s, int x, int y, int centred)
{
    if (centred)
        x -= (int)strlen(s) * PITCH / 2;
    for (; *s != '\0'; s++, x += PITCH)
        if (*s > ' ' && *s < 0x7e)
            (void)art(p, font, *s - ' ', x, y);
}

/* 0x41f830: words into lines of w/6 characters, down to y + h; a word longer than a line
 * is cut. */
static void wrapped(Pen *p, const char *s, int x, int y, int w, int h)
{
    char line[64];
    int  cols = w / PITCH, n = 0, bottom = y + h;

    if (cols > (int)sizeof line - 1)
        cols = (int)sizeof line - 1;
    while (*s != '\0' && y + LINE <= bottom) {
        int word;

        s += strspn(s, " \t\r\n");
        word = (int)strcspn(s, " \t\r\n");
        if (word == 0)
            break;
        if (word > cols && n < cols) {          /* fill the line with part of it */
            word = cols - n;
        } else if (n + word > cols) {
            line[n] = '\0';
            text(p, S_RED, line, x, y, 0);
            y += LINE;
            n = 0;
            continue;
        }
        memcpy(line + n, s, (size_t)word);
        s += word;
        n += word;
        if (n < cols)
            line[n++] = ' ';
    }
    if (n > 0 && y + LINE <= bottom) {
        line[n] = '\0';
        text(p, S_RED, line, x, y, 0);
    }
}

static void nothing(Pen *p, const char *why)
{
    text(p, S_RED, why, MID_X + 0xcc / 2, HUD_PDD_H / 2, 1);
}

/* ---- sections ------------------------------------------------------------------ */

static void dossier(Pen *p, const Dossier *d, const char *service, int table)
{
    Hud_IconFrame f;
    Hud_Glyph     g;

    memset(&g, 0, sizeof g);
    if (Hud_ResolveIconFrame(p->in->scripts, service, (int)d->bit, &f) && f.valid &&
        p->in->provide != NULL && p->in->provide(p->in->user, &f, &g) == 0 && g.pixels != NULL)
        blit(p, &g, MID_X, 0);
    wrapped(p, Hud_PddText(table, d->text), MID_X + 10, 0, d->wide ? 188 : 89,
            d->wide ? 63 : 126);
}

/* The list entry `steps` away from the one in hand; its table row or NULL. */
static const Dossier *held(const Dossier *t, int n, const int *list, int count, int current,
                           int steps)
{
    int i;

    if (current < 0 || count <= 0)
        return NULL;
    i = ((current + steps) % count + count) % count;
    for (; n > 0; n--, t++)
        if ((int)t->bit == list[i])
            return t;
    return NULL;
}

/* First row from *at on whose bit the player has. */
static const Dossier *known(const Dossier *t, int n, uint32_t mask, int *at)
{
    int i;

    for (i = 0; i < n; i++) {
        int k = (*at + i) % n;
        if ((t[k].bit & mask) != 0u) {
            *at = k;
            return &t[k];
        }
    }
    return NULL;
}

static void line_to(Pen *p, int x0, int y0, int x1, int y1, uint8_t c)
{
    int n = x1 > x0 ? x1 - x0 : x0 - x1, m = y1 > y0 ? y1 - y0 : y0 - y1, i;

    if (m > n)
        n = m;
    for (i = 0; i <= n; i++)
        if (i % 6 < 3)              /* 0x437a30: dashes of 3, gaps of 3 */
            fill(p, x0 + (x1 - x0) * i / (n > 0 ? n : 1), y0 + (y1 - y0) * i / (n > 0 ? n : 1),
                 1, 1, c);
}

static int blink(const Pen *p, float period, float on)
{
    float t = p->in->time / period;
    return t - (float)(int)t > on;
}

static void maps(Pen *p)
{
    const EnginePddSection *s = &p->in->pdd->maps;
    int       travel = p->in->choiceCount > 0, here = World_LevelForName(p->in->level), i;
    int       page = travel || s->count == 0 ? 0 : s->page[s->current];
    char      path[40];
    Hud_Glyph g;

    if (page < 0 || page >= COUNT(k_map))
        page = 0;
    snprintf(path, sizeof path, "statbar\\maps\\%s.sfd", k_map[page].file);
    if (here < 1 || here >= WORLD_LEVEL_COUNT ||
        !(sheet(p, S_MAP + page, path, blink(p, 2.0f, 0.5f), &g) ||
          sheet(p, S_MAP + page, path, 0, &g))) {      /* a map with one frame: 0x439c00 */
        nothing(p, "No Map Available");
        return;
    }
    blit(p, &g, MID_X, 0);
    if (travel) {
        art(p, S_DOT, 4, MID_X + k_place[here][0], k_place[here][1]);
        for (i = 0; i < p->in->choiceCount; i++) {
            int to = p->in->choices[i], x, y;

            if (to < 1 || to >= WORLD_LEVEL_COUNT)
                continue;
            x = MID_X + k_place[to][0];
            y = k_place[to][1];
            if (i == p->in->choice) {
                line_to(p, x, y, MID_X + k_place[here][0], k_place[here][1], 0x8c);
                art(p, S_DOT, blink(p, 1.0f, 0.25f) ? 0 : 3, x, y);
                text(p, S_RED, World_LevelTitle(to), MID_X + 0xcc / 2, HUD_PDD_H - 0x15, 1);
            } else {
                art(p, S_DOT, 3, x, y);
            }
        }
        return;
    }
    text(p, S_RED, World_LevelTitle(k_map[page].level), MID_X + 7, 3, 0);
    if (page == 0) {
        art(p, S_DOT, blink(p, 1.0f, 0.25f) ? 0 : 3, MID_X + k_place[here][0], k_place[here][1]);
        text(p, S_RED, World_LevelTitle(here), MID_X + 0xcc / 2, HUD_PDD_H - 0x15, 1);
    }
}

static void links(Pen *p)
{
    const EnginePddSection *s = &p->in->pdd->notes;
    int i;

    if (s->count == 0) {
        nothing(p, "No Link Information");
        return;
    }
    if (V.noteOpen) {
        wrapped(p, Hud_PddText(6, s->page[s->current]), MID_X + 10, 5, 0xb1, 0x73);
        return;
    }
    if (s->current < V.noteTop)
        V.noteTop = s->current;
    if (s->current >= V.noteTop + NOTE_ROWS)
        V.noteTop = s->current - NOTE_ROWS + 1;
    for (i = V.noteTop; i < s->count && i < V.noteTop + NOTE_ROWS; i++) {
        char row[34];
        int  y = 5 + (i - V.noteTop) * LINE;

        if (i == s->current)
            fill(p, MID_X + 10, y, 0xb1, LINE, 0x10);       /* 0x437f70 */
        snprintf(row, sizeof row, "%c%.30s", s->seen[i] ? ' ' : '*',
                 s->page[i] < TEXTS ? Hud_PddText(6, s->page[i] + 100) : "");
        text(p, S_RED, row, MID_X + 10, y, 0);
    }
}

static void notes(Pen *p)
{
    int i, n = Hud_Effects_ChatWindowCount();

    for (i = 0; i < n; i++) {
        const Hud_ChatLine *l = Hud_Effects_ChatWindowLine(i);

        if (l != NULL)
            text(p, S_RED, l->text, MID_X + 12, 12 + i * LINE, 0);
    }
}

/* 0x420c30. A line that has no room shows its end, where it is written. */
static void talk(Pen *p)
{
    const int next = Hud_Effects_AltWindowNext();
    char      line[HUD_ALT_CHUNK + 1];
    size_t    n;
    int       i;

    if (!p->in->chat) {
        nothing(p, "Chat Not Available");
        return;
    }
    for (i = 0; i < Hud_Effects_AltWindowCount(); i++)
        if (i != next && Hud_Effects_AltWindowLine(i, line, (int)sizeof line))
            text(p, S_GREEN, line, MID_X + 5, 10 + i * LINE, 0);
    if (p->in->writing == NULL)
        return;
    n = strlen(p->in->writing);
    snprintf(line, sizeof line, "%s%s", p->in->writing + (n > HUD_ALT_CHUNK - 1u ? n - (HUD_ALT_CHUNK - 1u) : 0u), blink(p, 1.0f, 0.5f) ? "_" : "");
    text(p, S_RED, line, MID_X + 5, 10 + next * LINE, 0);
}

int Hud_PddDraw(uint8_t *fb, int w, int h, int panelRows, const Hud_PddInput *in)
{
    static const uint8_t tab[PDD_SECTIONS][2] = {
        { 15, 52 }, { 16, 72 }, { 16, 92 }, { 16, 112 }, { 14, 52 }, { 14, 72 }, { 14, 92 }, { 14, 112 }
    };
    const Dossier *d = NULL;
    Pen            pen, *p = &pen;
    int            section, i;

    if (fb == NULL || in == NULL || in->pdd == NULL || w <= 0 || h <= 0 || panelRows <= 0 ||
        w > SIDE_MAX || panelRows > SIDE_MAX)
        return 0;
    pen.fb = fb;
    pen.w = w;
    pen.h = h;
    pen.rows = panelRows;
    pen.in = in;
    pen.written = 0;
    for (i = 0; i <= HUD_PDD_W; i++) pen.column[i] = (short)px(p, i);
    for (i = 0; i <= HUD_PDD_H; i++) pen.row[i] = (short)py(p, i);
    section = in->pdd->openSection;
    if (section < 0 || section >= PDD_SECTIONS || !art(p, S_MID, 0, MID_X, 0))
        return 0;

    switch (section) {
    case PDD_WEAPON:
        if (in->stat != NULL)
            d = held(k_weapon, COUNT(k_weapon), in->stat->weaponList, in->stat->weaponCount,
                     in->stat->currentWeaponIndex, V.weapon);
        if (d != NULL) dossier(p, d, "TranslateWeaponToPDDAnim", 2);
        else           nothing(p, "No Weapon Information");
        break;
    case PDD_ITEM:
        if (in->stat != NULL)
            d = held(k_item, COUNT(k_item), in->stat->itemList, in->stat->itemCount_used,
                     in->stat->currentItemIndex, V.item);
        if (d != NULL) dossier(p, d, "TranslateItemToPDDAnim", 3);
        else           nothing(p, "No Data Available For Item");
        break;
    case PDD_ARMOUR:
        if (in->stat != NULL)
            d = known(k_armour, COUNT(k_armour), (uint32_t)in->stat->stat7, &V.armour);
        if (d != NULL) dossier(p, d, "TranslateArmorToPDDAnim", 4);
        else           nothing(p, "No Armor Information");
        break;
    case PDD_ENEMY:
        if (in->stat != NULL)
            d = known(k_enemy, COUNT(k_enemy), (uint32_t)in->stat->stat6, &V.enemy);
        if (d != NULL) dossier(p, d, "TranslateEnemyToPDDAnim", 5);
        else           nothing(p, "No Enemy Information");
        break;
    case PDD_MAP:   maps(p);  break;
    case PDD_LINK:  links(p); break;
    case PDD_NOTES: notes(p); break;
    default:        talk(p);  break;
    }

    (void)art(p, S_LEFT, 0, 0, 0);
    (void)art(p, S_RIGHT, 0, RIGHT_X, 0);
    for (i = 0; i < PDD_SECTIONS; i++) {
        int x = i < PDD_MAP ? 0 : RIGHT_X;

        text(p, i == section ? S_GREEN : S_DULL, Hud_PddText(7, i + 1), x + tab[i][0],
             tab[i][1], 0);
        if (i == section)
            (void)art(p, S_PIECES, i < PDD_MAP ? 3 : 4, x + (i < PDD_MAP ? 63 : -2), tab[i][1]);
    }
    return pen.written;
}

/* ---- keys ---------------------------------------------------------------------- */

static void turn_page(EnginePddSection *s, int d)
{
    if (s->count > 0)
        s->current = ((s->current + d) % s->count + s->count) % s->count;
}

/* Next (previous) row of a rotating table that the player knows. */
static void rotate(const Dossier *t, int n, uint32_t mask, int *at, int d)
{
    int i, k = *at;

    for (i = 0; i < n; i++) {
        k = (k + d + n) % n;
        if ((t[k].bit & mask) != 0u) {
            *at = k;
            return;
        }
    }
}

int Hud_PddInputKey(EnginePdd *pdd, const NetStatState *stat, Hud_PddKey key)
{
    int d = key == PDD_KEY_RIGHT || key == PDD_KEY_DOWN ? 1 : -1;

    if (pdd == NULL)
        return 0;
    if (pdd->openSection < 0) {
        if (key != PDD_KEY_TOGGLE)
            return 0;
        pdd->openSection = g_last;
        V.weapon = V.item = 0;
        return 1;
    }
    if (key == PDD_KEY_BACK && pdd->openSection == PDD_LINK && V.noteOpen) {
        V.noteOpen = 0;
        return 1;
    }
    if (key == PDD_KEY_TOGGLE || key == PDD_KEY_BACK) {
        if (pdd->openSection < PDD_SECTIONS)
            g_last = pdd->openSection;
        pdd->openSection = -1;
        V.noteOpen = 0;
        return 1;
    }
    if (key == PDD_KEY_PREV || key == PDD_KEY_NEXT) {
        pdd->openSection = (pdd->openSection + (key == PDD_KEY_NEXT ? 1 : PDD_SECTIONS - 1)) %
                           PDD_SECTIONS;
        return 1;
    }
    switch (pdd->openSection) {
    case PDD_WEAPON: V.weapon += key == PDD_KEY_ENTER ? 0 : d; break;
    case PDD_ITEM:   V.item += key == PDD_KEY_ENTER ? 0 : d; break;
    case PDD_ARMOUR:
        if (stat != NULL && key != PDD_KEY_ENTER)
            rotate(k_armour, COUNT(k_armour), (uint32_t)stat->stat7, &V.armour, d);
        break;
    case PDD_ENEMY:
        if (stat != NULL && key != PDD_KEY_ENTER)
            rotate(k_enemy, COUNT(k_enemy), (uint32_t)stat->stat6, &V.enemy, d);
        break;
    case PDD_MAP:
        if (key != PDD_KEY_ENTER)
            turn_page(&pdd->maps, d);
        break;
    case PDD_LINK:
        if (pdd->notes.count == 0)
            break;
        if (key == PDD_KEY_ENTER) {
            V.noteOpen = !V.noteOpen;
        } else if (pdd->notes.current + d >= 0 && pdd->notes.current + d < pdd->notes.count) {
            pdd->notes.current += d;
        }
        if (V.noteOpen)
            pdd->notes.seen[pdd->notes.current] = 1u;
        break;
    case PDD_NOTES:
        (void)Hud_Effects_ChatScroll(d < 0 ? HUD_CHAT_SCROLL_UP : HUD_CHAT_SCROLL_DOWN);
        break;
    default: break;
    }
    return 1;
}
