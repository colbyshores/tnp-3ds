/*
 * mds_synth.c — see mds_synth.h. The timbres are deliberately simple (a waveform and
 * an envelope per General MIDI family, noise and pitch-drop percussion): the original
 * sound depended on whatever synth the PC had, so there is no reference to match.
 *
 * Provenance: original, see mds_synth.h.
 */
#include "mds_synth.h"

#include <string.h>

enum { W_SINE, W_TRI, W_SQUARE, W_SAW, W_NOISE, W_KICK };

static uint32_t rd32(const uint8_t *p)
{ return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* phase step per octave-0 note at 1 Hz scale: freq = 440 * 2^((n-69)/12) */
static const double semitone[12] = {
    1.0, 1.0594630943592953, 1.122462048309373, 1.189207115002721,
    1.2599210498948732, 1.3348398541700344, 1.4142135623730951, 1.4983070768766815,
    1.5874010519681994, 1.6817928305074290, 1.7817974362806785, 1.8877486253633868
};
static uint32_t note_step(int note, int bend, int rate)
{
    double f = 8.175798915643707 * semitone[note % 12] * (double)(1 << (note / 12));
    f *= 1.0 + (double)bend * (0.122462048 / 8192.0);     /* +-2 semitones, linear */
    f = f / (double)rate * 4294967296.0;
    return f < 4294967295.0 ? (uint32_t)f : 0xffffffffu;
}

/* 64-entry sine, 8-bit amplitude */
static const int16_t sine64[64] = {
    0,25,49,74,97,120,142,162,181,197,212,225,236,244,251,254,256,254,251,244,236,225,
    212,197,181,162,142,120,97,74,49,25,0,-25,-49,-74,-97,-120,-142,-162,-181,-197,-212,
    -225,-236,-244,-251,-254,-256,-254,-251,-244,-236,-225,-212,-197,-181,-162,-142,-120,
    -97,-74,-49,-25
};

/* waveform, decay time (ms to sustain), sustain (0..256), gain per GM family of 8 */
static const struct { uint8_t wave; uint16_t decayMs; uint16_t sustain; uint16_t gain; } fam[16] = {
    { W_TRI, 900, 0, 230 },   { W_SINE, 700, 0, 220 },  { W_SQUARE, 200, 170, 110 },
    { W_TRI, 700, 0, 230 },   { W_TRI, 500, 120, 256 }, { W_SAW, 300, 190, 110 },
    { W_SAW, 300, 190, 110 }, { W_SAW, 250, 170, 120 }, { W_SQUARE, 250, 170, 100 },
    { W_SINE, 200, 200, 220 },{ W_SQUARE, 300, 180, 100 }, { W_TRI, 600, 190, 170 },
    { W_SAW, 900, 120, 90 },  { W_TRI, 500, 0, 200 },   { W_SINE, 300, 0, 230 },
    { W_NOISE, 900, 0, 80 }
};

static int next_block(MdsSynth *s)
{
    while (s->block < s->blocks) {
        uint32_t n;
        if (s->blockEnd + 8 > s->len) return 0;
        n = rd32(s->data + s->blockEnd + 4);
        s->pos = s->blockEnd + 8;
        if (n > s->len - s->pos) return 0;
        s->blockEnd = s->pos + n;
        s->block++;
        if (n != 0) return 1;
    }
    return 0;
}

static void rewind_stream(MdsSynth *s)
{ s->block = 0; s->blockEnd = 4; s->pos = 4; s->tempo = 500000; }

int Mds_Start(MdsSynth *s, const uint8_t *f, size_t len, int rate, int loop)
{
    size_t p = 12;
    int    i;

    memset(s, 0, sizeof *s);
    if (f == NULL || len < 20 || rate < 4000 || memcmp(f, "RIFF", 4) != 0 ||
        memcmp(f + 8, "MIDS", 4) != 0)
        return 0;
    while (p + 8 <= len) {
        uint32_t n = rd32(f + p + 4);
        if (n > len - p - 8) n = (uint32_t)(len - p - 8);     /* tolerate a short file */
        if (memcmp(f + p, "fmt ", 4) == 0 && n >= 12) {
            s->ppq = rd32(f + p + 8);
            s->flags = rd32(f + p + 16);
        } else if (memcmp(f + p, "data", 4) == 0 && n >= 4) {
            s->data = f + p + 8;
            s->len = n;
            s->blocks = rd32(s->data);
        }
        p += 8 + n + (n & 1u);
    }
    /* PINNED 0x4a94a0: flag bit 0 is refused ("Compressed streams not supported"). */
    if (s->data == NULL || s->ppq == 0 || s->ppq > 0x7fff || s->blocks == 0 || (s->flags & 1u))
        return 0;
    s->rate = rate;
    s->loop = loop;
    for (i = 0; i < 16; i++) { s->volume[i] = 100; s->expr[i] = 127; s->pan[i] = 64; }
    rewind_stream(s);
    s->playing = 1;
    return 1;
}

void Mds_Stop(MdsSynth *s) { memset(s, 0, sizeof *s); }

static void note_off(MdsSynth *s, int ch, int note)
{
    int i;
    if (ch == 9) return;                         /* percussion is one-shot */
    for (i = 0; i < MDS_VOICES; i++)
        if (s->v[i].on && !s->v[i].releasing && s->v[i].ch == ch && s->v[i].note == note) {
            s->v[i].releasing = 1;
            s->v[i].sustain = 0;
            s->v[i].envStep = -(65536 / (s->rate / 12 + 1));  /* ~80 ms */
        }
}

static void note_on(MdsSynth *s, int ch, int note, int vel)
{
    MdsVoice *v = &s->v[0];
    int       i, ms, wave, gain, sus;

    for (i = 0; i < MDS_VOICES; i++) {           /* free, else quietest, else oldest */
        if (!s->v[i].on) { v = &s->v[i]; break; }
        if (s->v[i].env < v->env || (s->v[i].env == v->env && s->v[i].age < v->age)) v = &s->v[i];
    }
    if (ch == 9) {
        int kick = (note == 35 || note == 36), tom = (note >= 41 && note <= 50 && note != 42 && note != 44 && note != 46 && note != 49);
        wave = (kick || tom) ? W_KICK : W_NOISE;
        ms = kick ? 160 : tom ? 240 : (note == 42 || note == 44) ? 45 : (note == 49 || note == 57 || note == 51 || note == 46) ? 500 : 140;
        gain = kick ? 256 : tom ? 200 : 110;
        sus = 0;
        if (kick || tom) note = kick ? 40 : note + 2;
        else note = (note == 38 || note == 40) ? 100 : 120;
    } else {
        int k = s->program[ch] >> 3;
        wave = fam[k].wave; ms = fam[k].decayMs; sus = fam[k].sustain; gain = fam[k].gain;
    }
    memset(v, 0, sizeof *v);
    v->on = 1; v->ch = (uint8_t)ch; v->note = (uint8_t)note; v->wave = (uint8_t)wave;
    v->step = note_step(note, ch == 9 ? 0 : s->bend[ch], s->rate);
    v->env = 65536; v->sustain = sus << 8;
    v->envStep = -(int32_t)((65536 - v->sustain) / ((int64_t)s->rate * ms / 1000 + 1)) - 1;
    v->level = vel * gain / 127;
    v->noise = 0x1234567u + s->clock;
    v->age = s->clock;
    s->notes++;
}

static void midi(MdsSynth *s, uint32_t m)
{
    int st = (int)(m & 0xf0), ch = (int)(m & 15), a = (int)(m >> 8 & 127), b = (int)(m >> 16 & 127), i;

    switch (st) {
    case 0x80: note_off(s, ch, a); break;
    case 0x90: if (b) note_on(s, ch, a, b); else note_off(s, ch, a); break;
    case 0xb0:
        if (a == 7) s->volume[ch] = (uint8_t)b;
        else if (a == 10) s->pan[ch] = (uint8_t)b;
        else if (a == 11) s->expr[ch] = (uint8_t)b;
        else if (a == 120 || a == 123)
            for (i = 0; i < 128; i++) note_off(s, ch, i);
        break;
    case 0xc0: s->program[ch] = (uint8_t)a; break;
    case 0xe0:
        s->bend[ch] = (int16_t)(((b << 7) | a) - 8192);
        for (i = 0; i < MDS_VOICES; i++)
            if (s->v[i].on && s->v[i].ch == ch && ch != 9)
                s->v[i].step = note_step(s->v[i].note, s->bend[ch], s->rate);
        break;
    default:
        if (st < 0x80) s->badEvents++;
        break;                                   /* aftertouch, system: no effect */
    }
}

/* Read one event: its delta in *delta and, when `apply`, act on it. 0 = stream end. */
static int event(MdsSynth *s, uint32_t *delta, int peek)
{
    size_t   hdr = 12u, p;                       /* delta, stream id, event */
    uint32_t e, n = 0;

    if (s->pos + hdr > s->blockEnd && !next_block(s))
        return 0;
    p = s->pos;
    if (p + hdr > s->blockEnd) { s->badEvents++; return 0; }
    *delta = rd32(s->data + p);
    if (peek) return 1;
    e = rd32(s->data + p + hdr - 4);
    p += hdr;
    if (e & 0x80000000u) n = ((e & 0xffffffu) + 3u) & ~3u;
    if (n > s->blockEnd - p) { s->badEvents++; return 0; }
    s->pos = p + n;
    s->events++;
    if ((e >> 24) == 0) midi(s, e);
    else if ((e >> 24) == 1 && (e & 0xffffffu) != 0) s->tempo = e & 0xffffffu;
    return 1;
}

static int voice_sample(MdsVoice *v)
{
    int x;
    switch (v->wave) {
    case W_SINE:   x = sine64[v->phase >> 26]; break;
    case W_TRI:    x = (int)(v->phase >> 23); x = x < 256 ? 2 * x - 256 : 768 - 2 * x; break;
    case W_SQUARE: x = (v->phase >> 31) ? -200 : 200; break;
    case W_SAW:    x = (int)(v->phase >> 23) - 256; break;
    case W_KICK:   x = sine64[v->phase >> 26]; v->step -= v->step >> 12; break;
    default:
        if (v->phase + v->step < v->phase) v->noise = v->noise * 1664525u + 1013904223u;
        x = (int)(v->noise >> 23) - 256;
        break;
    }
    v->phase += v->step;
    return x;
}

void Mds_Mix(MdsSynth *s, int32_t *out, int frames, int gain)
{
    while (frames > 0 && s->playing) {
        int n = frames, i, k;
        uint32_t d;

        while (s->samplesToEvent < 1.0) {        /* everything due now */
            if (!event(s, &d, 0)) {
                int k, c;
                if (!s->loop || s->events == 0) { s->playing = 0; break; }
                for (c = 0; c < 16; c++)         /* no note may hang over the seam */
                    for (k = 0; k < 128; k++) note_off(s, c, k);
                rewind_stream(s);
                s->events = 0;
            }
            if (!event(s, &d, 1)) d = s->ppq;    /* a beat of tail before looping */
            s->samplesToEvent += (double)d * s->tempo / (double)s->ppq * s->rate / 1e6;
        }
        if (s->samplesToEvent < (double)n) n = (int)s->samplesToEvent;
        if (n < 1) n = 1;
        for (i = 0; i < MDS_VOICES; i++) {
            MdsVoice *v = &s->v[i];
            int amp, l, r;
            if (!v->on) continue;
            amp = v->level * s->volume[v->ch] / 127 * s->expr[v->ch] / 127 * gain >> 8;
            r = amp * s->pan[v->ch] >> 6; l = amp * (127 - s->pan[v->ch]) >> 6;
            for (k = 0; k < n; k++) {
                int x = voice_sample(v) * (v->env >> 8) >> 8;
                out[2 * k]     += x * l >> 5;
                out[2 * k + 1] += x * r >> 5;
                v->env += v->envStep;
                if (v->env <= v->sustain) {
                    v->env = v->sustain; v->envStep = 0;
                    if (v->env <= 0) { v->on = 0; break; }
                }
            }
        }
        out += 2 * n; frames -= n; s->clock += (uint32_t)n; s->samplesToEvent -= n;
    }
}

double Mds_Scan(const uint8_t *file, size_t len, uint32_t *notes, uint32_t *bad)
{
    MdsSynth s;
    double   t = 0.0;
    uint32_t d;

    if (!Mds_Start(&s, file, len, 22050, 0)) return -1.0;
    while (event(&s, &d, 1)) {
        t += (double)d * s.tempo / (double)s.ppq / 1e6;
        if (!event(&s, &d, 0)) break;
    }
    if (notes) *notes = s.notes;
    if (bad) *bad = s.badEvents + (s.block != s.blocks);
    return t;
}
