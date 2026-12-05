/*
 * net_live.c — see net_live.h. Transport-to-dispatcher plumbing (netcode.md
 * §4/§5/§7). The class-1 frame layout matches net/reliable.c build_frame().
 */
#include "net/net_live.h"

#include <string.h>

int NetLive_Init(NetLive *nl, NetTransport *transport,
                 EntityPool *pool, NetEntityBaseline *baselines)
{
    if (nl == NULL || transport == NULL)
        return 0;
    memset(nl, 0, sizeof *nl);
    nl->transport = transport;
    Msg_Init(&nl->recv, nl->recvBuf, (int)sizeof nl->recvBuf);
    Msg_Init(&nl->send, nl->sendBuf, (int)sizeof nl->sendBuf);
    NetDispatch_Init(&nl->dispatch, pool, baselines);
    nl->from = 1;                       /* distinct ids so loopback is not a no-op */
    nl->to   = 0;
    return 1;
}

void NetLive_Reset(NetLive *nl)
{
    if (nl == NULL)
        return;
    nl->seqOut = 0;
    nl->lastClass = nl->lastSeq = nl->lastRc = 0;
    nl->recvFrom = nl->recvTo = 0;
    nl->dispatched = nl->shortReads = nl->malformed = nl->unimplemented = 0;
    nl->badClass = nl->shortFrames = nl->overlongFrames = nl->transportErrors = 0;
}

static int live_max(NetLive *nl)
{
    int max = nl->transport->max_message(nl->transport->ctx);
    if (max > NET_LIVE_MAX_MESSAGE) max = NET_LIVE_MAX_MESSAGE;
    return (max < 0) ? 0 : max;
}

int NetLive_SendBytes(NetLive *nl, const void *body, int len, int reliable)
{
    int max, framed;

    if (nl == NULL || nl->transport == NULL || body == NULL || len <= 0)
        return 0;
    max = live_max(nl);
    Msg_Clear(&nl->send);
    if (reliable) {
        if (len > max - NET_LIVE_FRAME_OVERHEAD)
            return 0;                    /* frame would exceed the transport max */
        nl->seqOut++;
        Msg_WriteByte(&nl->send, 1);
        Msg_WriteLong(&nl->send, (int32_t)nl->seqOut);
        Msg_WriteShort(&nl->send, len);
        Msg_WriteBuf(&nl->send, body, len);
    } else {
        if (len > max - 1)
            return 0;
        Msg_WriteByte(&nl->send, 0);
        Msg_WriteBuf(&nl->send, body, len);
    }
    if (nl->send.overflow)
        return 0;
    framed = nl->send.len;
    if (framed > max)
        return 0;
    if (!nl->transport->send(nl->transport->ctx, nl->from, nl->to,
                             nl->send.base, framed, 0))
        return 0;
    return framed;
}

int NetLive_Send(NetLive *nl, SizeBuf *sb, int reliable)
{
    if (nl == NULL || sb == NULL || sb->overflow)
        return 0;
    return NetLive_SendBytes(nl, sb->base, sb->len, reliable);
}

/*
 * The class byte has already been consumed by NetLive_Pump. For class 0 the rest
 * of the message is the body (type byte first). For class 1 the next 6 bytes are
 * {long seq, short len} and exactly len bytes of body follow; the body is
 * dispatched as its own SizeBuf window so the dispatcher's leftover check is
 * scoped to the frame, and any bytes past the declared frame are counted as an
 * overlong frame. Dispatch happens exactly once — §5 does not pin receive-side
 * dedupe/ack (see net_live.h).
 */
static int live_dispatch(NetLive *nl, int cls)
{
    SizeBuf *sb = &nl->recv;

    if (cls == 0)
        return NetDispatch_ServerToClient(&nl->dispatch, sb);

    {
        int32_t seq = Msg_ReadLong(sb);
        int len = Msg_ReadShort(sb);
        int saved, frameEnd, rc;

        if (sb->underread) {
            nl->shortFrames++;
            return NET_DISPATCH_SHORTREAD;
        }
        nl->lastSeq = (int)seq;
        if (len < 0 || sb->readPos + len > sb->len) {
            nl->shortFrames++;           /* frame declares more than was received */
            return NET_DISPATCH_SHORTREAD;
        }
        saved = sb->len;
        frameEnd = sb->readPos + len;
        sb->len = frameEnd;
        rc = NetDispatch_ServerToClient(&nl->dispatch, sb);
        sb->len = saved;
        if (frameEnd < saved)
            nl->overlongFrames++;        /* trailing bytes beyond the frame */
        return rc;
    }
}

int NetLive_Pump(NetLive *nl, int maxMessages)
{
    int processed = 0, guard = 0, cap;

    if (nl == NULL || nl->transport == NULL)
        return 0;
    cap = live_max(nl);
    if (maxMessages <= 0 || maxMessages > NET_LIVE_PUMP_MAX)
        maxMessages = NET_LIVE_PUMP_MAX;

    while (processed < maxMessages && guard++ < NET_LIVE_PUMP_MAX) {
        int from = 0, to = 0, r, cls, rc;

        r = nl->transport->receive(nl->transport->ctx, &from, &to,
                                   nl->recvBuf, cap);
        if (r == 0)
            break;                       /* queue empty */
        if (r < 0) {
            /* A malformed / too-small-buffer frame is not popped by the loopback
             * driver, so continuing would spin on it. Stop and disclose. */
            nl->transportErrors++;
            break;
        }
        nl->recvFrom = from;
        nl->recvTo   = to;
        Msg_Init(&nl->recv, nl->recvBuf, (int)sizeof nl->recvBuf);
        nl->recv.len = r;
        Msg_StartRead(&nl->recv);

        cls = Msg_ReadByte(&nl->recv);
        if (nl->recv.underread) {        /* zero-length message: no class byte */
            nl->malformed++;
            processed++;
            continue;
        }
        nl->lastClass = cls;
        if (cls == 0 || cls == 1) {
            rc = live_dispatch(nl, cls);
            nl->lastRc = rc;
            if (rc == NET_DISPATCH_OK)                 nl->dispatched++;
            else if (rc == NET_DISPATCH_SHORTREAD)     nl->shortReads++;
            else if (rc == NET_DISPATCH_MALFORMED)     nl->malformed++;
            else if (rc == NET_DISPATCH_UNIMPLEMENTED) nl->unimplemented++;
        } else {
            nl->badClass++;              /* class byte not 0/1 */
        }
        processed++;
    }
    return processed;
}
