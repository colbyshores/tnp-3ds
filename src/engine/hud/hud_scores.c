/*
 * hud_scores.c - see hud_scores.h.
 *
 * Provenance: spec-derived (GPL v2 posture), see hud_scores.h.
 */
#include "hud_scores.h"

#include <stdio.h>
#include <string.h>

#include "text/text.h"

static int g_shown;

void Hud_Scores_Show(int on) { g_shown = on != 0; }
int  Hud_Scores_Shown(void)  { return g_shown; }

const char *Hud_Scores_Game(int game)
{
    static const char *const name[] = { "", "Kill at will", "Strike Force", "Assassin", "Arsenal", "Capture Crystal", "Stockpile" };

    return game > 0 && game < (int) (sizeof name / sizeof name[0]) ? name[game] : "";
}

int Hud_Scores_List(const WorldPlayers *wp, int game, int local, Hud_Score out[HUD_SCORES_MOST])
{
    int i, k, n = 0;

    for (i = 0; wp != NULL && i < WORLD_PLAYERS_MAX && n < HUD_SCORES_MOST; i++) {
        const WorldPlayer *p = &wp->p[i];
        Hud_Score          s;

        if (!p->active)
            continue;
        memset(&s, 0, sizeof s);
        s.player = i;
        s.points = p->score;
        s.here = i == local;
        s.hasMore = game >= 4 && game <= 6;
        if (s.hasMore) {                  /* two numbers in one: 0x4185e0 takes them apart like this */
            s.points = p->score & 0xffff;
            s.more = p->score / 65536;
        }
        snprintf(s.name, sizeof s.name, s.here ? "[%.15s]" : "%.15s", p->name);
        for (k = n; k > 0 && out[k - 1].points < s.points; k--)
            out[k] = out[k - 1];
        out[k] = s;
        n++;
    }
    return n;
}

uint32_t Hud_Scores_Signature(const WorldPlayers *wp, int game, int local)
{
    Hud_Score      s[HUD_SCORES_MOST];
    const int      n = Hud_Scores_List(wp, game, local, s);
    uint32_t       h = 2166136261u ^ (uint32_t) (game * 32 + n);
    const uint8_t *p;
    int            i;
    size_t         k;

    for (i = 0; i < n; i++) {
        h = (h ^ (uint32_t) s[i].points) * 16777619u;
        h = (h ^ (uint32_t) s[i].more) * 16777619u;
        for (p = (const uint8_t *) s[i].name, k = 0; p[k] != 0u; k++)
            h = (h ^ p[k]) * 16777619u;
    }
    return h;
}

static int right(uint8_t *fb, int w, int h, int x, int y, const char *s, const TextFont *f)
{ return Text_Draw(fb, w, h, x - Text_Measure(s, f), y, s, f, -1); }

int Hud_Scores_Draw(uint8_t *fb, int w, int h, const WorldPlayers *wp, int game, int local, const char *heading,
                    const TextFont *font)
{
    Hud_Score s[HUD_SCORES_MOST];
    char      line[64];
    const int n = Hud_Scores_List(wp, game, local, s);
    const int step = font != NULL ? font->lineHeight + 2 : 0, left = w / 2 - 128, end = w / 2 + 128;      /* room for the longest of both */
    int       y = (h - (n + 3) * step) / 2, i, k, drawn = 0;

    if (fb == NULL || font == NULL || n == 0)
        return 0;
    for (k = y - 4; k < y + (n + 3) * step + 2; k++)      /* black behind it, or a bright floor swallows the letters */
        for (i = left - 6; i < end + 6; i++)
            if (k >= 0 && k < h && i >= 0 && i < w)
                fb[k * w + i] = 1u;
    snprintf(line, sizeof line, "%s", Hud_Scores_Game(game));
    drawn += Text_Draw(fb, w, h, w / 2 - Text_Measure(line, font) / 2, y, line, font, -1);
    snprintf(line, sizeof line, "%.20s", heading != NULL ? heading : "");
    drawn += Text_Draw(fb, w, h, w / 2 - Text_Measure(line, font) / 2, y + step, line, font, -1);
    y += 3 * step;
    for (i = 0; i < n; i++, y += step) {
        drawn += Text_Draw(fb, w, h, left, y, s[i].name, font, -1);
        if (s[i].hasMore)
            snprintf(line, sizeof line, "%d(%d)", s[i].points, s[i].more);
        else
            snprintf(line, sizeof line, "%d", s[i].points);
        drawn += right(fb, w, h, end, y, line, font);
    }
    return drawn;
}
