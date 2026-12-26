/*
 * Quirewise Graphics - first extraction slice: gradient ramps and shading
 * parameterization. Pure C11 + libm, no display list, allocator or PDF types.
 *
 * The inherited raster paint functions evaluate axial/radial shading by
 * computing a normalized t per sample and interpolating a gradient ramp.
 * These functions extract only that device-independent math. Painting,
 * clip masks, transforms, colour alpha and destination blending remain with
 * Raster/SDK. Experimental 0.1 / ABI 1.
 */
#ifndef QUIREWISE_GRAPHICS_GRAPHICS_H
#define QUIREWISE_GRAPHICS_GRAPHICS_H

#include <stddef.h>
#include <stdint.h>
#include <math.h>

#if defined(_WIN32) && defined(QUIREWISE_GRAPHICS_SHARED)
#if defined(QUIREWISE_GRAPHICS_EXPORTS)
#define QGR_API __declspec(dllexport)
#else
#define QGR_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) && defined(QUIREWISE_GRAPHICS_SHARED)
#define QGR_API __attribute__((visibility("default")))
#else
#define QGR_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define QGR_VERSION_STRING "0.1.0"
#define QGR_ABI_VERSION 1u

typedef struct QgrGradientStop {
    double t;
    double r, g, b;
} QgrGradientStop;

static inline int qgr_ramp_color_inline(const QgrGradientStop *stops,
                                        size_t count, double t,
                                        double rgb[3]) {
    size_t index = 0u;
    if (stops == NULL || rgb == NULL || count == 0u) return 0;
    while (index + 1u < count) {
        const QgrGradientStop *a = &stops[index];
        const QgrGradientStop *b = &stops[index + 1u];
        if (t <= b->t) {
            double span = b->t - a->t;
            double k = span > 0.0 ? (t - a->t) / span : 0.0;
            rgb[0] = a->r + (b->r - a->r) * k;
            rgb[1] = a->g + (b->g - a->g) * k;
            rgb[2] = a->b + (b->b - a->b) * k;
            return 1;
        }
        index++;
    }
    rgb[0] = stops[count - 1u].r;
    rgb[1] = stops[count - 1u].g;
    rgb[2] = stops[count - 1u].b;
    return 1;
}

static inline int qgr_shading_color_inline(const QgrGradientStop *stops,
                                           size_t count, int use_ramp,
                                           double t, double r0, double g0,
                                           double b0, double r1, double g1,
                                           double b1, double rgb[3]) {
    if (rgb == NULL) return 0;
    if (use_ramp) return qgr_ramp_color_inline(stops, count, t, rgb);
    rgb[0] = r0 + (r1 - r0) * t;
    rgb[1] = g0 + (g1 - g0) * t;
    rgb[2] = b0 + (b1 - b0) * t;
    return 1;
}

static inline int qgr_shade_extend_inline(double *t, int extend0, int extend1) {
    if (*t < 0.0) {
        if (!extend0) return 0;
        *t = 0.0;
    }
    if (*t > 1.0) {
        if (!extend1) return 0;
        *t = 1.0;
    }
    return 1;
}
static inline int qgr_axial_parameter_inline(double x0, double y0, double x1,
                                             double y1, double px, double py,
                                             int extend0, int extend1,
                                             double *out_t) {
    double dx = x1 - x0, dy = y1 - y0;
    double len2 = dx * dx + dy * dy;
    double t;
    if (out_t == NULL || len2 <= 0.0) return 0;
    t = ((px - x0) * dx + (py - y0) * dy) / len2;
    if (!qgr_shade_extend_inline(&t, extend0, extend1)) return 0;
    *out_t = t;
    return 1;
}
static inline int qgr_radial_parameter_inline(double cx0, double cy0,
                                              double cx1, double cy1,
                                              double r0, double r1,
                                              double px, double py,
                                              int extend0, int extend1,
                                              double *out_t) {
    double dx = cx1 - cx0, dy = cy1 - cy0;
    double sx = px - cx0, sy = py - cy0;
    double a = dx * dx + dy * dy - (r1 - r0) * (r1 - r0);
    double b = -2.0 * (sx * dx + sy * dy + r0 * (r1 - r0));
    double c = sx * sx + sy * sy - r0 * r0;
    double t;
    if (out_t == NULL) return 0;
    if (fabs(a) < 1e-9) {
        t = fabs(b) > 1e-9 ? -c / b : -1.0;
    } else {
        double disc = b * b - 4.0 * a * c;
        double sqrt_disc;
        if (disc < 0.0) return 0;
        sqrt_disc = sqrt(disc);
        t = (-b - sqrt_disc) / (2.0 * a);
        if (t < 0.0 || t > 1.0) {
            double t2 = (-b + sqrt_disc) / (2.0 * a);
            if (t2 >= 0.0 && t2 <= 1.0) t = t2;
        }
    }
    if (!qgr_shade_extend_inline(&t, extend0, extend1)) return 0;
    *out_t = t;
    return 1;
}

QGR_API uint32_t qgr_abi_version(void);
QGR_API const char *qgr_version_string(void);

/*
 * Interpolates a ramp from `count` caller-owned stops.
 * `count==0` or NULL stops/rgb returns 0 without writing. For count>=1:
 * scan consecutive pairs (a=stop[i], b=stop[i+1]); first pair with t<=b.t
 * yields k=(span>0)?(t-a.t)/span:0 and rgb=a+(b-a)*k. If no pair matches,
 * rgb is the last stop's colour. This inherited rule extrapolates below the
 * first pair and clamps above the last stop; duplicate stop positions use
 * the first colour. Returns 1 after writing. No allocation/retained pointer.
 */
QGR_API int qgr_ramp_color(const QgrGradientStop *stops, size_t count,
                           double t, double rgb[3]);
/*
 * Chooses a shading colour at normalized t. use_ramp nonzero delegates to
 * qgr_ramp_color (including its NULL/empty failure behavior). use_ramp zero
 * interpolates the two endpoint colours a->b linearly component-wise and
 * returns 1. NULL rgb returns 0. No clamp of t is applied here; shading
 * parameter/extend handling stays with the caller.
 */
QGR_API int qgr_shading_color(const QgrGradientStop *stops, size_t count,
                              int use_ramp, double t,
                              double r0, double g0, double b0,
                              double r1, double g1, double b1,
                              double rgb[3]);

/*
 * Normalized axial parameter at sample (px,py): t = ((p-p0) dot (p1-p0)) /
 * |p1-p0|^2. For t<0, extend0 decides clamp-to-0 vs skip; for t>1, extend1
 * decides clamp-to-1 vs skip. Returns 1 with *out_t set when the sample is
 * visible, 0 when outside without extension or for a zero-length axis/null
 * output. No clamping happens when inside [0,1]. t may be NaN for non-finite
 * input, matching plain inherited comparisons (not a validated-domain API).
 */
QGR_API int qgr_axial_parameter(double x0, double y0, double x1, double y1,
                                double px, double py, int extend0,
                                int extend1, double *out_t);

/*
 * Normalized radial shading parameter between circles (c0,r0) and (c1,r1)
 * at sample (px,py). Solves the inherited quadratic
 * |p-c0+t*d| = r0+t*(r1-r0), choosing the lower root unless it is outside
 * [0,1] and the upper root is inside. Near-zero quadratic coefficient
 * (|a|<1e-9) uses linear -c/b when |b|>1e-9, otherwise t=-1. Negative
 * discriminant skips. Outside [0,1], extend0/extend1 clamp or skip exactly
 * like the axial route. Returns 1 with *out_t when visible, 0 for skip or
 * NULL output. Coincident/zero-radius singular circles follow these same
 * guarded floating-point rules. Device transforms/radii scaling are caller
 * responsibilities. No allocation/global/retained state.
 */
QGR_API int qgr_radial_parameter(double cx0, double cy0, double cx1,
                                 double cy1, double r0, double r1,
                                 double px, double py, int extend0,
                                 int extend1, double *out_t);

/* ---- Gouraud mesh triangle interpolation -------------------------------- */
typedef struct QgrGouraudVertex {
    double x, y;
    double r, g, b;
} QgrGouraudVertex;
static inline int qgr_gouraud_triangle_inline(
    const QgrGouraudVertex vertices[3], double px, double py, double rgb[3]) {
    const QgrGouraudVertex *p = vertices;
    double area, w0, w1, w2;
    if (vertices == NULL || rgb == NULL) return 0;
    area = (p[1].x - p[0].x) * (p[2].y - p[0].y) -
           (p[2].x - p[0].x) * (p[1].y - p[0].y);
    if (fabs(area) < 1e-9) return 0;
    w0 = (p[1].x - px) * (p[2].y - py) -
         (p[2].x - px) * (p[1].y - py);
    w1 = (p[2].x - px) * (p[0].y - py) -
         (p[0].x - px) * (p[2].y - py);
    w2 = (p[0].x - px) * (p[1].y - py) -
         (p[1].x - px) * (p[0].y - py);
    if (area > 0.0) {
        if (w0 < 0.0 || w1 < 0.0 || w2 < 0.0) return 0;
    } else {
        if (w0 > 0.0 || w1 > 0.0 || w2 > 0.0) return 0;
    }
    w0 /= area;
    w1 /= area;
    w2 /= area;
    rgb[0] = w0 * p[0].r + w1 * p[1].r + w2 * p[2].r;
    rgb[1] = w0 * p[0].g + w1 * p[1].g + w2 * p[2].g;
    rgb[2] = w0 * p[0].b + w1 * p[1].b + w2 * p[2].b;
    return 1;
}
/*
 * Evaluates one Gouraud triangle at device sample (px,py). The signed area
 * is (v1-v0)x(v2-v0); degenerate triangles with |area|<1e-9 return 0. Three
 * barycentric cross-product weights are divided by area; samples outside
 * the triangle (negative weights for positive area, positive weights for
 * negative area) return 0. On inclusion writes each colour channel as the
 * matching weighted vertex sum and returns 1. Vertices/rgb NULL return 0;
 * on skip rgb is untouched. Plain inherited IEEE arithmetic, no allocation/
 * global/state; rasterization loops, clipping and blending are caller/SDK.
 */
QGR_API int qgr_gouraud_triangle(const QgrGouraudVertex vertices[3],
                                 double px, double py, double rgb[3]);

/* ---- Stroke outline tracing ---------------------------------------------- */
typedef struct QgrStrokePoint {
    double x, y;
    int move; /* nonzero starts a new subpath (caller splits subpaths) */
} QgrStrokePoint;
typedef int (*QgrStrokeEmitFn)(void *user_data, double x, double y);
/*
 * Traces one side of a coordinate-space subpath: forward (reverse=0) or the
 * reverse side. Normals and outside rounded joins follow the inherited
 * raster stroker; radius is added directly in point coordinate space and
 * steps_per_rad controls circular join tessellation. Emits each outline
 * vertex through emit (nonzero continues, zero stops immediately); returns
 * the number of successful emissions. NULL callback/points or count<2 emits
 * nothing. No allocation, normalization or filling is performed; zero-width
 * hairline choice, device transforms, path storage and scan-fill remain
 * caller/SDK work.
 */
QGR_API size_t qgr_stroke_side(const QgrStrokePoint *points, size_t count,
                               int reverse, double radius,
                               double steps_per_rad, QgrStrokeEmitFn emit,
                               void *user_data);
/*
 * Emits the complete closed outline for one subpath: forward side followed
 * by reverse side into the same emitter. Stops if the first side cancels.
 * Returns total successful emissions.
 */
QGR_API size_t qgr_stroke_outline(const QgrStrokePoint *points, size_t count,
                                  double radius, double steps_per_rad,
                                  QgrStrokeEmitFn emit, void *user_data);
/*
 * Callback-free variants write up to `capacity` outline vertices into the
 * caller-owned `out` array and return the total vertex count the complete
 * side/outline would emit (like bounded string formatting). If the total is
 * larger than capacity only the leading prefix is stored; NULL out with
 * capacity0 is a sizing query. Written points carry move=0. NULL points or
 * count<2 returns0. No allocation, no callback, no cancellation polling.
 */
QGR_API size_t qgr_stroke_side_write(const QgrStrokePoint *points, size_t count,
                                     int reverse, double radius,
                                     double steps_per_rad,
                                     QgrStrokePoint *out, size_t capacity);
QGR_API size_t qgr_stroke_outline_write(const QgrStrokePoint *points,
                                        size_t count, double radius,
                                        double steps_per_rad,
                                        QgrStrokePoint *out, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif /* QUIREWISE_GRAPHICS_GRAPHICS_H */
