/*
 * engine_audio.c — entity-routed sound provider (pcode sound prims -> mixer).
 * See engine_audio.h for the contract and the SND_Play citations.
 */
#include "engine_audio.h"

#include "audio.h"
#include "entity/entity.h"
#include "seq/seq.h"
#include "scene/scene.h"
#include "pcode/prims.h"
#include "pal.h"

#include <math.h>
#include <limits.h>

/* SND_Play's pan yaw is DAT_006b8088. At the COMPANY spawn it reads -180 deg
 * while the view heading is -Y (-90 deg): the field is NOT the view yaw
 * (research/reference/SPAWN_CAMERA_LIVE.md). Only the spawn value is pinned;
 * movement will replace this when the player camera actor is modelled. */
#define ENGINE_AUDIO_SPAWN_PAN_YAW (-3.14159265358979f)

/* The SEQ sound records are copied here at load, so the provider never depends
 * on the shared SEQ registry staying mounted (the scene brackets its own
 * Seq_Init/Seq_Shutdown around every render pass). */
#define EAG_MAX_SOUNDS AUDIO_MAX_SOUNDS
#define EAG_NAME_MAX   32     /* retail max is 9; headroom, logged if exceeded */

static struct EntityPool *g_pool;

static float g_listener_x;
static float g_listener_y;
static float g_listener_z;
static float g_listener_yaw;
static int   g_active = 1;

static char    g_snd_name[EAG_MAX_SOUNDS][EAG_NAME_MAX];
static uint8_t g_snd_params[EAG_MAX_SOUNDS][3];
static int     g_snd_count;

/* Which (emitter, sound index) each mixer voice is playing, for SND_Play's
 * dedup and for stop-by-emitter. -1 = unused. */
static int g_voice_entity[AUDIO_MAX_VOICES + 1];
static int g_voice_sound[AUDIO_MAX_VOICES + 1];

static int copy_name(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    if (cap == 0)
        return 1;
    while (src != NULL && src[i] != '\0' && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
    return (src != NULL && src[i] != '\0');
}

/* Copy the SEQ sound records into audio-owned storage. Seq_Init/Seq_Shutdown
 * are used as a transient load: this owns the blob only for the duration of
 * the copy, so scene render passes (which bracket the same global registry)
 * see no ownership conflict. */
static void load_sound_table(void)
{
    int n, i;
    int was_loaded;
    int truncated = 0;

    g_snd_count = 0;
    was_loaded = (Seq_SoundCount() > 0);
    if (!was_loaded) {
        if (Seq_Init() != SEQ_OK)
            return;
    }
    n = Seq_SoundCount();
    if (n > EAG_MAX_SOUNDS) {
        PAL_Log("AUD: SEQ sound table exceeds the 450-slot mixer; extra records ignored");
        n = EAG_MAX_SOUNDS;
    }
    for (i = 0; i < n; i++) {
        uint8_t p[3];
        if (copy_name(g_snd_name[i], EAG_NAME_MAX, Seq_SoundName(i)))
            truncated = 1;
        if (!Seq_SoundParams(i, p))
            p[0] = p[1] = p[2] = 0;
        g_snd_params[i][0] = p[0];
        g_snd_params[i][1] = p[1];
        g_snd_params[i][2] = p[2];
    }
    if (truncated)
        PAL_Log("AUD: a SEQ sound name exceeded the provider buffer and was truncated");
    g_snd_count = n;
    /* Only release the registry if this call loaded it; another owner's copy
     * (e.g. a scene render pass) is left alone. */
    if (!was_loaded)
        Seq_Shutdown();
}

static void clear_voice_map(int voice)
{
    if (voice < 0 || voice > AUDIO_MAX_VOICES)
        return;
    g_voice_entity[voice] = -1;
    g_voice_sound[voice] = -1;
}

static void clear_all_voice_maps(void)
{
    int v;
    for (v = 0; v <= AUDIO_MAX_VOICES; v++)
        clear_voice_map(v);
}

void EngineAudio_SetEntityPool(struct EntityPool *pool)
{
    g_pool = pool;
}

void EngineAudio_SetListener(float x, float y, float z, float panYawRadians)
{
    g_listener_x = x;
    g_listener_y = y;
    g_listener_z = z;
    g_listener_yaw = panYawRadians;
}

void EngineAudio_SetActive(int on)
{
    g_active = on ? 1 : 0;
}

int EngineAudio_Init(void)
{
    EngineAudio_SetListener(SCENE_SPAWN_X, SCENE_SPAWN_Y,
                            SCENE_SPAWN_Z + SCENE_FOLLOW_HEIGHT_DEFAULT,
                            ENGINE_AUDIO_SPAWN_PAN_YAW);
    clear_all_voice_maps();
    g_active = 1;

    if (Audio_Init(11025, AUDIO_MAX_VOICES) != AUDIO_OK) {
        PAL_Log("AUD: mixer unavailable; sound events are inert");
        return -1;
    }
    load_sound_table();
    return 0;
}

void EngineAudio_Shutdown(void)
{
    clear_all_voice_maps();
    g_pool = NULL;
    g_snd_count = 0;
    g_active = 1;
    Audio_Shutdown();
}

void EngineAudio_Update(void)
{
    int v;
    Audio_Update();
    for (v = 1; v <= AUDIO_MAX_VOICES; v++) {
        if (g_voice_entity[v] >= 0 && !Audio_IsVoiceActive(v))
            clear_voice_map(v);
    }
}

/* SND_Play's stop forms. These key on the stored actor id, so they work for a
 * destroyed entity too (SND_StopInstanceByChannel never checks liveness). */
static void stop_exact(int entity, int sound)
{
    int v;
    for (v = 1; v <= AUDIO_MAX_VOICES; v++) {
        if (g_voice_entity[v] != entity || g_voice_sound[v] != sound)
            continue;
        if (Audio_IsVoiceActive(v))
            Audio_Stop(v);
        clear_voice_map(v);
    }
}

static void stop_all_for(int entity)
{
    int v;
    for (v = 1; v <= AUDIO_MAX_VOICES; v++) {
        if (g_voice_entity[v] != entity)
            continue;
        if (Audio_IsVoiceActive(v))
            Audio_Stop(v);
        clear_voice_map(v);
    }
}

int EngineAudio_SoundProvider(void *user, int entityIndex, int soundIndex,
                              int mode)
{
    const Entity *e;
    float origin[3];
    float dx, dy, dz, distance;
    const uint8_t *params;
    char path[64];
    int priority, instances, loop;
    int handle, voice, v;
    int restart = 0;

    (void)user;

    /* stopSound (msg 0x29) uses SND_StopInstanceByChannel: sound -1 means every
     * channel of the emitter, any other id compares literally (a dead entity
     * still owns channels, so this runs before the liveness gate). It has no
     * snd_active gate, so it also runs while the provider is muted. */
    if (mode == PCODE_PRIM_SOUND_STOP) {
        if (soundIndex == -1)
            stop_all_for(entityIndex);
        else
            stop_exact(entityIndex, soundIndex);
        return 0;
    }

    if (!g_active)
        return 0;

    /* Retail: forceSound negates arg1 before the 0x28 router. SND_Play's
     * negative branch stops matching channels and then FALLS THROUGH to
     * SND_AllocChannel/DS_Play with the positive id: stop-then-restart. */
    if (mode == PCODE_PRIM_SOUND_FORCE) {
        if (soundIndex == INT_MIN)
            return 0;              /* negation is not representable */
        soundIndex = -soundIndex;
    }
    if (soundIndex == INT_MIN)
        return 0;                  /* -INT_MIN wraps; reject, never index it */
    if (soundIndex < 0) {
        stop_exact(entityIndex, -soundIndex);
        soundIndex = -soundIndex;
        restart = 1;
    }

    if (g_pool == NULL || !Entity_IsLive(g_pool, entityIndex))
        return 0;
    e = Entity_ConstAt(g_pool, entityIndex);
    if (e == NULL)
        return 0;
    Entity_GetOrigin(e, origin);

    if (g_snd_count == 0) {
        load_sound_table();
        if (g_snd_count == 0)
            return 0;
    }
    if (soundIndex < 0 || soundIndex >= g_snd_count)
        return 0;
    params = g_snd_params[soundIndex];
    priority  = (int)params[0];
    instances = (int)params[1];
    loop      = (int)(params[2] & 1u);

    {
        const char *nm = g_snd_name[soundIndex];
        size_t p = 0, i;
        const char *prefix = "sounds\\";
        const char *suffix = ".wav";
        for (i = 0; prefix[i] != '\0' && p + 1 < sizeof(path); i++)
            path[p++] = prefix[i];
        for (i = 0; nm[i] != '\0' && p + 1 < sizeof(path); i++)
            path[p++] = nm[i];
        for (i = 0; suffix[i] != '\0' && p + 1 < sizeof(path); i++)
            path[p++] = suffix[i];
        path[p] = '\0';
    }

    handle = Audio_LoadSoundEx(path, instances);
    if (handle < 0)
        return 0;

    /* SND_Play dedups (actor, sound) on the positive path only; a negative id
     * has already restarted. */
    if (!restart) {
        for (v = 1; v <= AUDIO_MAX_VOICES; v++) {
            if (g_voice_entity[v] == entityIndex &&
                g_voice_sound[v] == soundIndex &&
                Audio_IsVoiceActive(v))
                return 0;
        }
    }

    dx = origin[0] - g_listener_x;
    dy = origin[1] - g_listener_y;
    dz = origin[2] - g_listener_z;
    distance = fabsf(dx) + fabsf(dy) + fabsf(dz);   /* Manhattan (audio §6) */

    voice = Audio_Play(handle,
                       Audio_AttenuationCentibels(distance, priority,
                                                  AUDIO_SND_POW_DEFAULT),
                       Audio_PanFromOffset(dx, dy, g_listener_yaw),
                       loop);
    if (voice >= 1 && voice <= AUDIO_MAX_VOICES) {
        g_voice_entity[voice] = entityIndex;
        g_voice_sound[voice] = soundIndex;
        return voice;
    }
    return 0;
}
