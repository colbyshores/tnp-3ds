/*
 * gpu_atlas.c - see gpu_atlas.h.
 *
 * Provenance: original.
 */
#include "gpu_atlas.h"

#include <math.h>
#include <string.h>

#include "../render/world/world.h"
#include "gpu_light.h"
#include "pal.h"

int GpuAtlas_Pack(const Map *map, GpuPlace *place)
{
    uint32_t count[256], i, k = 0u, *order;
    int      page = 0, x = 0, y = 0, shelf = 0, h;

    memset(count, 0, sizeof count);
    order = (uint32_t *) PAL_Mem_Alloc((size_t) (map->faceCount + 1u) * sizeof *order);
    if (order == NULL)
        return -1;
#define FITS(f) ((f)->lightmap != NULL && (f)->lightWidth != 0u && (f)->lightHeight != 0u && (f)->dimCount == 0u && \
                 (f)->lightHeight < 256u && (f)->lightWidth <= GPU_PAGE && (f)->texSys != NULL && \
                 (f)->vertexCount >= 3u && (f)->vertexCount <= WORLD_MAX_FACE_VERTICES)
    for (i = 0; i < map->faceCount; i++) {
        place[i].page = GPU_NOPAGE;
        if (FITS(&map->faces[i]))
            count[map->faces[i].lightHeight]++;
    }
    for (h = 254; h >= 0; h--)            /* where the faces of each height begin, highest first */
        count[h] += count[h + 1];
    for (i = map->faceCount; i-- > 0u;)
        if (FITS(&map->faces[i]))
            order[--count[map->faces[i].lightHeight]] = i;
    for (i = 0; i < map->faceCount; i++)
        if (FITS(&map->faces[i])) {
            const uint32_t n = order[k++];
            const int      fw = map->faces[n].lightWidth, fh = map->faces[n].lightHeight;

            if (x + fw > GPU_PAGE) {
                x = 0;
                y += shelf;
                shelf = 0;
            }
            if (fh > shelf)
                shelf = fh;
            if (y + shelf > GPU_PAGE) {
                page++;
                x = y = 0;
                shelf = fh;
            }
            if (page >= GPU_PAGES)
                break;
            place[n].x = (uint16_t) x;
            place[n].y = (uint16_t) y;
            place[n].page = (uint8_t) page;
            x += fw;
        }
#undef FITS
    PAL_Mem_Free(order);
    return page < GPU_PAGES ? page + 1 : GPU_PAGES;
}

void GpuAtlas_Sample(const MapFace *f, const float at[3], float out[2])
{
    const float *t = f->texSys->uv;
    const float  x = at[0] - f->uv[2], y = at[1] - f->uv[3], z = at[2] - f->f50;
    int          k;

    for (k = 0; k < 2; k++) {
        const float most = (float) ((k ? f->lightHeight : f->lightWidth) - 1u);
        const float s = (x * t[k * 3] + y * t[k * 3 + 1] + z * t[k * 3 + 2]) * (1.0f / 16.0f);

        out[k] = s > 0.0f ? (s < most ? s : most) : 0.0f;
    }
}

void GpuAtlas_Learn(GpuBright *b, const MapFace *f, const uint8_t *samples, const uint8_t table[256])
{
    int i, k;

    for (i = 0; i < (int) f->vertexCount && f->vertexColors != NULL; i++) {
        const uint8_t *c = f->vertexColors + i * 3;
        const float    at[3] = { f->vertices[i]->x, f->vertices[i]->y, f->vertices[i]->z };
        float          s[2];
        int            v;

        GpuAtlas_Sample(f, at, s);
        v = samples[(int) (s[1] + 0.5f) * (int) f->lightWidth + (int) (s[0] + 0.5f)] & 127;
        for (k = 0; k < 3; k++)
            b->sum[v] += table[c[k]] > (uint8_t) GPU_AMBIENT ? table[c[k]] : (uint32_t) GPU_AMBIENT;
        b->count[v]++;
    }
}

/* The mean for each value, and never darker for a brighter one: neighbours that are in the wrong order
 * are taken together until none is (that is the nearest rising curve). Values that no corner has lie on
 * the line between their neighbours. */
void GpuAtlas_Brightness(const GpuBright *b, uint8_t bright[128])
{
    double sum[128], count[128], mean;
    int    from[128], n = 0, i, k;

    for (i = 0; i < 128; i++) {
        if (b->count[i] == 0u)
            continue;
        sum[n] = (double) b->sum[i] / 3.0;
        count[n] = (double) b->count[i];
        from[n++] = i;
        while (n > 1 && sum[n - 2] / count[n - 2] > sum[n - 1] / count[n - 1]) {
            sum[n - 2] += sum[n - 1];
            count[n - 2] += count[n - 1];
            n--;
        }
    }
    for (i = 0, k = -1; i < 128; i++) {
        while (k + 1 < n && from[k + 1] <= i)
            k++;
        if (n == 0)
            mean = 2.0 * (double) i;
        else if (k < 0)
            mean = sum[0] / count[0];
        else
            mean = sum[k] / count[k];
        if (n > 0 && k >= 0 && k + 1 < n && from[k + 1] > from[k])
            mean += (sum[k + 1] / count[k + 1] - mean) * (double) (i - from[k]) / (double) (from[k + 1] - from[k]);
        bright[i] = (uint8_t) (mean < 255.0 ? mean + 0.5 : 255.0);
    }
}

float GpuAtlas_Hue(const uint8_t *rgb, const uint8_t table[256], float hue[3])
{
    float most = GPU_AMBIENT, sum = 0.0f;
    int   k;

    for (k = 0; k < 3; k++) {
        hue[k] = (float) table[rgb[k]] > GPU_AMBIENT ? (float) table[rgb[k]] : GPU_AMBIENT;
        most = hue[k] > most ? hue[k] : most;
        sum += hue[k];
    }
    for (k = 0; k < 3; k++)
        hue[k] /= most;
    return sum / (3.0f * most);
}

/* How much of a sample at (x, y) belongs to each corner of a triangle, in `w`; the smallest of them, which
 * is under 0 outside. */
static float weights(const float (*at)[2], const uint8_t tri[3], float x, float y, float w[3])
{
    const float *a = at[tri[0]], *b = at[tri[1]], *c = at[tri[2]];
    const float  area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]);

    if (fabsf(area) < 1.0e-4f)
        return -1.0e9f;
    w[1] = ((x - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (y - a[1])) / area;
    w[2] = ((b[0] - a[0]) * (y - a[1]) - (x - a[0]) * (b[1] - a[1])) / area;
    w[0] = 1.0f - w[1] - w[2];
    return w[0] < w[1] ? (w[0] < w[2] ? w[0] : w[2]) : w[1] < w[2] ? w[1] : w[2];
}

void GpuAtlas_Shape(const MapFace *f, const uint8_t *samples, const uint8_t bright[128],
                    const uint8_t table[256], const uint8_t (*tri)[3], float factor, uint8_t *out)
{
    const int corners = (int) f->vertexCount, width = (int) f->lightWidth;
    float     at[255][2], share[255], hue[3], least = 1.0f, most = 0.0f;
    int       i, x, y, k;

    for (i = 0; i < corners; i++) {
        const float p[3] = { f->vertices[i]->x, f->vertices[i]->y, f->vertices[i]->z };

        GpuAtlas_Sample(f, p, at[i]);
        share[i] = f->vertexColors != NULL ? GpuAtlas_Hue(f->vertexColors + i * 3, table, hue) : 1.0f;
        least = share[i] < least ? share[i] : least;
        most = share[i] > most ? share[i] : most;
    }
    for (y = 0; y < (int) f->lightHeight; y++)
        for (x = 0; x < width; x++) {
            const float light = factor * (float) bright[samples[y * width + x] & 127u];
            float       here = most, inside = -1.0e9f;

            for (i = 0; most - least > 0.01f && i < corners - 2; i++) {
                float w[3], in = weights((const float (*)[2]) at, tri[i], (float) x, (float) y, w), sum = 0.0f;

                if (in <= inside)
                    continue;
                inside = in;              /* the triangle it is in, or the nearest: there at its edge */
                here = 0.0f;
                for (k = 0; k < 3; k++) {
                    const float part = w[k] > 0.0f ? w[k] : 0.0f;

                    here += part * share[tri[i][k]];
                    sum += part;
                }
                here /= sum;
                if (in >= 0.0f)
                    break;
            }
            out[y * width + x] = light < 255.0f * here ? (uint8_t) (light / here + 0.5f) : 255u;
        }
}
