/* geom.h — small vector helpers of the level tools.
 * Provenance: original. */
#ifndef TNP_TOOL_GEOM_H
#define TNP_TOOL_GEOM_H

#include <math.h>

#define EPS_WORLD 1.0             /* level units; closer than this is "on"   */

static inline double v_dot(const double a[3], const double b[3])
{ return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static inline void v_sub(const double a[3], const double b[3], double r[3])
{ r[0] = a[0] - b[0]; r[1] = a[1] - b[1]; r[2] = a[2] - b[2]; }

static inline void v_cross(const double a[3], const double b[3], double r[3])
{
    double x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2];
    r[2] = a[0] * b[1] - a[1] * b[0];
    r[0] = x;
    r[1] = y;
}

static inline void v_mad(const double a[3], double s, const double b[3], double r[3])
{ r[0] = a[0] + s * b[0]; r[1] = a[1] + s * b[1]; r[2] = a[2] + s * b[2]; }

static inline double v_len(const double a[3]) { return sqrt(v_dot(a, a)); }

/* Scale to unit length; returns the old length, and leaves a zero vector. */
static inline double v_unit(double a[3])
{
    double l = v_len(a);
    if (l > 0.0) { a[0] /= l; a[1] /= l; a[2] /= l; }
    return l;
}

/* x with row_i . x = b_i; 0 when the rows are (nearly) dependent. */
static inline int solve3(const double r0[3], const double r1[3], const double r2[3],
                         const double b[3], double x[3])
{
    double c12[3], c20[3], c01[3], det;
    int    i;
    v_cross(r1, r2, c12);
    v_cross(r2, r0, c20);
    v_cross(r0, r1, c01);
    det = v_dot(r0, c12);
    if (!(fabs(det) > 1e-14 * (v_len(r0) * v_len(r1) * v_len(r2)))) return 0;
    for (i = 0; i < 3; i++) x[i] = (b[0] * c12[i] + b[1] * c20[i] + b[2] * c01[i]) / det;
    return 1;
}

#endif /* TNP_TOOL_GEOM_H */
