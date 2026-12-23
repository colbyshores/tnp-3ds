/* net_effects_test.c — the §7 effect consumer seam: per-event field decoding,
 * drain ordering, empty drain, ring overflow, NULL/partial providers, the ctx
 * passed to every callback, the sound-only slot layout the default audio
 * provider (audio/net_effects_audio.c) installs, and verbatim TEXT channels.
 * Provenance: original. */
#include "net/net_effects.h"

#include <stdio.h>
#include <string.h>

static NetDispatch d;
static int checks, failures;

static void check(int ok, const char *what)
{
    checks++;
    if (ok) { printf("  ok    %s\n", what); return; }
    failures++;
    printf("  FAIL  %s\n", what);
}

/* ---- fake provider recorder ------------------------------------------- */

#define LOGMAX 128
static int  log_n;
static int  log_type[LOGMAX];
static int  cb_calls;

static NetSoundStartEvent cap_ss;
static NetSoundStopEvent  cap_sp;
static NetParticleEvent   cap_pa;
static float    cap_tx_time;
static int      cap_tx_flags;
static int32_t  cap_tx_channel;
static char     cap_tx_text[NET_DISPATCH_TEXT_MAX];
static char     cap_tr_map[NET_DISPATCH_NAME_MAX];
static NetNewLevelEvent cap_nl;
static char     cap_nl_map[NET_DISPATCH_NAME_MAX];
static NetScoreEvent cap_sc;
static int32_t  cap_wc_header;
static int      cap_wc_count;
static int      cap_pi_count, cap_pi_n2;
static int      cap_ap_len;
static uint8_t  cap_ap_raw[NET_DISPATCH_ACTIVEPULSE_BYTES];

static void rec(int t)
{
    if (log_n < LOGMAX)
        log_type[log_n] = t;
    log_n++;
    cb_calls++;
}

/* the ctx the last callback actually received (the contract says every callback
 * gets the NetEffects context as its first argument) */
static void *cap_ctx;

static void cb_sound_start(void *ctx, const NetSoundStartEvent *e)
{ cap_ctx = ctx; cap_ss = *e; rec(NET_EVENT_SOUND_START); }

static void cb_sound_stop(void *ctx, const NetSoundStopEvent *e)
{ cap_ctx = ctx; cap_sp = *e; rec(NET_EVENT_SOUND_STOP); }

static void cb_particle(void *ctx, const NetParticleEvent *e)
{ (void)ctx; cap_pa = *e; rec(NET_EVENT_PARTICLE); }

static void cb_text(void *ctx, const NetTextEvent *e)
{
    cap_ctx = ctx;
    cap_tx_time = e->time;
    cap_tx_flags = e->flags;
    cap_tx_channel = e->channel;
    strncpy(cap_tx_text, e->text, sizeof cap_tx_text - 1);
    cap_tx_text[sizeof cap_tx_text - 1] = '\0';
    rec(NET_EVENT_TEXT);
}

static void cb_transition(void *ctx, const char *map)
{
    (void)ctx;
    strncpy(cap_tr_map, map, sizeof cap_tr_map - 1);
    cap_tr_map[sizeof cap_tr_map - 1] = '\0';
    rec(NET_EVENT_TRANSITION);
}

static void cb_newlevel(void *ctx, const NetNewLevelEvent *e)
{
    (void)ctx;
    cap_nl = *e;
    strncpy(cap_nl_map, e->map, sizeof cap_nl_map - 1);
    cap_nl_map[sizeof cap_nl_map - 1] = '\0';
    rec(NET_EVENT_NEWLEVEL);
}

static void cb_score(void *ctx, const NetScoreEvent *e)
{ (void)ctx; cap_sc = *e; rec(NET_EVENT_SCORE); }

static void cb_welcome(void *ctx, int32_t header, int count)
{ (void)ctx; cap_wc_header = header; cap_wc_count = count; rec(NET_EVENT_WELCOME); }

static void cb_playerinfo(void *ctx, int count, int n2)
{ (void)ctx; cap_pi_count = count; cap_pi_n2 = n2; rec(NET_EVENT_PLAYERINFO); }

static void cb_activepulse(void *ctx, const uint8_t *raw, int len)
{
    (void)ctx;
    cap_ap_len = len;
    memcpy(cap_ap_raw, raw, (size_t)len);
    rec(NET_EVENT_ACTIVEPULSE);
}

static const NetEffectsProvider FULL = {
    cb_sound_start, cb_sound_stop, cb_particle, cb_text, cb_transition,
    cb_newlevel, cb_score, cb_welcome, cb_playerinfo, cb_activepulse
};

/* provider that only handles SCORE — every other callback is NULL. */
static const NetEffectsProvider SCORE_ONLY = {
    0, 0, 0, 0, 0, 0, cb_score, 0, 0, 0
};

/* The slot layout the default audio provider (audio/net_effects_audio.c) uses:
 * sound_start + sound_stop only, everything else left to the host. */
static const NetEffectsProvider SOUND_ONLY = {
    cb_sound_start, cb_sound_stop, 0, 0, 0, 0, 0, 0, 0, 0
};

static void reset_rec(void)
{
    log_n = 0; cb_calls = 0; cap_ctx = NULL;
    memset(&cap_ss, 0, sizeof cap_ss);
    memset(&cap_sp, 0, sizeof cap_sp);
    memset(&cap_pa, 0, sizeof cap_pa);
    cap_tx_text[0] = '\0';
    cap_tr_map[0] = '\0';
    cap_nl_map[0] = '\0';
    memset(&cap_sc, 0, sizeof cap_sc);
    cap_ap_len = 0;
}

/* ---- message builders (each dispatches one §7 message) ---------------- */

static void send_startsound(int s0, int s1, int s2, int s3, int s4)
{
    SizeBuf sb; uint8_t buf[64];
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x28);
    Msg_WriteShort(&sb, s0); Msg_WriteShort(&sb, s1);
    Msg_WriteShort(&sb, s2); Msg_WriteShort(&sb, s3);
    Msg_WriteShort(&sb, s4);
    Msg_StartRead(&sb);
    if (NetDispatch_ServerToClient(&d, &sb) != NET_DISPATCH_OK)
        check(0, "send_startsound dispatched");
}

static void send_stopsound(int s0, int s1)
{
    SizeBuf sb; uint8_t buf[64];
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x29);
    Msg_WriteShort(&sb, s0); Msg_WriteShort(&sb, s1);
    Msg_StartRead(&sb);
    if (NetDispatch_ServerToClient(&d, &sb) != NET_DISPATCH_OK)
        check(0, "send_stopsound dispatched");
}

static void send_particle(int t0, int t1, int x, int y, int z, float f,
                          int extraKind, int e0, int e1, int e2,
                          float f0, float f1, float f2)
{
    SizeBuf sb; uint8_t buf[64];
    int i, ex[3];
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x26);
    Msg_WriteByte(&sb, t0); Msg_WriteByte(&sb, t1);
    Msg_WriteShort(&sb, x); Msg_WriteShort(&sb, y); Msg_WriteShort(&sb, z);
    Msg_WriteFloat(&sb, f);
    ex[0] = e0; ex[1] = e1; ex[2] = e2;
    if (extraKind == 1) {
        for (i = 0; i < 3; i++) Msg_WriteShort(&sb, ex[i]);
    } else if (extraKind == 2) {
        Msg_WriteFloat(&sb, f0); Msg_WriteFloat(&sb, f1); Msg_WriteFloat(&sb, f2);
    }
    Msg_StartRead(&sb);
    if (NetDispatch_ServerToClient(&d, &sb) != NET_DISPATCH_OK)
        check(0, "send_particle dispatched");
}

static void send_text(float time, int flags, int32_t channel, const char *s)
{
    SizeBuf sb; uint8_t buf[512];
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2e);
    Msg_WriteFloat(&sb, time);
    Msg_WriteByte(&sb, flags);
    Msg_WriteLong(&sb, channel);
    Msg_WriteString(&sb, s);
    Msg_StartRead(&sb);
    if (NetDispatch_ServerToClient(&d, &sb) != NET_DISPATCH_OK)
        check(0, "send_text dispatched");
}

static void send_transition(const char *map)
{
    SizeBuf sb; uint8_t buf[128];
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2f);
    Msg_WriteString(&sb, map);
    Msg_StartRead(&sb);
    if (NetDispatch_ServerToClient(&d, &sb) != NET_DISPATCH_OK)
        check(0, "send_transition dispatched");
}

static void send_newlevel(int a0, int a1, int a2, const char *map)
{
    SizeBuf sb; uint8_t buf[128];
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x30);
    Msg_WriteLong(&sb, a0); Msg_WriteLong(&sb, a1); Msg_WriteLong(&sb, a2);
    Msg_WriteString(&sb, map);
    Msg_StartRead(&sb);
    if (NetDispatch_ServerToClient(&d, &sb) != NET_DISPATCH_OK)
        check(0, "send_newlevel dispatched");
}

static void send_score(int32_t pid, int32_t score)
{
    SizeBuf sb; uint8_t buf[32];
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x2c);
    Msg_WriteLong(&sb, pid); Msg_WriteLong(&sb, score);
    Msg_StartRead(&sb);
    if (NetDispatch_ServerToClient(&d, &sb) != NET_DISPATCH_OK)
        check(0, "send_score dispatched");
}

static void send_welcome(int32_t header, int count)
{
    SizeBuf sb; uint8_t buf[512];
    int i;
    char nm[8];
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x22);
    Msg_WriteLong(&sb, header);
    Msg_WriteLong(&sb, count);
    for (i = 0; i < count; i++) {
        Msg_WriteLong(&sb, i); Msg_WriteLong(&sb, 0);
        Msg_WriteLong(&sb, 0); Msg_WriteLong(&sb, 0);
        nm[0] = (char)('p'); nm[1] = (char)('0' + i); nm[2] = '\0';
        Msg_WriteString(&sb, nm);
    }
    Msg_StartRead(&sb);
    if (NetDispatch_ServerToClient(&d, &sb) != NET_DISPATCH_OK)
        check(0, "send_welcome dispatched");
}

static void send_playerinfo(int count, int n2)
{
    SizeBuf sb; uint8_t buf[512];
    int i;
    char nm[8];
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x31);
    Msg_WriteByte(&sb, count);
    for (i = 0; i < count; i++) {
        Msg_WriteLong(&sb, i); Msg_WriteLong(&sb, 0);
        Msg_WriteLong(&sb, 0); Msg_WriteLong(&sb, 0);
        nm[0] = 'n'; nm[1] = (char)('0' + i); nm[2] = '\0';
        Msg_WriteString(&sb, nm);
    }
    Msg_WriteByte(&sb, n2);
    for (i = 0; i < n2; i++) {
        Msg_WriteByte(&sb, i);
        Msg_WriteLong(&sb, i);
        nm[0] = 's'; nm[1] = (char)('0' + i); nm[2] = '\0';
        Msg_WriteString(&sb, nm);
    }
    Msg_StartRead(&sb);
    if (NetDispatch_ServerToClient(&d, &sb) != NET_DISPATCH_OK)
        check(0, "send_playerinfo dispatched");
}

static void send_activepulse(void)
{
    SizeBuf sb; uint8_t buf[80];
    int i;
    Msg_Init(&sb, buf, sizeof buf);
    Msg_WriteByte(&sb, 0x36);
    for (i = 0; i < NET_DISPATCH_ACTIVEPULSE_BYTES; i++)
        Msg_WriteByte(&sb, i & 0xff);
    Msg_StartRead(&sb);
    if (NetDispatch_ServerToClient(&d, &sb) != NET_DISPATCH_OK)
        check(0, "send_activepulse dispatched");
}

int main(void)
{
    NetEffects fx;

    NetDispatch_Init(&d, NULL, NULL);

    /* ---- empty drain ---- */
    NetEffects_Init(&fx, &FULL, NULL);
    reset_rec();
    check(NetEffects_Drain(&fx, &d) == 0 && cb_calls == 0,
          "empty ring drains to zero with no callbacks");

    /* ---- SOUND_START field decode (i[0]=sound, i[1]=emitter, i[2..4]=pos) ---- */
    reset_rec();
    send_startsound(7, 42, 100, -200, 300);
    check(NetDispatch_EventCount(&d) == 1, "startsound pushed one event");
    check(NetEffects_Drain(&fx, &d) == 1, "startsound drained one");
    check(cap_ss.soundIndex == 7 && cap_ss.emitterIndex == 42 &&
          cap_ss.pos[0] == 100.0f && cap_ss.pos[1] == -200.0f &&
          cap_ss.pos[2] == 300.0f, "startsound fields decoded");
    check(NetDispatch_EventCount(&d) == 0, "ring empty after drain");

    /* ---- SOUND_STOP field decode (i[0]=sound, i[1]=emitter) ---- */
    reset_rec();
    send_stopsound(-1, 9);
    NetEffects_Drain(&fx, &d);
    check(cap_sp.soundIndex == -1 && cap_sp.emitterIndex == 9,
          "stopsound fields decoded (sound -1 = all of emitter)");

    /* ---- PARTICLE: classify 1 (three shorts) ---- */
    reset_rec();
    send_particle(0x00, 0x55, 11, 22, 33, 4.5f, 1, 7, 8, 9, 0, 0, 0);
    NetEffects_Drain(&fx, &d);
    check(cap_pa.type0 == 0x00 && cap_pa.type1 == 0x55 &&
          cap_pa.pos[0] == 11.0f && cap_pa.pos[1] == 22.0f &&
          cap_pa.pos[2] == 33.0f && cap_pa.f == 4.5f &&
          cap_pa.extraKind == 1 && cap_pa.extra[0] == 7.0f &&
          cap_pa.extra[1] == 8.0f && cap_pa.extra[2] == 9.0f,
          "particle classify-1 fields decoded");

    /* ---- PARTICLE: classify 2 (three floats) ---- */
    reset_rec();
    send_particle(0x03, 0x00, 1, 2, 3, 0.0f, 2, 0, 0, 0, 1.25f, 2.5f, 3.75f);
    NetEffects_Drain(&fx, &d);
    check(cap_pa.extraKind == 2 && cap_pa.extra[0] == 1.25f &&
          cap_pa.extra[1] == 2.5f && cap_pa.extra[2] == 3.75f,
          "particle classify-2 fields decoded");

    /* ---- PARTICLE: classify 0 (no trailing block) ---- */
    reset_rec();
    send_particle(0x01, 0x00, 5, 6, 7, 1.0f, 0, 0, 0, 0, 0, 0, 0);
    NetEffects_Drain(&fx, &d);
    check(cap_pa.extraKind == 0 && cap_pa.extra[0] == 0.0f &&
          cap_pa.extra[1] == 0.0f && cap_pa.extra[2] == 0.0f,
          "particle classify-0 has zeroed extras");

    /* ---- TEXT field decode + channel value passthrough ---- */
    reset_rec();
    send_text(3.5f, 0x1f, NET_TEXT_CHANNEL_CENTER_CHAT, "hello world");
    NetEffects_Drain(&fx, &d);
    check(cap_tx_time == 3.5f && cap_tx_flags == 0x1f &&
          cap_tx_channel == NET_TEXT_CHANNEL_CENTER_CHAT &&
          strcmp(cap_tx_text, "hello world") == 0,
          "text fields decoded (time/flags/channel/text)");

    /* ---- TRANSITION map passthrough ---- */
    reset_rec();
    send_transition("COMPANY");
    NetEffects_Drain(&fx, &d);
    check(strcmp(cap_tr_map, "COMPANY") == 0, "transition map decoded");

    /* ---- NEWLEVEL args + map ---- */
    reset_rec();
    send_newlevel(1, 2, 3, "DEATH");
    NetEffects_Drain(&fx, &d);
    check(cap_nl.args[0] == 1 && cap_nl.args[1] == 2 && cap_nl.args[2] == 3 &&
          strcmp(cap_nl_map, "DEATH") == 0, "newlevel args + map decoded");

    /* ---- SCORE ---- */
    reset_rec();
    send_score(5, 1234);
    NetEffects_Drain(&fx, &d);
    check(cap_sc.playerId == 5 && cap_sc.score == 1234, "score fields decoded");

    /* ---- WELCOME (header + count) ---- */
    reset_rec();
    send_welcome(0x77, 4);
    NetEffects_Drain(&fx, &d);
    check(cap_wc_header == 0x77 && cap_wc_count == 4, "welcome header + count decoded");

    /* ---- PLAYERINFO (two counts) ---- */
    reset_rec();
    send_playerinfo(2, 1);
    NetEffects_Drain(&fx, &d);
    check(cap_pi_count == 2 && cap_pi_n2 == 1, "playerinfo counts decoded");

    /* ---- ACTIVEPULSE raw block ---- */
    reset_rec();
    send_activepulse();
    NetEffects_Drain(&fx, &d);
    {
        int i, ok = (cap_ap_len == NET_DISPATCH_ACTIVEPULSE_BYTES);
        for (i = 0; ok && i < cap_ap_len; i++)
            if (cap_ap_raw[i] != (uint8_t)(i & 0xff)) ok = 0;
        check(ok, "activepulse raw block decoded");
    }

    /* ---- ordering: four events drained oldest-first ---- */
    reset_rec();
    send_startsound(1, 1, 0, 0, 0);
    send_text(1.0f, 0, 0, "a");
    send_score(2, 2);
    send_transition("M");
    check(NetDispatch_EventCount(&d) == 4, "four events queued");
    check(NetEffects_Drain(&fx, &d) == 4, "four events drained");
    check(log_n == 4 &&
          log_type[0] == NET_EVENT_SOUND_START &&
          log_type[1] == NET_EVENT_TEXT &&
          log_type[2] == NET_EVENT_SCORE &&
          log_type[3] == NET_EVENT_TRANSITION,
          "events routed in ring order");

    /* ---- ring overflow: drop-oldest, drain keeps the newest RING events ---- */
    reset_rec();
    for (int i = 0; i < NET_DISPATCH_EVENT_RING + 3; i++)
        send_startsound(i, 0, 0, 0, 0);
    check(NetDispatch_EventCount(&d) == NET_DISPATCH_EVENT_RING,
          "ring capped at capacity after overflow");
    check(NetEffects_Drain(&fx, &d) == NET_DISPATCH_EVENT_RING,
          "overflowed ring drains exactly RING events");
    check(log_n == NET_DISPATCH_EVENT_RING, "overflow drained RING callbacks");
    /* the first drained event is the 4th pushed (soundIndex 3): the 3 oldest dropped */
    check(cap_ss.soundIndex != 0, "oldest events were dropped");

    /* re-push to confirm the FIRST drained after overflow is index 3 */
    reset_rec();
    for (int i = 0; i < NET_DISPATCH_EVENT_RING + 3; i++)
        send_startsound(i, 0, 0, 0, 0);
    {
        NetEvent first;
        NetDispatch_TakeEvent(&d, &first);
        check(first.i[0] == 3, "drop-oldest: first surviving event is the 4th pushed");
        NetDispatch_Init(&d, NULL, NULL);   /* reset for the next cases */
    }

    /* ---- NULL provider drains (consumes) but invokes nothing ---- */
    NetEffects_Init(&fx, NULL, NULL);
    reset_rec();
    send_startsound(1, 1, 0, 0, 0);
    send_score(1, 1);
    check(NetEffects_Drain(&fx, &d) == 2, "NULL provider drains two events");
    check(cb_calls == 0, "NULL provider invokes no callbacks");
    check(NetDispatch_EventCount(&d) == 0, "NULL provider emptied the ring");

    /* ---- partial provider: NULL callbacks skip but still consume ---- */
    NetEffects_Init(&fx, &SCORE_ONLY, NULL);
    reset_rec();
    send_startsound(1, 1, 0, 0, 0);
    send_score(9, 9);
    check(NetEffects_Drain(&fx, &d) == 2, "partial provider consumes both events");
    check(cb_calls == 1 && log_type[0] == NET_EVENT_SCORE,
          "partial provider invokes only the installed callback");
    check(NetDispatch_EventCount(&d) == 0, "partial provider emptied the ring");

    /* ---- the ctx reaches every callback (net_effects.h provider contract) -- */
    {
        int sentinel = 0x5a;
        NetEffects_Init(&fx, &FULL, &sentinel);
        reset_rec();
        send_startsound(3, 4, 0, 0, 0);
        NetEffects_Drain(&fx, &d);
        check(cap_ctx == &sentinel, "sound_start received the NetEffects ctx");
        reset_rec();
        send_stopsound(0, 4);
        NetEffects_Drain(&fx, &d);
        check(cap_ctx == &sentinel, "sound_stop received the NetEffects ctx");
        reset_rec();
        send_text(1.0f, 0, 0, "ctx");
        NetEffects_Drain(&fx, &d);
        check(cap_ctx == &sentinel, "text received the NetEffects ctx");
    }

    /* ---- audio-shaped provider (the slot layout audio/net_effects_audio.c
     *      installs): sound_start + sound_stop, everything else host-owned ---- */
    NetEffects_Init(&fx, &SOUND_ONLY, NULL);
    reset_rec();
    send_startsound(5, 6, 7, 8, 9);
    send_stopsound(-1, 6);
    send_text(2.0f, 0x11, NET_TEXT_CHANNEL_CENTER_ALT, "ignored");
    check(NetEffects_Drain(&fx, &d) == 3,
          "the audio-shaped provider consumed all three events");
    check(cb_calls == 2 &&
          log_type[0] == NET_EVENT_SOUND_START &&
          log_type[1] == NET_EVENT_SOUND_STOP,
          "the audio-shaped provider routed only the sound events");
    check(cap_ss.soundIndex == 5 && cap_ss.emitterIndex == 6 &&
          cap_ss.pos[0] == 7.0f && cap_ss.pos[1] == 8.0f && cap_ss.pos[2] == 9.0f,
          "0x28 mapping: i[0]=sound, i[1]=emitter, i[2..4]=position");
    check(cap_sp.soundIndex == -1 && cap_sp.emitterIndex == 6,
          "0x29 mapping: i[0]=sound (-1 = all), i[1]=emitter");
    check(NetDispatch_EventCount(&d) == 0, "the audio-shaped provider emptied the ring");

    /* ---- TEXT channel values are forwarded verbatim (2 / 4 / else arm) ---- */
    NetEffects_Init(&fx, &FULL, NULL);
    reset_rec();
    send_text(0.5f, 0x07, NET_TEXT_CHANNEL_CENTER_ALT, "alt");
    NetEffects_Drain(&fx, &d);
    check(cap_tx_channel == NET_TEXT_CHANNEL_CENTER_ALT && cap_tx_flags == 0x07 &&
          cap_tx_time == 0.5f && strcmp(cap_tx_text, "alt") == 0,
          "text channel 2 forwarded verbatim with flags/time");
    reset_rec();
    send_text(4.25f, 0x80, NET_TEXT_CHANNEL_CHAT, "chat");
    NetEffects_Drain(&fx, &d);
    check(cap_tx_channel == NET_TEXT_CHANNEL_CHAT && cap_tx_flags == 0x80 &&
          cap_tx_time == 4.25f && strcmp(cap_tx_text, "chat") == 0,
          "text channel 4 forwarded verbatim with flags/time");
    reset_rec();
    send_text(0.0f, 0x00, NET_TEXT_CHANNEL_CENTER, "center");
    NetEffects_Drain(&fx, &d);
    check(cap_tx_channel == NET_TEXT_CHANNEL_CENTER &&
          strcmp(cap_tx_text, "center") == 0,
          "text channel 0 (the else arm) forwarded verbatim");

    /* ---- NULL args are safe ---- */
    check(NetEffects_Drain(NULL, &d) == 0, "NULL fx drains to zero");
    NetEffects_Init(&fx, &FULL, NULL);
    check(NetEffects_Drain(&fx, NULL) == 0, "NULL dispatch drains to zero");

    printf("\nnet_effects tests: %d checks, %d failures — %s\n",
           checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
