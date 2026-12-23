/*
 * audio_vpk_test.c — loads a real .WAV from a user-supplied .VPK through the
 * engine resource layer + the real PAL audio seam.
 *
 *   VPK=/path/to/TNP.VPK ./audio_vpk_test
 *   VPK=... SNDNAME='SOUNDS\AAH.WAV' SNDNAME2='SOUNDS\ROCKS.WAV' ./audio_vpk_test
 *   (or pass the pack path as argv[1])
 *
 * Asserts the WAV header parse (rate/channels/bits) and that Audio_Play
 * allocates a voice through the real PAL. Also exercises the 16-bit mismatch
 * defect: retail SOUNDS\ROCKS.WAV is 16-bit but the original loaded every clip
 * as 8-bit mono (audio-subsystem.md §5), so the port must report bits=16 and
 * flag the mismatch while still loading it.
 *
 * No bundled assets. With no VPK supplied the test prints SKIP and exits 0 so a
 * checkout without retail data stays green.
 *
 * Provenance: original.
 */
#include "audio.h"
#include "pal.h"
#include "resource.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static int checks;

#define CHECK(cond, msg) do {                                   \
    checks++;                                                   \
    if (!(cond)) { failures++;                                  \
        printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__);\
    }                                                           \
} while (0)

static const char *env_or(const char *key, const char *dflt)
{
    const char *v = getenv(key);
    return (v && *v) ? v : dflt;
}

int main(int argc, char **argv)
{
    const char *vpk = (argc > 1) ? argv[1] : getenv("VPK");
    const char *name8 = env_or("SNDNAME", "SOUNDS\\AAH.WAV");
    const char *name16 = env_or("SNDNAME2", "SOUNDS\\ROCKS.WAV");
    audio_wavfmt f;
    int s8, s16, v;

    printf("== audio_vpk_test ==\n");
    if (!vpk || !*vpk) {
        printf("SKIP: set VPK=/path/to/TNP.VPK (and optionally SNDNAME/SNDNAME2)\n");
        return 0;
    }

    if (Resource_Init(vpk) != RESOURCE_OK) {
        printf("SKIP: could not mount %s (%s)\n", vpk,
               Resource_StatusText(Resource_Init(vpk)));
        return 0;
    }
    printf("mounted %s (%u entries)\n", vpk, Resource_EntryCount());

    CHECK(Audio_Init(11025, 31) == AUDIO_OK, "Audio_Init ok");
    CHECK(Audio_IsReady(), "audio ready");

    /* --- 8-bit mono clip: header parse + play seam --- */
    s8 = Audio_LoadSound(name8);
    if (s8 == AUDIO_ERR_NOTFOUND) {
        printf("SKIP: %s not in this pack (set SNDNAME=...)\n", name8);
        Resource_Shutdown();
        return 0;
    }
    CHECK(s8 >= 0, "load 8-bit WAV returns a handle");
    CHECK(Audio_FindSound(name8) == s8, "cached by name");
    CHECK(Audio_SoundFormat(s8, &f) == AUDIO_OK, "format readable");
    printf("  %s: fmt=%d ch=%d rate=%d bits=%d data=%lu\n",
           name8, f.format, f.channels, f.sampleRate, f.bitsPerSample,
           (unsigned long)f.dataLen);
    CHECK(f.channels == 1, "8-bit clip is mono");
    CHECK(f.sampleRate == 11025, "8-bit clip is 11025 Hz");
    CHECK(f.bitsPerSample == 8, "8-bit clip is 8-bit");
    CHECK(f.format == 1, "8-bit clip is PCM");
    CHECK(f.dataLen > 0, "8-bit clip has a data chunk");
    CHECK(Audio_SoundFormatMismatch(s8) == 0, "8-bit clip has no mismatch");

    v = Audio_Play(s8, 0, 0, 0);
    CHECK(v >= 1, "Audio_Play allocated a voice via the real PAL");
    CHECK(Audio_IsVoiceActive(v), "voice active");
    CHECK(Audio_ActiveVoices() >= 1, "active voice count");
    Audio_Stop(v);
    CHECK(!Audio_IsVoiceActive(v), "stop freed the voice");

    /* --- 16-bit clip: the original's mismatch defect (audio §5) --- */
    s16 = Audio_LoadSound(name16);
    if (s16 >= 0) {
        CHECK(Audio_SoundFormat(s16, &f) == AUDIO_OK, "16-bit format readable");
        printf("  %s: fmt=%d ch=%d rate=%d bits=%d data=%lu\n",
               name16, f.format, f.channels, f.sampleRate, f.bitsPerSample,
               (unsigned long)f.dataLen);
        CHECK(f.bitsPerSample == 16, "ROCKS.WAV is 16-bit (audio §5 defect)");
        CHECK(Audio_SoundFormatMismatch(s16) == 1, "16-bit clip flagged as mismatch");
        /* snd_wav16: the clip is read again under the other setting. */
        Audio_SetWav16(0);
        CHECK(Audio_FindSound(name16) < 0, "changing snd_wav16 drops the clip");
        CHECK(Audio_LoadSound(name16) >= 0, "retail reading loads through the real PAL");
        Audio_SetWav16(1);
        CHECK(Audio_LoadSound(name16) >= 0, "corrected reading loads through the real PAL");
        s16 = Audio_LoadSound("SOUNDS\\SURVDETH.WAV");
        CHECK(s16 >= 0 && Audio_SoundFormatMismatch(s16) == 1, "the other shipped 16-bit clip");
    } else {
        printf("  note: %s not present (set SNDNAME2=...)\n", name16);
    }

    Audio_SetMaster(0.5f);
    Audio_Update();
    Audio_Shutdown();
    Resource_Shutdown();

    printf("\n%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
