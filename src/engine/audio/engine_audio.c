/*
 * engine_audio.c — entity-routed sound provider (pcode sound prims -> mixer).
 * See engine_audio.h for the contract and the SND_Play citations.
 *
 * Provenance: spec-derived (GPL v2 posture), see engine_audio.h.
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

/* SND_Play's per-emitter concurrency cap (decomp 107992, branch 108006-108019).
 * Walking channels in ascending index order, every matching (emitter, loop-flag)
 * channel past the stop threshold is stopped before the new one is allocated.
 * The threshold is 2 (two survivors + the new channel = 3) unless the emitter's
 * render flags carry bit 0x04000000, which raises it to 5 (five + new = 6). The
 * flags come from the host seam; with no seam the threshold stays 2. */
#define ENGINE_AUDIO_CAP6_FLAG  0x04000000u
#define ENGINE_AUDIO_CAP_STOP_3 2
#define ENGINE_AUDIO_CAP_STOP_6 5

/* The SEQ sound records are copied here at load, so the provider never depends
 * on the shared SEQ registry staying mounted. The engine SEQ subsystem (slot 6)
 * owns that registry; this lane only borrows it and never shuts down a blob it
 * did not load. */
#define EAG_MAX_SOUNDS AUDIO_MAX_SOUNDS
#define EAG_NAME_MAX   32     /* retail max is 9; headroom, logged if exceeded */

static struct EntityPool *g_pool;

/* Host seam supplying the render flags for an emitter (see the header). NULL =
 * no seam, which keeps the fixed 3-channel cap. The provider passes the emitter
 * index it already holds; the host owns the emitter-index -> render-record map. */
static EngineAudioRenderFlagsFn g_render_flags_fn;
static void *g_render_flags_user;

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
static int g_voice_priority[AUDIO_MAX_VOICES + 1];
static int g_voice_loop[AUDIO_MAX_VOICES + 1];
static int g_voice_handle[AUDIO_MAX_VOICES + 1];
static double g_last_refresh = -1.0;
static float  g_snd_pow = AUDIO_SND_POW_DEFAULT;

#define ENGINE_AUDIO_BACKGROUND 10        /* the least important priority */
#define ENGINE_AUDIO_REACH      8000.0f   /* 0x4e4e34 */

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

/* Copy the SEQ sound records into audio-owned storage. If the registry is not
 * loaded (a standalone audio test), this call loads it transiently with
 * Seq_Init and releases it with Seq_Shutdown after the copy; when the engine
 * already owns it (the normal boot order: SEQ slot 6 before AUD slot 10), the
 * blob is left alone. This lane never frees an engine-owned registry. */
static void load_sound_table(void)
{
    int n, i;
    int was_loaded;
    int truncated = 0;

    g_snd_count = 0;
    was_loaded = Seq_IsLoaded();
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
    g_voice_priority[voice] = 0;
    g_voice_loop[voice] = 0;
    g_voice_handle[voice] = -1;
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

void EngineAudio_SetRenderFlagsProvider(EngineAudioRenderFlagsFn fn, void *user)
{
    g_render_flags_fn = fn;
    g_render_flags_user = user;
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

/* Retail snd_pow analogue (audio §6/§11). The retail cvar ships no documented
 * clamp, so this is a port-chosen safety seam: reject non-finite input (keep
 * the current value) and clamp finite input to a positive range so the
 * attenuation stays monotonic and pow(distance, snd_pow) stays well-defined at
 * distance 0. The coordinator binds the retail cvar to this setter. */
void EngineAudio_SetSoundPower(float sndPow)
{
    if (!isfinite(sndPow))
        return;
    if (sndPow < ENGINE_AUDIO_SND_POW_MIN)
        sndPow = ENGINE_AUDIO_SND_POW_MIN;
    else if (sndPow > ENGINE_AUDIO_SND_POW_MAX)
        sndPow = ENGINE_AUDIO_SND_POW_MAX;
    g_snd_pow = sndPow;
}

float EngineAudio_SoundPower(void)
{
    return g_snd_pow;
}

int EngineAudio_Init(void)
{
    EngineAudio_SetListener(SCENE_SPAWN_X, SCENE_SPAWN_Y,
                            SCENE_SPAWN_Z + SCENE_FOLLOW_HEIGHT_DEFAULT,
                            ENGINE_AUDIO_SPAWN_PAN_YAW);
    clear_all_voice_maps();
    g_active = 1;
    g_last_refresh = -1.0;
    g_snd_pow = AUDIO_SND_POW_DEFAULT;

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
    g_render_flags_fn = NULL;
    g_render_flags_user = NULL;
    g_snd_count = 0;
    g_active = 1;
    Audio_Shutdown();
}

void EngineAudio_RefreshPositions(void)
{
    int v;

    for (v = 1; v <= AUDIO_MAX_VOICES; v++) {
        const Entity *e;
        float origin[3];
        float dx, dy, dz, distance;

        if (g_voice_entity[v] < 0 || !Audio_IsVoiceActive(v))
            continue;
        if (g_pool == NULL || !Entity_IsLive(g_pool, g_voice_entity[v]))
            continue;
        e = Entity_ConstAt(g_pool, g_voice_entity[v]);
        if (e == NULL)
            continue;
        Entity_GetOrigin(e, origin);
        dx = origin[0] - g_listener_x;
        dy = origin[1] - g_listener_y;
        dz = origin[2] - g_listener_z;
        distance = fabsf(dx) + fabsf(dy) + fabsf(dz);
        (void)Audio_SetVoiceAt(v,
                               Audio_AttenuationCentibels(distance,
                                                          g_voice_priority[v],
                                                          g_snd_pow),
                               Audio_PanFromOffset(dx, dy, g_listener_yaw));
    }
}

void EngineAudio_Update(void)
{
    int v;
    double now;

    /* Retail SND_Update runs the whole refresh once per 10 Hz: reap finished
     * voices, then rewrite the positional volume/pan. A dead emitter is not
     * stopped here: audio §6 freezes its channel at the last volume/pan (the
     * refresh skips it). Doing the reap at the same cadence keeps voice reuse
     * semantics aligned. */
    now = PAL_Time_Seconds();
    if (g_last_refresh >= 0.0 && now - g_last_refresh < 0.1)
        return;
    g_last_refresh = now;

    Audio_Update();
    for (v = 1; v <= AUDIO_MAX_VOICES; v++) {
        if (g_voice_entity[v] < 0)
            continue;
        if (!Audio_IsVoiceActive(v) ||
            Audio_VoiceSound(v) != g_voice_handle[v]) {
            clear_voice_map(v);            /* finished or reused externally */
            continue;
        }
    }
    EngineAudio_RefreshPositions();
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

/* A voice for a new sound when all are taken. PINNED (SND_AllocChannel 0x476600): the first
 * channel with a priority 10 sound, or the last channel if there is none, and only when the new
 * sound is more important, i.e. has the smaller number. */
static void make_room(int priority)
{
    const int most = Audio_MaxVoices();
    int       v = 1;

    if (Audio_ActiveVoices() < most)
        return;
    while (v < most && g_voice_priority[v] != ENGINE_AUDIO_BACKGROUND)
        v++;
    if (g_voice_priority[v] <= priority)
        return;
    Audio_Stop(v);
    clear_voice_map(v);
}

/*
 * The shared body of both public entries. `pos` selects where the SPAWN
 * distance/pan come from: a non-NULL `pos` is a caller-supplied world origin,
 * NULL reads the emitter's origin out of the entity pool (the pcode behaviour).
 * Nothing else differs between the two callers — the stop forms, the snd_active
 * gate, the force negation, the negative-id stop-then-restart, the emitter
 * liveness gate, the SEQ lookup, the (emitter, sound) dedup and the per-emitter
 * cap are shared, so the two entries cannot drift apart.
 */
static int sound_event(int entityIndex, int soundIndex, int mode, const float *pos)
{
    const Entity *e;
    float origin[3];
    float dx, dy, dz, distance;
    const uint8_t *params;
    char path[64];
    int priority, instances, loop;
    int handle, voice, v;
    int restart = 0;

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
    if (pos != NULL) {
        /* The caller owns the position (the §7 SOUND_START wire carries its own
         * world origin, i[2..4], and retail passes it to SND_Play as param_3).
         * The emitter is still the entity index, so only the origin source
         * changes; the liveness gate above is deliberately NOT bypassed. */
        origin[0] = pos[0];
        origin[1] = pos[1];
        origin[2] = pos[2];
    } else {
        Entity_GetOrigin(e, origin);
    }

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

    /* Manhattan (audio §6). PINNED (0x476190): the server sends a sound to nobody it would not
     * reach; loops go out all the same, unless they are background. Retail measures from the
     * player and not from the camera above him; at more than 5600 units that is no matter. */
    dx = origin[0] - g_listener_x;
    dy = origin[1] - g_listener_y;
    dz = origin[2] - g_listener_z;
    distance = fabsf(dx) + fabsf(dy) + fabsf(dz);
    if ((!loop || priority == ENGINE_AUDIO_BACKGROUND) &&
        powf(distance, g_snd_pow) > ENGINE_AUDIO_REACH)
        return 0;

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

    /* SND_Play's per-emitter loop-flag cap: walking channels in index order,
     * every matching channel past the stop threshold is stopped, then the new one
     * is allocated into a freed slot. Net effect: the lowest `stop_at` matching
     * channel indices survive plus the new channel; this is not an oldest-play
     * eviction. The threshold is 2 (3 total) unless the host seam reports the
     * emitter's render flags with bit 0x04000000 set, which raises it to 5
     * (6 total) — the retail branch at decomp 108006-108019. */
    {
        int count = 0, vv;
        int stop_at = ENGINE_AUDIO_CAP_STOP_3;

        if (g_render_flags_fn != NULL &&
            (g_render_flags_fn(entityIndex, g_render_flags_user)
             & ENGINE_AUDIO_CAP6_FLAG) != 0)
            stop_at = ENGINE_AUDIO_CAP_STOP_6;

        for (vv = 1; vv <= AUDIO_MAX_VOICES; vv++) {
            if (g_voice_entity[vv] != entityIndex ||
                g_voice_loop[vv] != loop ||
                !Audio_IsVoiceActive(vv))
                continue;
            count++;
            if (count > stop_at) {
                Audio_Stop(vv);
                clear_voice_map(vv);
            }
        }
    }

    make_room(priority);
    voice = Audio_Play(handle,
                       Audio_AttenuationCentibels(distance, priority,
                                                  g_snd_pow),
                       Audio_PanFromOffset(dx, dy, g_listener_yaw),
                       loop);
    if (voice >= 1 && voice <= AUDIO_MAX_VOICES) {
        g_voice_entity[voice] = entityIndex;
        g_voice_sound[voice] = soundIndex;
        g_voice_priority[voice] = priority;
        g_voice_loop[voice] = loop;
        g_voice_handle[voice] = handle;
        return voice;
    }
    return 0;
}

int EngineAudio_SoundLoops(int soundIndex)
{
    if (g_snd_count == 0)
        load_sound_table();
    return soundIndex >= 0 && soundIndex < g_snd_count && (g_snd_params[soundIndex][2] & 1u) != 0u;
}

int EngineAudio_Reaches(int soundIndex, const float at[3], const float ear[3])
{
    const float distance = fabsf(at[0] - ear[0]) + fabsf(at[1] - ear[1]) + fabsf(at[2] - ear[2]);

    if (EngineAudio_SoundLoops(soundIndex) && (int)g_snd_params[soundIndex][0] != ENGINE_AUDIO_BACKGROUND)
        return 1;
    return powf(distance, g_snd_pow) <= ENGINE_AUDIO_REACH;
}

int EngineAudio_SoundProvider(void *user, int entityIndex, int soundIndex,
                              int mode)
{
    (void)user;
    return sound_event(entityIndex, soundIndex, mode, NULL);
}

int EngineAudio_PlaySoundAt(int emitter, int soundIndex, int mode,
                            const float worldPos[3])
{
    return sound_event(emitter, soundIndex, mode, worldPos);
}

int EngineAudio_PlayPlain(const char *path)
{
    int h;

    if (!g_active)
        return 0;
    h = Audio_LoadSound(path);
    return h >= 0 && Audio_PlayPlain(h) == 0 ? 0 : -1;
}
