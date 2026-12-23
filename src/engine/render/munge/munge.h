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
 * hands back that stored value and the bake uses it AS IS, like MungeTexture (decomp
 * 124910): `light` above is the stored sample. The brightness comes back in the gamma
 * table (0.8). Checked against the retail capture, see README.
 *
 * GEOMETRY (renderer.md §8): light samples sit on the corners of cells of `0x10 >> mip`
 * texels, so the surface is `(lightWidth - 1) * (0x10 >> mip)` by `(lightHeight - 1) * ...`,
 * the face's extent in the texture space of that mip. Retail allocates one cell more each
 * way and never writes it; its span clamp (DAT_006afc3c) ends where this surface does. The
 * texture's own mip of the same number is wrapped into it.
 *
 * MIP (R_DrawFace 0x48d890, decomp 119904): from the depth of the face's nearest visible
 * corner, against vp_mipdist, or vp_mipdistwall for faces flagged FF_ISWALL: at 1, 2 and
 * over 4 times the distance the mip is 1, 2 and 3. Liquids always use mip 0.
 *
 * PORT DECISIONS (documented in munge/README.md, not silently invented):
 *   - MINLIGHT (DAT_006b61d0) is its compiled default 0x20 (vp_ambientlight,
 *     decomp:114918); the console variable that can change it is not wired.
 *   - vp_mipdist and vp_mipdistwall are their compiled defaults (decomp 114924); the
 *     console variables are not wired.
 *   - A texture over MUNGE_STAGING_LIMIT is refused, as in retail (a Sys_Error there);
 *     the caller falls back to raw mip0. The SURFACE has no texel limit of its own, only
 *     the sanity bound of 256 light samples per axis.
 *
 * Platform surface: none, only sqrtf, fabsf and ceilf. The caller owns every buffer.
 *
 * Provenance: spec-derived (GPL v2 posture), from renderer.md and vbm.md.
 */
#ifndef TNP_RENDER_MUNGE_H
#define TNP_RENDER_MUNGE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Minimum light clamp (DAT_006b61d0). */
#define MUNGE_MINLIGHT 0x20   /* vp_ambientlight default, DAT_006b61d0 (decomp:114918) */

/* Texels between two light samples at mip 0. */
#define MUNGE_SURFACE_SCALE 16
#define MUNGE_MIPS          4
#define MUNGE_MAX_SAMPLES   256
#define MUNGE_MIPDIST       250.0f    /* vp_mipdist     0x437a0000 */
#define MUNGE_MIPDIST_WALL  160.0f    /* vp_mipdistwall 0x43200000 */

/* Largest SOURCE texture: retail errors with "MungeTexture: Invalid texture size" when
 * its staging copy, the texture plus 16 wrapped columns, exceeds this many bytes:
 * height * (width + 16) > 0x16900. It says nothing about the baked surface. */
#define MUNGE_STAGING_LIMIT 0x16900u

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
 * Surface dimensions of a face's bake at a mip: (su - 1) by (sv - 1) cells of 16 >> mip
 * texels, at least one cell each way. Returns 1 and fills outW/outH for 1..256 light
 * samples per axis; returns 0 otherwise (caller falls back to raw mip0).
 */
int Munge_SurfaceDims(int su, int sv, int mip, int *outW, int *outH);

/* The mip for a face whose nearest visible corner is `depth` away. */
int Munge_MipForDepth(float depth, int wall);

/* Stored 7-bit lightmap sample -> light: the sample itself, bounded to 0..255. */
int Munge_StoredToLight(int stored);

/*
 * Bake one face's shaded surface.
 *
 *   decoded  su*sv stored (halved) lightmap texels, i.e. Map_LightmapDecode's
 *            output, used as the light without doubling.
 *   su, sv   lightmap dimensions (MapFace.lightWidth / lightHeight).
 *   tex      texW*texH raw palette indices of the texture's mip `mip` (stride texW).
 *   offU/V   where the surface starts in that mip, in its texels.
 *   colormap TEX_COLORMAP_BYTES (64*256) shared colour table.
 *   out      destination, tightly packed, dimensions from Munge_SurfaceDims.
 *
 * out[sy*w + sx] = colormap[row*256 + tex[((sy+offV) % texH)*texW + (sx+offU) % texW]]
 * with row interpolated between the light samples on the corners of the cell.
 * Returns 1 on success, 0 on a bad argument (NULL, zero dimension) or a texture over
 * MUNGE_STAGING_LIMIT.
 */
int Munge_Bake(const uint8_t *decoded, int su, int sv,
               const uint8_t *tex, int texW, int texH,
               int offU, int offV,
               const uint8_t *colormap, int mip, uint8_t *out);

/* Can Munge_Bake do it? 0 = bad sizes, or a texture over MUNGE_STAGING_LIMIT. */
int Munge_Fits(int su, int sv, int texW, int texH, int mip);

/*
 * The same for some cells of a surface that is there already: cells[0] <= column < cells[2],
 * cells[1] <= row < cells[3], bounded to the surface. `out` is the whole surface.
 */
int Munge_BakeCells(const uint8_t *decoded, int su, int sv,
                    const uint8_t *tex, int texW, int texH,
                    int offU, int offV, const uint8_t *colormap, int mip,
                    const int cells[4], uint8_t *out);

/*
 * Add a moving light to the light samples of a face (0x4a0d50): full strength where it is
 * nearest, nothing where the sphere of `radius` around it leaves the plane.
 *
 *   s, t    the light's place on the surface, in mip 0 texels from the first sample
 *   dist    its distance from the plane, not negative
 *   level   what it adds with its centre on the plane, 0..255
 *
 * samples may be NULL to only ask. 0 = the light does not reach the face.
 */
int Munge_AddLight(uint8_t *samples, int su, int sv, float s, float t, float dist,
                   float radius, int level);

#ifdef __cplusplus
}
#endif

#endif /* TNP_RENDER_MUNGE_H */
