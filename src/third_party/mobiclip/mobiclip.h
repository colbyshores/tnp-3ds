/*
 * MobiClip Video decoder
 * Copyright (c) 2015-2016 Florian Nouwt
 * Copyright (c) 2017 Adib Surani
 * Copyright (c) 2020 Paul B Mahol
 *
 * Taken from FFmpeg 6.1, libavcodec/mobiclip.c, and changed on 2026-12-25 for Take No Prisoners: its interface.
 *
 * FFmpeg is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FFmpeg is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FFmpeg; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */
#ifndef MOBICLIP_H
#define MOBICLIP_H

#include <stddef.h>
#include <stdint.h>

#define MOBICLIP_WIDEST 1024

typedef struct MobiclipMove { int x, y; } MobiclipMove;

typedef struct Mobiclip {
    int          width, height, stride[3];
    uint8_t     *pic[6][3];             /* the last six pictures: Y, U, V, chroma of half the size */
    int          now, begun, moflex, quantizer;
    MobiclipMove move[MOBICLIP_WIDEST / 16 + 3];
} Mobiclip;

/* Bytes Mobiclip_Open wants at `mem`, which stays the caller's. */
size_t Mobiclip_Size(int width, int height);
int    Mobiclip_Open(Mobiclip *m, int width, int height, void *mem);     /* 0 = no such size */

/* The next picture. `plane` is good for the next five. 0 = the data is no such picture; what comes after it is wrong until the
 * next one that stands for itself. */
int    Mobiclip_Picture(Mobiclip *m, const uint8_t *data, size_t size, const uint8_t *plane[3]);

#endif
