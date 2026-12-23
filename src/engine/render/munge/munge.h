/*
 * munge.h — SURFACE-CACHE LIGHTING (the MungeTexture bake) for world faces.
 *
 * This is the port of the bake half of MungeTexture 0x4a05e0 (renderer.md §8),
 * the step that turns a face's decoded lightmap + raw mip0 into a shaded
 * surface-cache record the span drawer can byte-copy with no per-pixel lighting
 * (renderer.md §0.1, §8: "no colormap lookup and no lightmap read in this loop").
 *
 * WHAT IT DOES (renderer.md §8 step 4, the colormap row law, confirmed at two
 * sites and re-pinned in tex.h):
 *
 *     row = (0xff - clamp(light, MINLIGHT, 0xff)) >> 2      ; 64 rows
 *     out[texel] = colormap[row*256 + mip0_texel]
 *
 * The lightmap is stored 7-bit RLE (bit7 is the run flag), so the value the
 * loader's encoder writes is `raw >> 1` (types/vbm.md LightmapBlob). Map_LightmapDecode
 * hands back that stored, halved value. The bake reconstructs the full-range
 * light with `light = stored << 1` before applying the row law — see README for
 * the measured evidence (COMPANY.VBM raw source spans 88..255, stored 44..127)
 * that the halved value alone would pin every face to the dark half of the
 * colormap (rows 32..63) and could never brighten.
 *
 * GEOMETRY (renderer.md §8): the munged surface is `(0x10>>mip) * lightWidth`
 * by `(0x10>>mip) * lightHeight`; at mip0 that is 16*su x 16*sv, i.e. the
 * lightmap upscaled 16x, which is the face's texture-space extent (one lightmap
 * sample per 16x16 texture texels). The raw mip0 is wrapped into that surface
 * and each surface texel is shaded by the lightmap texel that covers it.
 *
 * PORT DECISIONS (documented in munge/README.md, not silently invented):
 *   - MINLIGHT (DAT_006b61d0) is taken as 0: no ambient floor, so fullbright
 *     texels (light 0xff) reach colormap row 0 and nothing is force-lifted.
 *   - The lightmap->texture spatial alignment uses the 16x upscale with the mip0
 *     wrapped modulo its own size. The exact lightmap/texture basis is unpinned
 *     (types/vbm.md open question 3: the texSys six-float meaning), so this is
 *     the faithful-to-geometry approximation, not a recovered mapping.
 *   - Oversized faces (surface over MUNGE_MAX_SURFACE_TEXELS) are rejected so the
 *     caller falls back to raw mip0 rather than allocating unbounded memory.
 *
 * Platform surface: none. Pure integer arithmetic over caller memory, portable
 * C11, no libc. The caller owns every buffer.
 */
#ifndef TNP_RENDER_MUNGE_H
#define TNP_RENDER_MUNGE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Minimum light clamp (DAT_006b61d0). Port decision: 0 — see README. */
#define MUNGE_MINLIGHT 0x20   /* vp_ambientlight default, DAT_006b61d0 (decomp:114918) */

/* Lightmap texel covers MUNGE_SURFACE_SCALE^2 surface texels (0x10 >> mip at
 * mip 0). */
#define MUNGE_SURFACE_SCALE 16

/* Per-face surface cap in texels. The retail errors with "MungeTexture: Invalid
 * texture size" when w*(w+h) > 0x16900 (renderer.md §9); the port uses the same
 * 0x16900 budget as a flat texel cap and falls back to raw mip0 above it. */
#define MUNGE_MAX_SURFACE_TEXELS 0x16900u

/* Colormap geometry the bake indexes (tex.h TEX_COLORMAP_*). */
#define MUNGE_COLORMAP_ROWS 64
#define MUNGE_COLORMAP_COLS 256

/*
 * The colormap row a light value selects: (0xff - clamp(light, MINLIGHT, 0xff))
 * >> 2, i.e. 256 light levels collapse to 64 rows (tex.h "colormap row law").
 * light is clamped first, so the result is always in [0, 63].
 */
int Munge_LightToRow(int light);

/*
 * Surface dimensions a face's lightmap bakes to: outW = 16*su, outH = 16*sv.
 * Returns 1 and fills outW/outH when the lightmap is non-degenerate and the
 * surface fits MUNGE_MAX_SURFACE_TEXELS; returns 0 otherwise (caller falls back
 * to raw mip0).
 */
int Munge_SurfaceDims(int su, int sv, int *outW, int *outH);

/* Stored 7-bit lightmap sample -> 0..255 light. */
int Munge_StoredToLight(int stored);

/*
 * Bake one face's shaded surface.
 *
 *   decoded  su*sv stored (halved) lightmap texels, i.e. Map_LightmapDecode's
 *            output. The bake reconstructs light = decoded[i] << 1.
 *   su, sv   lightmap dimensions (MapFace.lightWidth / lightHeight).
 *   mip0     texW*texH raw palette indices (row-major, stride texW).
 *   colormap TEX_COLORMAP_BYTES (64*256) shared colour table.
 *   out      outW*outH destination (row-major, stride outW), outW/outH from
 *            Munge_SurfaceDims.
 *
 * out[sy*outW + sx] = colormap[row*256 + mip0[(sy % texH)*texW + (sx % texW)]]
 * with row from lightmap texel (sy/16, sx/16). Returns 1 on success, 0 on a bad
 * argument (NULL, zero dimension, or out smaller than outW*outH).
 */
int Munge_Bake(const uint8_t *decoded, int su, int sv,
               const uint8_t *mip0, int texW, int texH,
               int offU, int offV,
               const uint8_t *colormap,
               uint8_t *out, int outW, int outH);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_MUNGE_H */
