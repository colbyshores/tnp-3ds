/*
 * mds_synth.h — .MDS (RIFF 'MIDS') sequencer plus a small software synthesiser,
 * shared by every PAL backend. No platform calls, no allocation.
 *
 * Provenance: original code. Container per the Win32 SDK's mid2strm/MIDS layout; the
 * game streams the same bytes to the WinMM MIDI mapper (audio-subsystem.md §9).
 *
 *   RIFF 'MIDS'
 *     'fmt '  u32 timeFormat (ticks per quarter), u32 maxBuffer, u32 flags (bit 0 =
 *             packed events; refused, as the game does)
 *     'data'  u32 blockCount, then per block: u32 startTick, u32 byteCount, events
 *   event     u32 deltaTicks, u32 streamId, u32 event, [parameters]
 *             event>>24: 0 short MIDI message, 1 tempo (low 24 bits, us/quarter),
 *             bit 7 = long: low 24 bits is a byte count, padded to 4, follows.
 */
#ifndef PAL_MDS_SYNTH_H
#define PAL_MDS_SYNTH_H

#include <stddef.h>
#include <stdint.h>

#define MDS_VOICES 24

typedef struct MdsVoice {
    uint8_t  on, ch, note, wave, releasing;
    uint32_t phase, step;
    int32_t  env, envStep, sustain;    /* 16.16 */
    int32_t  level;                    /* velocity * program gain, 0..256 */
    uint32_t noise;
    uint32_t age;
} MdsVoice;

typedef struct MdsSynth {
    const uint8_t *data;               /* 'data' payload, borrowed */
    size_t   len;
    uint32_t ppq, flags, blocks;
    uint32_t block;                    /* current block */
    size_t   pos, blockEnd;
    uint32_t tempo;                    /* microseconds per quarter */
    double   samplesToEvent;
    int      rate, loop, playing;
    uint32_t clock;
    uint8_t  program[16], volume[16], expr[16], pan[16];
    int16_t  bend[16];
    MdsVoice v[MDS_VOICES];
    uint32_t notes, events, badEvents; /* diagnostics */
} MdsSynth;

/* Bind a whole .MDS file image (borrowed until Stop). Returns 1 when valid. */
int  Mds_Start(MdsSynth *s, const uint8_t *file, size_t len, int rate, int loop);
void Mds_Stop(MdsSynth *s);

/* ADD `frames` stereo frames into `out` (interleaved s32), gain 0..256. */
void Mds_Mix(MdsSynth *s, int32_t *out, int frames, int gain);

/* Walk one pass without sound; total length in seconds, or < 0 on a bad stream. */
double Mds_Scan(const uint8_t *file, size_t len, uint32_t *notes, uint32_t *bad);

#endif /* PAL_MDS_SYNTH_H */
