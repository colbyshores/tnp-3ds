/*
 * world_players.c — player table and level-name table. See world_players.h for the
 * retail layout and the host contract.
 *
 * Provenance: spec-derived (GPL v2 posture), see world_players.h.
 */
#include "world_players.h"

#include <stddef.h>
#include <string.h>

/* Read out of the retail image at 0x518410 (name) / 0x51841a (title). */
static const struct { const char *name, *title; } g_levels[WORLD_LEVEL_COUNT] = {
    { "",         "San Antonio" },
    { "COMPANY",  "Martech Industries, Inc." },
    { "PRISON",   "Bradley Correctional Institute" },
    { "DOWNTOWN", "Crown Plaza" },
    { "TRANSIT",  "Bryce Transit Terminal" },
    { "SEWER",    "Waste Treatment Plant #4" },
    { "ZOO",      "Metropolitan Zoo" },
    { "NUCLEAR",  "Hook-Star Nuclear Works" },
    { "MDEPOT",   "Hord Munitions Storage Facility" },
    { "BAMC",     "Biessman Army Medical Center" },
    { "MCC",      "MacArthur Intelligence Center" },
    { "CAMPUS",   "Lone Star Remedial University" },
    { "RIVER",    "River Walk Park" },
    { "MALL",     "MastaMall" },
    { "MISSION",  "Marycrest Mission District" },
    { "CATHEDRA", "St. Wilbur's Salvation Station" },
    { "ILABS",    "TCM Industrial Park" },
    { "PROVING",  "Halsted Proving Grounds" },
    { "COLOSSUS", "Colossus Complex" },
    { "DOME",     "The Dome" },
    { "GENERATE", "Dome Generator" }
};

static void player_clear(WorldPlayer *p)
{
    memset(p, 0, sizeof *p);
    p->entity = -1;
    p->cameraEntity = -1;
}

void World_PlayersInit(WorldPlayers *wp)
{
    int i;

    if (wp == NULL)
        return;
    memset(wp, 0, sizeof *wp);
    for (i = 0; i < WORLD_PLAYERS_MAX; i++)
        player_clear(&wp->p[i]);
}

void World_PlayersLevelReset(WorldPlayers *wp)
{
    int i;

    if (wp == NULL)
        return;
    for (i = 0; i < WORLD_PLAYERS_MAX; i++) {
        wp->p[i].entity = -1;
        wp->p[i].cameraEntity = -1;
        wp->p[i].score = 0;
    }
    for (i = 0; i < WORLD_TEAMS_MAX; i++)
        wp->team[i].score = 0;
}

int World_PlayerJoin(WorldPlayers *wp, int netId, const char *name, int team)
{
    int i;

    if (wp == NULL)
        return -1;
    for (i = 0; i < WORLD_PLAYERS_MAX; i++) {
        WorldPlayer *p = &wp->p[i];

        if (p->allocated)
            continue;
        player_clear(p);
        p->allocated = 1;
        p->active = 1;
        p->netId = netId;
        p->team = team;
        if (name != NULL)
            strncpy(p->name, name, sizeof p->name - 1u);
        return i;
    }
    return -1;
}

int World_PlayerSpawned(WorldPlayers *wp, int slot, int entity, float levelClock)
{
    if (wp == NULL || slot < 0 || slot >= WORLD_PLAYERS_MAX || !wp->p[slot].allocated)
        return -1;
    wp->p[slot].active = 1;
    wp->p[slot].state = 0;
    wp->p[slot].entity = entity;
    wp->p[slot].enterTime = levelClock;
    return 0;
}

void World_PlayerEntityGone(WorldPlayers *wp, int entity)
{
    int i;

    if (wp == NULL || entity < 0)
        return;
    for (i = 0; i < WORLD_PLAYERS_MAX; i++) {
        if (wp->p[i].entity == entity)
            wp->p[i].entity = -1;
        if (wp->p[i].cameraEntity == entity)
            wp->p[i].cameraEntity = -1;
    }
}

void World_PlayerLeave(WorldPlayers *wp, int slot)
{
    if (wp != NULL && slot >= 0 && slot < WORLD_PLAYERS_MAX)
        player_clear(&wp->p[slot]);
}

int World_PlayerForEntity(const WorldPlayers *wp, int entity)
{
    int i;

    if (wp == NULL || entity < 0)
        return -1;
    for (i = 0; i < WORLD_PLAYERS_MAX; i++) {
        const WorldPlayer *p = &wp->p[i];

        if (p->active && p->state == 0 && p->entity == entity)
            return i;
    }
    return -1;
}

const char *World_LevelName(int level)
{
    return (level >= 0 && level < WORLD_LEVEL_COUNT) ? g_levels[level].name : NULL;
}

const char *World_LevelTitle(int level)
{
    return (level >= 0 && level < WORLD_LEVEL_COUNT) ? g_levels[level].title : NULL;
}

int World_LevelForName(const char *mapName)
{
    int i;

    if (mapName == NULL || mapName[0] == '\0')
        return -1;
    for (i = 1; i < WORLD_LEVEL_COUNT; i++) {
        const char *a = g_levels[i].name, *b = mapName;

        /* Table names are upper case. */
        while (*a != '\0' && *a == ((*b >= 'a' && *b <= 'z') ? *b - 32 : *b)) {
            a++;
            b++;
        }
        if (*a == '\0' && *b == '\0')
            return i;
    }
    return -1;
}
