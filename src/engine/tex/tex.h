/*
 * tex.h — Take No Prisoners (Vampire engine) TEX subsystem: `.TEX` mip textures
 * and the shared colour tables, subsystem 5.
 *
 * Phase 3 port of the texture/colour layer documented in
 * research/notes/analysis/textures.md and research/notes/formats/tex.md. The
 * `.TEX` format is confirmed three independent ways (recovered producer
 * MIPGEN.POC, byte-exact tiling of all 1033 shipped retail `.TEX`, and a
 * demo/retail byte-identity check) — see formats/tex.md §0.
 *
 * WHAT THIS LANE IS, AND IS NOT.
 *   IN  — read one `.TEX` through Resource_LoadFile, validate the 20-byte
 *         rmiptex_t header and the 4-level mip chain, store the four raw mip
 *         levels in the zone, and hand the renderer pointers + sizes. Load and
 *         expose the three shared colour tables (VAMPIRE.PAL, COLORMAP.LMP,
 *         TRANSTBL.LMP).
 *   OUT — everything the renderer owns and this lane must not invent: the surface
 *         cache (VP_InitSurfaceCache 0x4a0570, tag-13 per-mip surfaces, the
 *         per-face dirty bits at face+0x04 bits 28-31), MungeTexture 0x4a05e0
 *         (lightmap decode, dimmer jitter, dynamic lights, the row-delta
 *         coding), the hardware upload path (VP_BuildTextureCache 0x493b80,
 *         which uploads only 3 mips), mip/LOD selection, the tint `.TBL` tables,
 *         and gamma/brightness/contrast. Those are renderer-lane behaviour; the
 *         notes do not pin a cache eviction policy for the raw blob either
 *         (textures.md §5.1: "no eviction policy exists"), so this lane keeps the
 *         minimal surface and records the gap in tex/README.md.
 *
 * `.TEX` MIPS ARE RAW. formats/tex.md §1.3/§7.1 once claimed MungeTexture
 * decodes a per-mip RLE sub-encoding; verification/textures-audit.md refuted it
 * (textures.md §2.2, §10 item 1). The byte-run codec decodes VBM *lightmaps* at
 * face+0x54, never `.TEX` pixels. Once the VPK layer is decoded the on-disk mip
 * bytes are the source form and are stored verbatim here — no second decode.
 *
 * COLOUR TABLES ARE GLOBAL SINGLETONS, NOT PER-TEXTURE. There is no embedded
 * palette in any `.TEX` (formats/tex.md §0); every texture, sprite and lightmap
 * resolves through the one shared VAMPIRE.PAL (768 B). The 64x256 colormap
 * (DAT_006b8460) stays live at runtime for sprites (PHASE2-FINDINGS §4 "Baked
 * lighting"); only 16,384 of the 16,640 on-disk bytes are addressable (rows
 * 0-63; row 64 is dead — textures.md §3.1, §10 item 10). DAT_006b7e50 is
 * TRANSTBL.LMP, the 256x256 two-source blend LUT (textures.md §3).
 *
 * LAYERING. Input is a name resolved through Resource_LoadFile
 * (src/engine/resource) — no path handling, no bundled assets, the caller
 * supplies the mounted pack. Storage is the current zone (src/engine/zone): the
 * raw mip blob is a purgable block with an owner slot (zone.h), the colour tables
 * are permanent blocks that stay live for the session. This module does not
 * include, link or call the renderer, the map loader, or src/pal beyond PAL_Log.
 *
 * Platform surface: PAL only (PAL_Log for warnings) plus the zone allocator and
 * the resource layer. tex.c includes no libc header beyond <stddef.h>,
 * <stdint.h> and <stdarg.h> (freestanding, no link-time symbols), so
 * `make -C src/engine boundary` still sees only PAL_, Resource_ and Zone_ in this
 * object. Portable C11; the little-endian header is decoded byte-by-byte, so the
 * host's byte order does not matter.
 *
 * Licensing posture (docs/PROJECT-SPEC.md §3.1.1): GPL v2 derivative. The
 * decompiled tnp.exe bodies cited by address are specification only — nothing
 * here is copied from the binary.
 */
#ifndef TNP_TEX_H
#define TNP_TEX_H

#include <stddef.h>
#include <stdint.h>

#include "zone.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Pinned constants                                                    */
/* ------------------------------------------------------------------ */

/*
 * rmiptex_t / miptex_t header (formats/tex.md §1.1, MIPGEN.POC:32-37):
 *   { int16 width; int16 height; int32 texOfs[4]; }  == 20 bytes.
 * texOfs[0] is always 20 (MIPGEN.POC:319, observed 1033/1033).
 */
#define TEX_HEADER_SIZE   20u
#define TEX_MIP_LEVELS     4u

/*
 * The 64x64 default. DEFAULT.TEX is 64x64 with mipOfs (20, 4116, 5140, 5396)
 * and closes at 5460 bytes (textures.md §2, formats/tex.md §1.1). It is not a
 * special parse path — it is the fallback texture the engine names — and it
 * flows through Tex_Load exactly like any other `.TEX`; the constant is here so
 * callers and the harness can name it.
 */
#define TEX_DEFAULT_DIM   64

/*
 * Colour tables (textures.md §3). Sizes are the addressable bytes, not the
 * on-disk bytes: COLORMAP.LMP is 16,640 B on disk but only 16,384 B (rows 0-63)
 * are loaded and reachable (textures.md §3.1, §10 item 10).
 */
#define TEX_PALETTE_ENTRIES   256u
#define TEX_PALETTE_BYTES     768u   /* 256 * RGB triples, no header          */
#define TEX_COLORMAP_ROWS      64u   /* addressable rows (row 64 is dead)     */
#define TEX_COLORMAP_COLS     256u
#define TEX_COLORMAP_BYTES  (TEX_COLORMAP_ROWS * TEX_COLORMAP_COLS) /* 16384  */
#define TEX_COLORMAP_DISK_BYTES 16640u /* 65 rows on disk                     */
#define TEX_TRANSTBL_SIZE   65536u   /* 256 * 256 blend LUT (DAT_006b7e50)    */

/* Port-internal: the name a texture was loaded under (the file has no name). */
#define TEX_NAME_MAX 96u

/*
 * Colormap row law (textures.md §3.1, confirmed at two identical sites):
 * a light value 0..255 selects row (0xff - light) >> 2, i.e. 256 light levels
 * collapse to 64 rows. Light 0xff -> row 0, light 0x00..0x03 -> row 63. Row 0
 * is a remap, not an identity row. Tex_ColormapRowForLight applies this law.
 */
#define TEX_COLORMAP_MAX_ROW (TEX_COLORMAP_ROWS - 1u) /* 63 */

/* ------------------------------------------------------------------ */
/* Result / diagnostics                                                */
/* ------------------------------------------------------------------ */

typedef enum tex_result {
    TEX_OK           =  0,
    TEX_ERR_RESOURCE = -1,  /* Resource_LoadFile failed for this name          */
    TEX_ERR_FORMAT   = -2,  /* bad header: dims, mip offsets, or tiling        */
    TEX_ERR_MEMORY   = -3,  /* zone refused, or a purged texture's data is gone */
    TEX_ERR_ARG      = -4,  /* NULL argument                                   */
    TEX_ERR_NOZONE   = -5   /* no current zone — call Zone_Create first        */
} tex_result;

/* ------------------------------------------------------------------ */
/* Records                                                             */
/* ------------------------------------------------------------------ */

/*
 * One mip level: a pointer to raw 8-bit indexed pixels and its byte count.
 * `pixels` points into the texture's zone block (blob + mipOfs[level]); it is
 * owned by the Tex and released by Tex_Free. `size` is (w>>level)*(h>>level).
 */
typedef struct TexMip {
    const uint8_t *pixels;
    size_t         size;
} TexMip;

/*
 * The parsed 20-byte header, kept verbatim for diagnostics. The engine reads all
 * four mip offsets at runtime (VP_GetFaceMipPixels 0x484ab0 reads mipOfs[0..3],
 * textures.md §2.1); the "+0x10 is what lies past the header" open question is
 * closed — +0x10 is mipOfs[3].
 */
typedef struct TexHeader {
    int16_t  width;
    int16_t  height;
    int32_t  mipOfs[TEX_MIP_LEVELS];
} TexHeader;

/* Opaque loaded texture (layout is private; see tex.c). */
typedef struct Tex Tex;

/* ------------------------------------------------------------------ */
/* Colour tables (global, loaded once)                                 */
/* ------------------------------------------------------------------ */

/*
 * Tex_Init — load the three shared colour tables into the current zone.
 *
 * Requires a current zone (Zone_Create + Zone_SetCurrent) and a mounted pack
 * (Resource_Init). Loads VAMPIRE.PAL (768 B), COLORMAP.LMP (first 16,384 B of
 * the 16,640 on disk) and TRANSTBL.LMP (65,536 B). Idempotent: a second call
 * after a successful one is a no-op returning TEX_OK. Returns TEX_ERR_NOZONE
 * with no current zone, TEX_ERR_RESOURCE if a table is absent, TEX_ERR_FORMAT
 * if one is the wrong size, or TEX_ERR_MEMORY if the zone refuses.
 */
tex_result Tex_Init(void);

/* Tex_Shutdown — release the colour tables. Idempotent. */
void Tex_Shutdown(void);

/* Non-zero once the colour tables are resident. */
int Tex_ColorTablesLoaded(void);

/* The raw shared palette (TEX_PALETTE_BYTES). NULL when not loaded. */
const uint8_t *Tex_Palette(void);

/* Palette as presented: VAMPIRE.PAL through retail's gamma table (0x482350). Each
 * control is 0..1; retail defaults GAMMA 0.8, BRIGHTNESS 0.5, CONTRAST 0.5 (the last
 * two are neutral there). Fills 768 bytes; returns 0 with no palette loaded. */
int Tex_PresentPalette(float gamma, float brightness, float contrast, uint8_t out[768]);

/* The addressable colormap, 64 rows of 256 (TEX_COLORMAP_BYTES). NULL if not
 * loaded. Row r maps palette index -> shaded index (textures.md §3). */
const uint8_t *Tex_Colormap(void);

/* One colormap row (row in [0, 63]); NULL for an out-of-range row or when not
 * loaded. This is the "colormap row per object" the renderer needs. */
const uint8_t *Tex_ColormapRow(int row);

/*
 * The colormap row a light value selects, applying the pinned law
 * (0xff - light) >> 2 (textures.md §3.1). `light` is clamped to [0, 255] first,
 * so the result is always a valid row index in [0, 63]. Returns the row pointer,
 * or NULL when the tables are not loaded.
 */
const uint8_t *Tex_ColormapRowForLight(int light);

/* The 256x256 two-source blend LUT (TEX_TRANSTBL_SIZE). NULL when not loaded.
 * dst = tbl[a*256 + b] (textures.md §3). */
const uint8_t *Tex_TransTBL(void);

/* Addressable sizes (constant once loaded; 0 before Tex_Init succeeds). */
size_t Tex_PaletteSize(void);
size_t Tex_ColormapSize(void);
size_t Tex_TransTBLSize(void);

/* ------------------------------------------------------------------ */
/* Per-texture lifecycle                                               */
/* ------------------------------------------------------------------ */

/*
 * Tex_Load — resolve `name` through the resource layer, validate the header and
 * mip chain, and store the four raw mip levels in the current zone.
 *
 * The name is normalised by the resource layer, so "textures/acid01.tex" and
 * "TEXTURES\\ACID01.TEX" resolve to the same entry. The blob is read whole
 * through Resource_LoadFile (decompressed when the entry is RLE), then copied
 * into one purgable zone block (tag ZONE_TAG_PURGABLE with an owner slot, per
 * zone.h) and the resource blob is released. The four mips are the raw bytes at
 * blob + mipOfs[i]; no second decode is performed (textures.md §2.2).
 *
 * Validation (formats/tex.md §2, textures.md §2): width/height > 0 and every
 * halved mip dimension > 0; mipOfs[0] == 20; the chain
 * mipOfs[i+1] == mipOfs[i] + size_i; and mipOfs[3] + size_3 == blob size (no
 * trailer). All 1033 shipped `.TEX` satisfy these (formats/tex.md §5).
 *
 * Returns NULL and sets Tex_LastError on a resource miss, a malformed header,
 * or a zone refusal. The original fatals on some of these; the port reports so a
 * harness can enumerate a whole pack.
 */
Tex *Tex_Load(const char *name);

/*
 * Tex_Free — release the texture's pixel block and its handle. NULL is a no-op.
 * If the pixel block was already purged by the zone (owner slot nulled), only
 * the handle is released.
 */
void Tex_Free(Tex *tex);

/* `fn` is called before Tex_Load or Tex_Free, which can take the pixels of any texture away, for
 * whoever still has to draw from one. */
void Tex_OnChange(void (*fn)(void));

/*
 * Tex_GetMips — fill out[0..3] with the four mip pointers and sizes. Returns
 * TEX_OK on success, TEX_ERR_ARG on a NULL argument, or TEX_ERR_MEMORY when the
 * texture's data has been purged (the caller must reload). Pure: it does not
 * render, munge, or touch the surface cache.
 */
tex_result Tex_GetMips(const Tex *tex, TexMip out[TEX_MIP_LEVELS]);

/* ------------------------------------------------------------------ */
/* Per-texture accessors                                               */
/* ------------------------------------------------------------------ */

int             Tex_Width(const Tex *tex);   /* mip 0 width, 0 if NULL        */
int             Tex_Height(const Tex *tex);  /* mip 0 height, 0 if NULL       */
size_t          Tex_MipSize(const Tex *tex, int level); /* (w>>i)*(h>>i)      */
const TexHeader *Tex_Header(const Tex *tex); /* parsed header, NULL if NULL   */
const char     *Tex_Name(const Tex *tex);    /* name it was loaded under, ""  */
size_t          Tex_BytesAllocated(const Tex *tex); /* pixel block bytes       */

/* Stable text for a tex_result. Static storage, never NULL. */
const char *Tex_StatusText(tex_result r);

/* Last load failure ("" when the last load succeeded). Static storage,
 * overwritten by the next Tex_Load / Tex_Init. */
const char *Tex_LastError(void);

/* Why the last failed call failed. After Tex_Load returned NULL, TEX_ERR_MEMORY means that it
 * may work later; anything else is final. */
tex_result Tex_LastResult(void);

#ifdef __cplusplus
}
#endif

#endif /* TNP_TEX_H */
