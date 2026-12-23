/*
 * demo.h — `.DEM` recordings: the retail client's received message stream.
 *
 * Provenance: spec-derived (GPL v2 posture). Recorder 0x476d30 (header) and 0x477120
 * (record), player 0x477470 / 0x476e30 / 0x4772a0 and the VCR driver's receive 0x44cb00.
 * Format: research/notes/formats/dem.md.
 *
 *   header, 0x44 bytes: char "VAMPDEMO\0"[12], float version 0.5, int protocol 0x43,
 *                       float clock at the start of the recording, zeros
 *   record:             float seconds since the start, u32 length (< 0x800), bytes
 *   bytes:              the class byte, then the message (type byte first)
 *
 * The recorder sits in the client message loop (0x419f80), behind the Huffman decoder and
 * the reliable layer, so nothing in a file is compressed and a reliable message has
 * already lost its frame. A framed record (class bit 0: sequence long, length short, then
 * the inner class and message) is still unwrapped here because the retail player feeds
 * every record through the function that does it (0x449870).
 */
#ifndef TNP_NET_DEMO_H
#define TNP_NET_DEMO_H

#include <stddef.h>
#include <stdint.h>

#include "net/dispatch.h"

#define NET_DEMO_HEADER_BYTES 0x44
#define NET_DEMO_VERSION      0.5f
#define NET_DEMO_PROTOCOL     0x43
#define NET_DEMO_MESSAGE_MAX  0x7ff      /* longer is retail's fatal error */

typedef enum NetDemoStatus {
    NET_DEMO_END       = 0,              /* the file ends on a record boundary */
    NET_DEMO_OK        = 1,
    NET_DEMO_TRUNCATED = -1,
    NET_DEMO_TOO_LONG  = -2,
    NET_DEMO_BAD_CLASS = -3              /* an acknowledgement or an empty record */
} NetDemoStatus;

typedef struct NetDemo {
    const uint8_t *data;                 /* borrowed */
    size_t         len, pos;
    float          startClock;           /* the server's clock at time 0 */
} NetDemo;

typedef struct NetDemoMessage {
    float          time;                 /* seconds since the start of the recording */
    int            msgClass;             /* outer class byte as stored */
    int            type;                 /* message type, bytes[0] */
    const uint8_t *bytes;                /* type byte and payload */
    int            len;
} NetDemoMessage;

/* 1 when the header is one the retail player accepts. */
int NetDemo_Open(NetDemo *d, const void *data, size_t len);
void NetDemo_Rewind(NetDemo *d);

/* Time of the next record, or a negative value at the end. */
float NetDemo_NextTime(const NetDemo *d);

NetDemoStatus NetDemo_Next(NetDemo *d, NetDemoMessage *out);

/* Name in the first NEWLEVEL (0x30) message, "" when there is none. Does not move the
 * read position. */
void NetDemo_MapName(const NetDemo *d, char *out, size_t cap);

/* Run one message through the client dispatcher. Returns a NET_DISPATCH_* code. */
int NetDemo_Dispatch(NetDispatch *disp, const NetDemoMessage *m);

#endif /* TNP_NET_DEMO_H */
