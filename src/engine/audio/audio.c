/*
 * audio.c — Take No Prisoners (Vampire engine) audio mixer + sound loading.
 *
 * Engine-side mixer policy above the PAL DirectSound seam. See audio.h for the
 * full scope statement and per-claim citations to
 * research/notes/analysis/audio-subsystem.md; this file repeats a citation only
 * where a choice was made.
 *
 * State is static (the original's mixer tables were .data/BSS, not zone memory —
 * audio §7), so no dynamic allocation is needed and the only platform calls are
 * PAL_Audio_*, Resource_LoadFile/Resource_Free, and PAL_Log.
 *
 * Provenance: spec-derived (GPL v2 posture), see audio.h.
 */
#include "audio.h"

#include "pal.h"
#include "resource.h"

#include <math.h>
#include <string.h>

_Static_assert(AUDIO_MAX_INSTANCES == 10, "instances[10], audio §5");
_Static_assert(AUDIO_CB_MIN == -10000, "DirectSound minimum centibels, audio §5");

/* ------------------------------------------------------------------ */
/* Records                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    int used;
    int loaded;                 /* PAL_Audio_LoadSound succeeded          */
    int from_wav;               /* registered via Audio_LoadSound         */
    int format_mismatch;        /* real fmt is not 8-bit mono (audio §5)  */
    int instances;
    char name[AUDIO_NAME_MAX];
    audio_wavfmt fmt;
} audio_sound;

typedef struct {
    int active;
    int sound;                  /* sound slot, -1 free                    */
    int instance;               /* PAL instance index, -1 free            */
    int loop;
    int centibels;
    int pan;
} audio_voice;

static struct {
    int ready;
    int rate;
    int maxVoices;              /* usable voices, 1..AUDIO_MAX_VOICES     */
    float master;
    audio_sound sounds[AUDIO_MAX_SOUNDS];
    audio_voice voices[AUDIO_MAX_VOICES + 1]; /* index 0 reserved, audio §2 */
} aud;

/* How 16-bit clips are read (audio.h, Audio_SetWav16). Outside `aud`, which
 * Audio_Init clears: the setting outlives the device. */
static int g_wav16 = 1;

/* ------------------------------------------------------------------ */
/* Small helpers (no libc formatting: PAL_Log takes a fixed string)    */
/* ------------------------------------------------------------------ */

static void audio_log(const char *msg)
{
    PAL_Log(msg);
}

static int audio_ci_equal(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void audio_copy_name(char *dst, const char *src)
{
    size_t i = 0;
    if (!src) { dst[0] = '\0'; return; }
    for (; i + 1u < AUDIO_NAME_MAX && src[i] != '\0'; i++)
        dst[i] = src[i];
    dst[i] = '\0';
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int fourcc(const uint8_t *p, const char *s)
{
    return p[0] == (uint8_t)s[0] && p[1] == (uint8_t)s[1] &&
           p[2] == (uint8_t)s[2] && p[3] == (uint8_t)s[3];
}

/* ------------------------------------------------------------------ */
/* WAV header parse (audio §5: the engine's only WAV parser scanned for */
/* the `data` chunk; the port also reads the real `fmt ` fields).       */
/* ------------------------------------------------------------------ */

static int audio_parse_wav(const uint8_t *buf, size_t len, audio_wavfmt *out)
{
    size_t pos;
    int have_fmt = 0, have_data = 0;

    memset(out, 0, sizeof(*out));
    if (len < 12u) return -1;
    if (!fourcc(buf, "RIFF") || !fourcc(buf + 8, "WAVE")) return -1;

    pos = 12u;
    while (pos + 8u <= len) {
        size_t body = pos + 8u;
        uint32_t csz = rd32(buf + pos + 4);

        /* Clamp a truncated / lying chunk length to what is actually present,
         * avoiding size_t overflow on a huge declared size. The comparison is
         * done in size_t; a >4 GiB buffer simply means the 32-bit chunk length
         * is never the limiting term. */
        if ((size_t)csz > len - body)
            csz = (uint32_t)(len - body);

        if (fourcc(buf + pos, "fmt ")) {
            if (csz >= 16u) {
                out->format        = rd16(buf + body + 0);
                out->channels      = rd16(buf + body + 2);
                out->sampleRate    = (int)rd32(buf + body + 4);
                out->bitsPerSample = rd16(buf + body + 14);
                have_fmt = 1;
            }
        } else if (fourcc(buf + pos, "data")) {
            out->dataOffset = body;
            out->dataLen    = (size_t)csz;
            have_data = 1;
        }
        /* RIFF chunks are word-aligned (padded to an even byte). */
        pos = body + (size_t)csz + ((size_t)csz & 1u);
    }

    if (!have_fmt || !have_data) return -1;
    if (out->dataLen == 0u) return -1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Sound table                                                         */
/* ------------------------------------------------------------------ */

static int audio_alloc_slot(void)
{
    int i;
    for (i = 0; i < AUDIO_MAX_SOUNDS; i++)
        if (!aud.sounds[i].used)
            return i;
    return -1;
}

static int audio_register(const char *name, const uint8_t *pcm, size_t len,
                          int rate, int channels, int bits, int instances,
                          int from_wav, const audio_wavfmt *fmt)
{
    int slot;
    pal_result pr;
    audio_sound *s;

    if (!aud.ready) return AUDIO_ERR_NOTREADY;
    if (!pcm || len == 0u) return AUDIO_ERR_PARAM;
    if (instances < 1) instances = 1;
    /* The original logged then overran past instances[10] (audio §5); the PAL
     * rejects >10 and so do we — documented deviation. */
    if (instances > AUDIO_MAX_INSTANCES) return AUDIO_ERR_PARAM;

    /* Register is by name: a second registration of the same name would leak a
     * slot and make FindSound ambiguous. First registration wins (documented);
     * log it so a caller passing different PCM notices. */
    slot = Audio_FindSound(name);
    if (slot >= 0) {
        audio_log("Audio: duplicate sound name; first registration wins (requested data ignored)");
        return slot;
    }

    slot = audio_alloc_slot();
    if (slot < 0) return AUDIO_ERR_NOSLOT;

    pr = PAL_Audio_LoadSound(slot, pcm, len, instances);
    if (pr != PAL_OK) return AUDIO_ERR_MEMORY;

    s = &aud.sounds[slot];
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->loaded = 1;
    s->from_wav = from_wav;
    s->instances = instances;
    audio_copy_name(s->name, name);
    if (fmt) s->fmt = *fmt;
    /* audio §5: the original forced every clip to 8-bit mono; a clip that is not
     * is the ROCKS.WAV defect. Flag it (do not hide it). */
    s->format_mismatch = (bits != 8 || channels != 1);
    (void)rate; /* rate is the PAL init rate; per-clip rate is not resampled (PD-resample) */
    return slot;
}

int Audio_RegisterPcm(const char *name, const uint8_t *pcm, size_t len,
                      int rate, int channels, int bits, int instances)
{
    audio_wavfmt f;
    memset(&f, 0, sizeof(f));
    f.format = 1;
    f.channels = channels;
    f.sampleRate = rate;
    f.bitsPerSample = bits;
    f.dataLen = len;
    return audio_register(name, pcm, len, rate, channels, bits, instances, 0, &f);
}

/* A clip the 1997 loader misread and this one can read: 16-bit mono PCM. */
static int audio_is_pcm16(const audio_wavfmt *f)
{
    return f->format == 1 && f->channels == 1 && f->bitsPerSample == 16;
}

/* 16-bit signed little-endian samples to 8-bit unsigned, rounded, in place (the
 * write never passes the read). Returns the new length in bytes. */
static size_t audio_pcm16_to_8(uint8_t *p, size_t len)
{
    size_t i, n = len / 2u;

    for (i = 0; i < n; i++) {
        uint32_t u = ((uint32_t)rd16(p + 2u * i) ^ 0x8000u) + 0x80u;
        p[i] = (uint8_t)(u > 0xffffu ? 0xffu : u >> 8);
    }
    return n;
}

int Audio_LoadSoundEx(const char *name, int instances)
{
    void *buf = NULL;
    size_t len = 0;
    resource_result rr;
    audio_wavfmt f;
    int slot, rc;

    if (!aud.ready) return AUDIO_ERR_NOTREADY;
    if (!name) return AUDIO_ERR_PARAM;

    rc = Audio_FindSound(name);
    if (rc >= 0) return rc;

    rr = Resource_LoadFile(name, &buf, &len);
    if (rr != RESOURCE_OK || !buf) return AUDIO_ERR_NOTFOUND;

    if (audio_parse_wav((const uint8_t *)buf, len, &f) != 0) {
        Resource_Free(buf);
        return AUDIO_ERR_FORMAT;
    }

    /* Retail copies the `data` bytes into an 8-bit buffer whatever the header says
     * (DS_LoadSound 0x4a67a0). The port does that too, except for 16-bit clips. */
    {
        uint8_t *pcm = (uint8_t *)buf + f.dataOffset;
        size_t   n = f.dataLen;

        if (audio_is_pcm16(&f)) {
            if (g_wav16 && n >= 2u)
                n = audio_pcm16_to_8(pcm, n);
            else
                audio_log("Audio: 16-bit WAV played as 8-bit (retail defect, snd_wav16 0)");
        } else if (f.bitsPerSample != 8 || f.channels != 1) {
            audio_log("Audio: WAV is neither 8-bit nor 16-bit mono; played as 8-bit mono");
        }
        slot = audio_register(name, pcm, n, f.sampleRate, f.channels,
                              f.bitsPerSample, instances, 1, &f);
    }
    Resource_Free(buf);
    return slot;
}

int Audio_LoadSound(const char *name)
{
    return Audio_LoadSoundEx(name, AUDIO_DEFAULT_INSTANCES);
}

void Audio_Unload(int sound)
{
    int v;
    if (sound < 0 || sound >= AUDIO_MAX_SOUNDS) return;
    if (!aud.sounds[sound].used) return;
    /* Stop any voices still using it first; the PAL frees the PCM, so a voice
     * left active would otherwise be a stale instance handle. */
    for (v = 0; v <= aud.maxVoices; v++)
        if (aud.voices[v].active && aud.voices[v].sound == sound) {
            PAL_Audio_Stop(aud.voices[v].sound, aud.voices[v].instance);
            aud.voices[v].active = 0;
            aud.voices[v].sound = -1;
            aud.voices[v].instance = -1;
        }
    PAL_Audio_FreeSound(sound);
    memset(&aud.sounds[sound], 0, sizeof(audio_sound));
}

void Audio_SetWav16(int on)
{
    int i;

    on = on ? 1 : 0;
    if (on == g_wav16)
        return;
    g_wav16 = on;
    /* Clips already in memory were read the other way: drop them, the next play
     * loads them again. */
    for (i = 0; i < AUDIO_MAX_SOUNDS; i++)
        if (aud.sounds[i].used && aud.sounds[i].from_wav &&
            audio_is_pcm16(&aud.sounds[i].fmt))
            Audio_Unload(i);
}

int Audio_Wav16(void)
{
    return g_wav16;
}

int Audio_FindSound(const char *name)
{
    int i;
    if (!name) return AUDIO_ERR_NOTFOUND;
    for (i = 0; i < AUDIO_MAX_SOUNDS; i++)
        if (aud.sounds[i].used && audio_ci_equal(aud.sounds[i].name, name))
            return i;
    return AUDIO_ERR_NOTFOUND;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

audio_result Audio_Init(int rate, int maxVoices)
{
    int i;
    pal_result pr;
    int rv, mv;

    memset(&aud, 0, sizeof(aud));
    for (i = 0; i <= AUDIO_MAX_VOICES; i++) {
        aud.voices[i].sound = -1;
        aud.voices[i].instance = -1;
    }

    rv = (rate > 0) ? rate : 11025;
    mv = (maxVoices > 0 && maxVoices <= AUDIO_MAX_VOICES) ? maxVoices
                                                          : AUDIO_MAX_VOICES;
    mv = mv < PAL_Audio_Voices() ? mv : PAL_Audio_Voices();

    pr = PAL_Audio_Init(rv, mv);
    if (pr != PAL_OK) {
        aud.ready = 0;
        return AUDIO_ERR_NOTREADY;
    }
    aud.rate = rv;
    aud.maxVoices = mv;
    aud.master = 1.0f;
    aud.ready = 1;
    return AUDIO_OK;
}

void Audio_Shutdown(void)
{
    if (aud.ready)
        PAL_Audio_Shutdown();
    memset(&aud, 0, sizeof(aud));
}

/* ------------------------------------------------------------------ */
/* Mapping laws (audio §6)                                             */
/* ------------------------------------------------------------------ */

int Audio_AttenuationCentibels(float distance, int priority, float snd_pow)
{
    double scale, db;

    if (priority < 1) priority = 1;
    if (priority > 10) priority = 10;
    if (!(snd_pow > 0.0f)) snd_pow = AUDIO_SND_POW_DEFAULT;
    if (!(distance >= 0.0f)) distance = 0.0f;

    scale = 0.5 + 0.1 * (double)priority;
    db = -scale * (double)powf(distance, snd_pow);

    /* audio §6: -8000 -> -10000 pre-clamp (see PD-attenuation), then the final
     * -10000 clamp that DS_SetVolume also applies (audio §5). */
    if (db <= (double)AUDIO_ATTEN_PRECLAMP) db = (double)AUDIO_CB_MIN;
    if (db < (double)AUDIO_CB_MIN) db = (double)AUDIO_CB_MIN;
    return (int)db;
}

int Audio_PanFromOffset(float dx, float dy, float listenerYaw)
{
    float d2;
    int p;

    d2 = dx * dx + dy * dy;
    if (d2 < AUDIO_PAN_MIN_DIST2) return 0; /* centred inside 48 units, audio §6 */

    p = (int)(cosf(atan2f(dy, dx) - listenerYaw) * 1000.0f);
    if (p < AUDIO_PAN_LEFT) p = AUDIO_PAN_LEFT;
    if (p > AUDIO_PAN_RIGHT) p = AUDIO_PAN_RIGHT;
    return p;
}

/* ------------------------------------------------------------------ */
/* Playback                                                            */
/* ------------------------------------------------------------------ */

int Audio_Play(int sound, int volume, int pan, int loop)
{
    int v;
    int inst = -1;
    pal_result pr;

    if (!aud.ready) return AUDIO_ERR_NOTREADY;
    if (sound < 0 || sound >= AUDIO_MAX_SOUNDS) return AUDIO_ERR_NOTFOUND;
    if (!aud.sounds[sound].used || !aud.sounds[sound].loaded)
        return AUDIO_ERR_NOTFOUND;

    if (volume > AUDIO_CB_FULL) volume = AUDIO_CB_FULL;
    if (volume < AUDIO_CB_MIN) volume = AUDIO_CB_MIN;
    if (pan < AUDIO_PAN_LEFT) pan = AUDIO_PAN_LEFT;
    if (pan > AUDIO_PAN_RIGHT) pan = AUDIO_PAN_RIGHT;

    /* Free-voice search: channel 0 is reserved (audio §2), scan 1..maxVoices. */
    for (v = 1; v <= aud.maxVoices; v++)
        if (!aud.voices[v].active)
            break;
    if (v > aud.maxVoices) return AUDIO_ERR_NOVOICE;

    /* Free-instance search is DS_Play's job (audio §5). */
    pr = PAL_Audio_Play(sound, &inst, loop);
    if (pr != PAL_OK || inst < 0) return AUDIO_ERR_NOINSTANCE;

    aud.voices[v].active = 1;
    aud.voices[v].sound = sound;
    aud.voices[v].instance = inst;
    aud.voices[v].loop = loop;
    aud.voices[v].centibels = volume;
    aud.voices[v].pan = pan;

    PAL_Audio_SetVolume(sound, inst, volume);
    PAL_Audio_SetPan(sound, inst, pan);
    return v;
}

int Audio_PlayPlain(int sound)
{
    int inst = -1;

    if (!aud.ready) return AUDIO_ERR_NOTREADY;
    if (sound < 0 || sound >= AUDIO_MAX_SOUNDS || !aud.sounds[sound].used || !aud.sounds[sound].loaded)
        return AUDIO_ERR_NOTFOUND;
    if (PAL_Audio_Play(sound, &inst, 0) != PAL_OK || inst < 0) return AUDIO_ERR_NOINSTANCE;
    aud.voices[0].active = 1;
    aud.voices[0].sound = sound;
    aud.voices[0].instance = inst;
    aud.voices[0].loop = 0;
    aud.voices[0].centibels = AUDIO_CB_FULL;
    aud.voices[0].pan = 0;
    PAL_Audio_SetVolume(sound, inst, AUDIO_CB_FULL);
    PAL_Audio_SetPan(sound, inst, 0);
    return 0;
}

int Audio_PlayAt(int sound, float distance, int priority,
                 float dx, float dy, float listenerYaw, int loop)
{
    int cb = Audio_AttenuationCentibels(distance, priority, AUDIO_SND_POW_DEFAULT);
    int pan = Audio_PanFromOffset(dx, dy, listenerYaw);
    return Audio_Play(sound, cb, pan, loop);
}

void Audio_Stop(int voice)
{
    audio_voice *vc;
    if (!aud.ready) return;
    if (voice < 0 || voice > aud.maxVoices) return;
    vc = &aud.voices[voice];
    if (!vc->active) return;
    PAL_Audio_Stop(vc->sound, vc->instance);
    vc->active = 0;
    vc->sound = -1;
    vc->instance = -1;
}

void Audio_StopSound(int sound)
{
    int v;
    if (!aud.ready) return;
    for (v = 0; v <= aud.maxVoices; v++) {
        audio_voice *vc = &aud.voices[v];
        if (vc->active && vc->sound == sound) {
            PAL_Audio_Stop(vc->sound, vc->instance);
            vc->active = 0;
            vc->sound = -1;
            vc->instance = -1;
        }
    }
}

void Audio_Update(void)
{
    int v;
    if (!aud.ready) return;
    for (v = 0; v <= aud.maxVoices; v++) {
        audio_voice *vc = &aud.voices[v];
        if (!vc->active) continue;
        if (!PAL_Audio_IsPlaying(vc->sound, vc->instance)) {
            /* Completion detection (audio §6): free the finished voice. */
            vc->active = 0;
            vc->sound = -1;
            vc->instance = -1;
        }
    }
}

void Audio_SetMaster(float scalar)
{
    if (scalar < 0.0f) scalar = 0.0f;
    if (scalar > 1.0f) scalar = 1.0f;
    aud.master = scalar;
    if (aud.ready)
        PAL_Audio_SetMasterVolume(scalar);
}

/* ------------------------------------------------------------------ */
/* Introspection                                                       */
/* ------------------------------------------------------------------ */

int Audio_IsReady(void) { return aud.ready; }

int Audio_MaxVoices(void) { return aud.maxVoices; }

int Audio_ActiveVoices(void)
{
    int v, n = 0;
    for (v = 1; v <= aud.maxVoices; v++)
        if (aud.voices[v].active) n++;
    return n;
}

int Audio_IsVoiceActive(int voice)
{
    if (voice < 1 || voice > aud.maxVoices) return 0;
    return aud.voices[voice].active;
}

int Audio_VoiceSound(int voice)
{
    if (voice < 1 || voice > aud.maxVoices) return -1;
    if (!aud.voices[voice].active) return -1;
    return aud.voices[voice].sound;
}

int Audio_SetVoiceAt(int voice, int centibels, int pan)
{
    if (!aud.ready || voice < 1 || voice > aud.maxVoices)
        return AUDIO_ERR_PARAM;
    if (!aud.voices[voice].active)
        return AUDIO_ERR_PARAM;
    if (centibels < AUDIO_CB_MIN) centibels = AUDIO_CB_MIN;
    if (centibels > AUDIO_CB_FULL) centibels = AUDIO_CB_FULL;
    if (pan < -1000) pan = -1000;
    if (pan > 1000)  pan = 1000;
    PAL_Audio_SetVolume(aud.voices[voice].sound, aud.voices[voice].instance,
                        centibels);
    PAL_Audio_SetPan(aud.voices[voice].sound, aud.voices[voice].instance, pan);
    aud.voices[voice].centibels = centibels;
    aud.voices[voice].pan = pan;
    return AUDIO_OK;
}

int Audio_VoiceCentibels(int voice)
{
    if (voice < 1 || voice > aud.maxVoices) return AUDIO_CB_MIN;
    if (!aud.voices[voice].active) return AUDIO_CB_MIN;
    return aud.voices[voice].centibels;
}

int Audio_VoicePan(int voice)
{
    if (voice < 1 || voice > aud.maxVoices) return 0;
    if (!aud.voices[voice].active) return 0;
    return aud.voices[voice].pan;
}

int Audio_SoundCount(void)
{
    int i, n = 0;
    for (i = 0; i < AUDIO_MAX_SOUNDS; i++)
        if (aud.sounds[i].used) n++;
    return n;
}

int Audio_SoundFormat(int sound, audio_wavfmt *out)
{
    if (sound < 0 || sound >= AUDIO_MAX_SOUNDS) return AUDIO_ERR_NOTFOUND;
    if (!aud.sounds[sound].used) return AUDIO_ERR_NOTFOUND;
    if (out) *out = aud.sounds[sound].fmt;
    return AUDIO_OK;
}

int Audio_SoundFormatMismatch(int sound)
{
    if (sound < 0 || sound >= AUDIO_MAX_SOUNDS) return 0;
    return aud.sounds[sound].format_mismatch;
}

const char *Audio_StatusText(audio_result r)
{
    switch (r) {
    case AUDIO_OK:               return "ok";
    case AUDIO_ERR_NOTREADY:     return "audio not ready";
    case AUDIO_ERR_NOTFOUND:     return "sound not found";
    case AUDIO_ERR_NOSLOT:       return "sound table full";
    case AUDIO_ERR_NOVOICE:      return "no free voice";
    case AUDIO_ERR_NOINSTANCE:   return "all instances busy";
    case AUDIO_ERR_FORMAT:       return "bad WAV format";
    case AUDIO_ERR_MEMORY:       return "load failed";
    case AUDIO_ERR_PARAM:        return "bad parameter";
    default:                     return "unknown";
    }
}
