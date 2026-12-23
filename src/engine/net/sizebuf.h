/*
 * sizebuf.h — the byte-oriented message buffer and primitive serializers
 * (netcode.md §1.1/§2, MSG_* 0x42b680-0x42c25f).
 *
 * The port uses a C-friendly {base,cap,len,readPos} struct instead of the retail
 * four-dword ABI; the wire encoding is identical: little-endian, unaligned,
 * errors are non-fatal (writers drop the write and set overflow; readers return 0
 * and set underread; a failed read poisons the rest, matching retail's
 * remaining-count=0). Angle readers return 0 on failure; angle16 applies the
 * formula to zero bytes, as retail does. Not yet wired to message dispatch.
 *
 * Provenance: spec-derived (GPL v2 posture), from netcode.md.
 */
#ifndef TNP_SIZEBUF_H
#define TNP_SIZEBUF_H

#include <stddef.h>
#include <stdint.h>

typedef struct SizeBuf {
    uint8_t *base;
    int      cap;
    int      len;        /* write cursor / bytes written */
    int      readPos;    /* read cursor */
    int      overflow;
    int      underread;
    int      poisoned;   /* a failed read poisons the rest (retail cursize=0) */
} SizeBuf;

void Msg_Init(SizeBuf *sb, uint8_t *base, int cap);
void Msg_Clear(SizeBuf *sb);
void Msg_StartRead(SizeBuf *sb);
void Msg_Shuffle(SizeBuf *sb);      /* base/data are always equal here */
void Msg_Discard(SizeBuf *sb);      /* retail logs remaining bytes; no drop */

/* Writers (one-byte/word/dword/float/string/block; angle/fixed-point helpers). */
void Msg_WriteByte(SizeBuf *sb, int v);
void Msg_WriteShort(SizeBuf *sb, int v);
void Msg_WriteLong(SizeBuf *sb, int32_t v);
void Msg_WriteFloat(SizeBuf *sb, float f);
void Msg_WriteString(SizeBuf *sb, const char *s);
void Msg_WriteBuf(SizeBuf *sb, const void *data, int len);
void Msg_WriteAngle(SizeBuf *sb, float radians);        /* 1 byte */
void Msg_WriteAngle16(SizeBuf *sb, float radians);      /* 2 bytes */
void Msg_WriteI8(SizeBuf *sb, float f);
void Msg_WriteFrac8(SizeBuf *sb, float f);
void Msg_WriteRatio8(SizeBuf *sb, float f, float scale);
void Msg_WriteF16(SizeBuf *sb, float f);

/* Readers (0 on under-read / overflow; all-strings are copied + terminated). */
int   Msg_ReadByte(SizeBuf *sb);
int   Msg_ReadShort(SizeBuf *sb);
int32_t Msg_ReadLong(SizeBuf *sb);
float Msg_ReadFloat(SizeBuf *sb);
int   Msg_ReadString(SizeBuf *sb, char *out, int cap);
int   Msg_ReadBuf(SizeBuf *sb, void *out, int len);
float Msg_ReadAngle(SizeBuf *sb);
float Msg_ReadAngle16(SizeBuf *sb);
float Msg_ReadI8(SizeBuf *sb);
float Msg_ReadFrac8(SizeBuf *sb);
float Msg_ReadRatio8(SizeBuf *sb, float scale);
float Msg_ReadF16(SizeBuf *sb);

#endif /* TNP_SIZEBUF_H */
