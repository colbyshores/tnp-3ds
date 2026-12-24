/*
 * gpu_light.c - see gpu_light.h.
 *
 * Provenance: spec-derived (GPL v2 posture); retail addresses are cited in the code.
 */
#include "gpu_light.h"

#include <math.h>
#include <string.h>

void GpuLight_Count(GpuStretch *s, const uint8_t *rgb, uint32_t corners)
{
    for (; corners > 0u; corners--, rgb += 3)
        s->hist[(rgb[0] + rgb[1] + rgb[2]) / 3]++;
}

/* PINNED, 0x494a04 to 0x49534f, all in integers. The largest crowd is FACIFY's "no light", 51; it is
 * set to the size of the next one so that it does not take the whole range. */
void GpuLight_Stretch(GpuStretch *s, uint8_t table[256])
{
    uint32_t most = 0u, next = 0u, sum = 0u, part[256];
    int      i, k = 0;

    for (i = 0; i < 256; i++)
        if (s->hist[i] > most) {
            most = s->hist[i];
            k = i;
        }
    for (i = 0; i < 256; i++)
        if (i != k && s->hist[i] > next)
            next = s->hist[i];
    for (i = 0; i < 256; i++) {
        sum += i == k ? next : s->hist[i];
        part[i] = sum;
    }
    for (i = 0; i < 256; i++)
        table[i] = (uint8_t) (part[i] * 255u / (sum + 1u));
}

void GpuLight_MapTable(const Map *map, uint8_t table[256])
{
    GpuStretch s;
    uint32_t   i;

    memset(&s, 0, sizeof s);
    for (i = 0; i < map->faceCount; i++)
        if (map->faces[i].vertexColors != NULL)
            GpuLight_Count(&s, map->faces[i].vertexColors, map->faces[i].vertexCount);
    GpuLight_Stretch(&s, table);
}

/* PINNED constants 0x4e4fd8..0x4e5030, as in Tex_PresentPalette. */
void GpuLight_Gamma(float gamma, float brightness, float contrast, uint8_t table[256])
{
    const float c = 1.0f - contrast, k = powf(c + 0.5f, c > 0.5f ? 3.0f : 0.5f);
    int         i;

    for (i = 0; i < 256; i++) {
        float x = powf(((float) i + 0.5f) * (1.0f / 255.5f), gamma) * 255.0f + 0.5f;
        float d = x < 128.0f ? 128.0f - x : x - 128.0f;
        float y = powf(d * (1.0f / 128.0f), k);

        x = ((x < 128.0f ? -y : y) + 1.0f) * 128.0f - (80.0f - 160.0f * brightness);
        table[i] = (uint8_t) lrintf(x < 0.0f ? 0.0f : x > 255.0f ? 255.0f : x);
    }
}

uint8_t GpuLight_Final(float c, const uint8_t gamma[256])
{
    return gamma[c <= GPU_AMBIENT ? (int) GPU_AMBIENT : c >= 255.0f ? 255 : (int) lrintf(c)];
}

void GpuLight_Line(const uint8_t gamma[256], float *slope, float *base)
{
    float sx = 0.0f, sy = 0.0f, sxx = 0.0f, sxy = 0.0f, n = 0.0f;
    int   i;

    for (i = (int) GPU_AMBIENT; i < 256; i++, n += 1.0f) {
        const float x = (float) i, y = (float) gamma[i];

        sx += x; sy += y; sxx += x * x; sxy += x * y;
    }
    *slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
    *base = (sy - *slope * sx) / n;
}

/* PINNED, 0x496267: twice the area of the triangle at `i`, squared; a before it, c after it. Equal ones
 * are common and the rounding decides between them, so it is done as there: differences and one factor
 * of two of the squares in 32 bits, the rest in 64. */
static double corner_size(const MapVertex *a, const MapVertex *i, const MapVertex *c)
{
    const volatile float ux = a->x - i->x, uy = a->y - i->y, uz = a->z - i->z;
    const volatile float vx = c->x - i->x, vy = c->y - i->y, vz = c->z - i->z;
    const double         x = (double) vz * uy - (double) vy * uz;
    const double         y = (double) vx * uz - (double) vz * ux;
    const double         z = (double) vy * ux - (double) vx * uy;
    const volatile float y32 = (float) y, z32 = (float) z;

    return y * y32 + x * x + z * z32;
}

/* Retail counts the corners the other way round (it turns the file's order at load), so of equal ones
 * its first is our last. */
void GpuLight_Triangles(const MapFace *f, uint8_t (*tri)[3])
{
    uint8_t left[255];
    int     n = f->vertexCount < 255u ? (int) f->vertexCount : 255, i;

    for (i = 0; i < n; i++)
        left[i] = (uint8_t) (n - 1 - i);
    for (; n >= 3; n--, tri++) {
        float most = -1.0f;
        int   best = 0;

        for (i = 0; i < n; i++) {
            const double size = corner_size(f->vertices[left[(i + n - 1) % n]], f->vertices[left[i]],
                                            f->vertices[left[(i + 1) % n]]);

            if (size > (double) most) {
                most = (float) size;
                best = i;
                if (n == 3)               /* the last one: any will do */
                    break;
            }
        }
        (*tri)[0] = left[(best + 1) % n];
        (*tri)[1] = left[best];
        (*tri)[2] = left[(best + n - 1) % n];
        memmove(left + best, left + best + 1, (size_t) (n - best - 1));
    }
}

/* PINNED, 0x486b90: the radius for faces is half as large again and changes with every picture, by -32
 * to 31, or by -128 to 127 when it is over 150. No colour means white. */
void GpuLight_Set(GpuLight *l, const float at[3], float radius, uint32_t level, uint32_t random)
{
    const uint32_t rgb = level >> 8;

    memcpy(l->at, at, sizeof l->at);
    l->radius = radius;
    l->reach = radius * 1.5f;
    l->reach += l->reach <= 150.0f ? (float) (random % 64u) - 32.0f : (float) (random % 256u) - 128.0f;
    l->rgb[0] = rgb == 0u ? 255.0f : (float) (rgb >> 16);
    l->rgb[1] = rgb == 0u ? 255.0f : (float) (rgb >> 8 & 255u);
    l->rgb[2] = rgb == 0u ? 255.0f : (float) (rgb & 255u);
}

void GpuLight_Add(float c[3], const GpuLight *l, float radius, const float at[3])
{
    const float x = at[0] - l->at[0], y = at[1] - l->at[1], z = at[2] - l->at[2];
    const float r2 = radius * radius, d2 = x * x + y * y + z * z;
    int         k;

    if (!(radius > 0.0f) || !(d2 < r2))
        return;
    for (k = 0; k < 3; k++)
        c[k] += l->rgb[k] * (r2 - d2) / r2;
}

/* The square of the distance from a light to a box. */
static float box_distance(const GpuLight *l, const float mins[3], const float maxs[3])
{
    float d2 = 0.0f;
    int   k;

    for (k = 0; k < 3; k++) {
        const float d = l->at[k] < mins[k] ? mins[k] - l->at[k] : l->at[k] > maxs[k] ? l->at[k] - maxs[k]
                                                                                     : 0.0f;

        d2 += d * d;
    }
    return d2;
}

int GpuLight_Reaches(const GpuLight *l, const float mins[3], const float maxs[3])
{
    return l->reach > 0.0f && box_distance(l, mins, maxs) < l->reach * l->reach;
}

unsigned GpuLight_Strongest(const GpuLight *light, unsigned mask, const float mins[3], const float maxs[3], int most)
{
    unsigned left;
    int      n = 0, i;

    for (left = mask; left != 0u; left &= left - 1u)
        n++;
    for (; n > most; n--) {
        float weakest = 0.0f;
        int   which = -1;

        for (i = 0, left = mask; left != 0u; i++, left >>= 1)
            if ((left & 1u) != 0u) {
                /* by the reach without the flicker, or the choice would flicker as well */
                const GpuLight *l = &light[i];
                const float     reach = l->radius * 1.5f;
                const float     power = !(reach > 0.0f) ? -1.0e30f :
                                        (l->rgb[0] + l->rgb[1] + l->rgb[2]) *
                                        (1.0f - box_distance(l, mins, maxs) / (reach * reach));

                if (which < 0 || power < weakest) {
                    weakest = power;
                    which = i;
                }
            }
        mask &= ~(1u << which);
    }
    return mask;
}

/* PINNED, 0x48db90: 175 without colours; each dimmer's colours by its strength. */
void GpuLight_Corner(float out[3], const MapFace *f, int corner, const uint8_t table[256])
{
    int d, k;

    for (k = 0; k < 3; k++)
        out[k] = f->vertexColors != NULL ? (float) table[f->vertexColors[corner * 3 + k]] : 175.0f;
    for (d = 0; f->dimColors != NULL && f->dims != NULL && d < (int) f->dimCount; d++)
        if (f->dims[d].dimmer != NULL)
            for (k = 0; k < 3; k++)
                out[k] += f->dims[d].dimmer->intensity *
                          (float) f->dimColors[(d * (int) f->vertexCount + corner) * 3 + k];
}

void GpuLight_Sprite(float out[3], const MapFace *face, const uint8_t table[256], const float q[3],
                     const float origin[3], int glowing, const GpuLight *light, int lights)
{
    float weight = 0.0f, sum[3] = { 0.0f, 0.0f, 0.0f }, moving[3] = { 0.0f, 0.0f, 0.0f };
    int   i, k, reached = 0;

    for (k = 0; k < 3; k++)
        out[k] = 150.0f;
    for (i = 0; face != NULL && i < (int) face->vertexCount; i++) {
        const MapVertex *v = face->vertices[i];
        const float      x = q[0] - v->x, y = q[1] - v->y, z = q[2] - v->z;
        const float      d2 = x * x + y * y + z * z;
        float            c[3];

        GpuLight_Corner(c, face, i, table);
        if (d2 < 1.0f) {                  /* on the corner itself */
            memcpy(out, c, sizeof c);
            weight = 0.0f;
            break;
        }
        weight += 1.0f / d2;
        for (k = 0; k < 3; k++)
            sum[k] += c[k] / d2;
    }
    if (weight > 0.0f)
        for (k = 0; k < 3; k++)
            out[k] = sum[k] / weight;
    /* PINNED, 0x486b90 and 0x48eae2, measured on the original: the radius that flickers, from the actor's origin,
     * says whether (and so 50 or 150 for one that glows); the plain radius, from the sprite's middle, how much. */
    for (i = 0; i < lights; i++)
        if (GpuLight_Reaches(&light[i], origin, origin)) {
            GpuLight_Add(moving, &light[i], light[i].radius, q);
            reached = 1;
        }
    if (glowing) {
        const float more = reached ? 50.0f : 150.0f;

        for (k = 0; k < 3; k++)
            out[k] += more;
    }
    for (k = 0; k < 3; k++)
        out[k] += moving[k];
}
