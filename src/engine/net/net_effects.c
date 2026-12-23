/*
 * net_effects.c — drain the §7 effect ring and route each event to a provider.
 *
 * Pure decoder/router: no engine calls, no allocation, no state beyond the
 * provider pointer held in the caller's NetEffects. See net_effects.h for the
 * provider contract and the per-event field provenance.
 *
 * Provenance: spec-derived (GPL v2 posture), see net_effects.h.
 */
#include "net/net_effects.h"

void NetEffects_Init(NetEffects *fx, const NetEffectsProvider *provider, void *ctx)
{
    if (fx == NULL)
        return;
    fx->provider = provider;
    fx->ctx = ctx;
}

int NetEffects_Drain(NetEffects *fx, NetDispatch *d)
{
    NetEvent ev;
    int n = 0;

    if (fx == NULL || d == NULL)
        return 0;

    while (NetDispatch_TakeEvent(d, &ev)) {
        const NetEffectsProvider *p = fx->provider;

        n++;
        if (p == NULL)
            continue;                       /* drain-and-discard */

        switch (ev.type) {
        case NET_EVENT_SOUND_START:
            if (p->sound_start) {
                NetSoundStartEvent s;
                s.soundIndex   = ev.i[0];
                s.emitterIndex = ev.i[1];
                s.pos[0] = (float)ev.i[2];
                s.pos[1] = (float)ev.i[3];
                s.pos[2] = (float)ev.i[4];
                p->sound_start(fx->ctx, &s);
            }
            break;

        case NET_EVENT_SOUND_STOP:
            if (p->sound_stop) {
                NetSoundStopEvent s;
                s.soundIndex   = ev.i[0];
                s.emitterIndex = ev.i[1];
                p->sound_stop(fx->ctx, &s);
            }
            break;

        case NET_EVENT_PARTICLE:
            if (p->particle) {
                NetParticleEvent q;
                int j;
                q.type0 = ev.i[0];
                q.type1 = ev.i[1];
                q.pos[0] = ev.f[0];
                q.pos[1] = ev.f[1];
                q.pos[2] = ev.f[2];
                q.f = ev.f[3];
                q.extraKind = ev.count;
                for (j = 0; j < 3; j++)
                    q.extra[j] = 0.0f;
                if (ev.count == 1) {
                    for (j = 0; j < 3; j++)
                        q.extra[j] = (float)ev.i[2 + j];
                } else if (ev.count == 2) {
                    for (j = 0; j < 3; j++)
                        q.extra[j] = ev.f[4 + j];
                }
                p->particle(fx->ctx, &q);
            }
            break;

        case NET_EVENT_TEXT:
            if (p->text) {
                NetTextEvent t;
                t.time    = ev.f[0];
                t.flags   = ev.i[0];
                t.channel = ev.i[1];
                t.text    = ev.text;
                p->text(fx->ctx, &t);
            }
            break;

        case NET_EVENT_TRANSITION:
            if (p->transition)
                p->transition(fx->ctx, ev.text);
            break;

        case NET_EVENT_NEWLEVEL:
            if (p->newlevel) {
                NetNewLevelEvent nl;
                nl.args[0] = ev.i[0];
                nl.args[1] = ev.i[1];
                nl.args[2] = ev.i[2];
                nl.map     = ev.text;
                p->newlevel(fx->ctx, &nl);
            }
            break;

        case NET_EVENT_SCORE:
            if (p->score) {
                NetScoreEvent sc;
                sc.playerId = ev.i[0];
                sc.score    = ev.i[1];
                p->score(fx->ctx, &sc);
            }
            break;

        case NET_EVENT_WELCOME:
            if (p->welcome)
                p->welcome(fx->ctx, ev.i[0], ev.count);
            break;

        case NET_EVENT_PLAYERINFO:
            if (p->playerinfo)
                p->playerinfo(fx->ctx, ev.i[0], ev.i[1]);
            break;

        case NET_EVENT_ACTIVEPULSE:
            if (p->activepulse)
                p->activepulse(fx->ctx, ev.raw, NET_DISPATCH_ACTIVEPULSE_BYTES);
            break;

        default:
            /* Unknown event type: consumed, not routed (defensive — the
             * dispatcher only ever pushes the NET_EVENT_* types above). */
            break;
        }
    }

    return n;
}
