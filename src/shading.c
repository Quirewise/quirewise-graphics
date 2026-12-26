/* Gradient ramp interpolation and shading parameterization extracted from
 * the SDK raster paint path. */
#include "quirewise/graphics/graphics.h"

#include <math.h>

uint32_t qgr_abi_version(void) { return QGR_ABI_VERSION; }
const char *qgr_version_string(void) { return QGR_VERSION_STRING; }

int qgr_ramp_color(const QgrGradientStop *stops, size_t count, double t,
                   double rgb[3]) {
    return qgr_ramp_color_inline(stops, count, t, rgb);
}

int qgr_shading_color(const QgrGradientStop *stops, size_t count,
                      int use_ramp, double t,
                      double r0, double g0, double b0,
                      double r1, double g1, double b1,
                      double rgb[3]) {
    return qgr_shading_color_inline(stops, count, use_ramp, t, r0, g0, b0,
                                    r1, g1, b1, rgb);
}

int qgr_axial_parameter(double x0, double y0, double x1, double y1,
                        double px, double py, int extend0, int extend1,
                        double *out_t) {
    return qgr_axial_parameter_inline(x0, y0, x1, y1, px, py, extend0, extend1,
                                      out_t);
}

int qgr_radial_parameter(double cx0, double cy0, double cx1, double cy1,
                         double r0, double r1, double px, double py,
                         int extend0, int extend1, double *out_t) {
    return qgr_radial_parameter_inline(cx0, cy0, cx1, cy1, r0, r1, px, py,
                                       extend0, extend1, out_t);
}

int qgr_gouraud_triangle(const QgrGouraudVertex vertices[3], double px,
                         double py, double rgb[3]) {
    return qgr_gouraud_triangle_inline(vertices, px, py, rgb);
}

typedef struct StrokeRun {
    QgrStrokeEmitFn emit;
    void *user_data;
    QgrStrokePoint *out;
    size_t capacity;
    int direct;
    size_t emitted;
    int stopped;
} StrokeRun;

static void stroke_emit(StrokeRun *run, double x, double y) {
    if (run->direct) {
        if (run->emitted < run->capacity) {
            run->out[run->emitted].x = x;
            run->out[run->emitted].y = y;
            run->out[run->emitted].move = 0;
        }
        run->emitted++;
        return;
    }
    if (run->stopped) return;
    if (run->emit(run->user_data, x, y)) run->emitted++;
    else run->stopped = 1;
}

static void stroke_side_run(const QgrStrokePoint *points, size_t count,
                            int reverse, double radius,
                            double steps_per_rad, StrokeRun *run) {
    const double pi = 3.141592653589793;
    double nx = 0.0, ny = 0.0, prev_len = 0.0;
    int started = 0;
    size_t i;
    for (i = 1; i <= count; i++) {
        QgrStrokePoint a = points[reverse ? count - i : i - 1u];
        double next_x, next_y, len = 0.0;
        if (run->stopped) return;
        if (i == count) {
            if (!started) return;
            next_x = -nx;
            next_y = -ny;
        } else {
            QgrStrokePoint b = points[reverse ? count - i - 1u : i];
            double dx = b.x - a.x, dy = b.y - a.y;
            len = hypot(dx, dy);
            if (!(len > 0.0)) continue;
            next_x = -dy / len;
            next_y = dx / len;
        }
        if (started) {
            double dot = nx * next_x + ny * next_y;
            double cross = nx * next_y - ny * next_x;
            if (dot > -0.99 && cross >= 0.0 &&
                radius * cross <= 0.5 * fmin(len, prev_len) * (1.0 + dot)) {
                double factor = radius / (1.0 + dot);
                stroke_emit(run, a.x + (nx + next_x) * factor,
                            a.y + (ny + next_y) * factor);
                nx = next_x;
                ny = next_y;
                prev_len = len;
                continue;
            }
            stroke_emit(run, a.x + radius * nx, a.y + radius * ny);
            if (cross > 0.0) {
                stroke_emit(run, a.x, a.y);
            } else if (dot < 1.0) {
                double turn = dot <= -1.0 ? pi : acos(dot);
                int n = (int)ceil(turn * steps_per_rad);
                if (n > 1) {
                    double sn = sin(turn / n), cs = cos(turn / n);
                    double rx = nx, ry = ny;
                    int j;
                    for (j = 1; j < n; ++j) {
                        double tmp = rx * cs + ry * sn;
                        ry = ry * cs - rx * sn;
                        rx = tmp;
                        stroke_emit(run, a.x + radius * rx,
                                    a.y + radius * ry);
                    }
                }
            }
        }
        stroke_emit(run, a.x + radius * next_x, a.y + radius * next_y);
        nx = next_x;
        ny = next_y;
        prev_len = len;
        started = 1;
    }
}

size_t qgr_stroke_side(const QgrStrokePoint *points, size_t count,
                       int reverse, double radius, double steps_per_rad,
                       QgrStrokeEmitFn emit, void *user_data) {
    StrokeRun run;
    if (points == NULL || emit == NULL || count < 2u) return 0u;
    run.emit = emit;
    run.user_data = user_data;
    run.out = NULL;
    run.capacity = 0u;
    run.direct = 0;
    run.emitted = 0u;
    run.stopped = 0;
    stroke_side_run(points, count, reverse, radius, steps_per_rad, &run);
    return run.emitted;
}

size_t qgr_stroke_outline(const QgrStrokePoint *points, size_t count,
                          double radius, double steps_per_rad,
                          QgrStrokeEmitFn emit, void *user_data) {
    StrokeRun run;
    if (points == NULL || emit == NULL || count < 2u) return 0u;
    run.emit = emit;
    run.user_data = user_data;
    run.out = NULL;
    run.capacity = 0u;
    run.direct = 0;
    run.emitted = 0u;
    run.stopped = 0;
    stroke_side_run(points, count, 0, radius, steps_per_rad, &run);
    stroke_side_run(points, count, 1, radius, steps_per_rad, &run);
    return run.emitted;
}

size_t qgr_stroke_side_write(const QgrStrokePoint *points, size_t count,
                             int reverse, double radius,
                             double steps_per_rad,
                             QgrStrokePoint *out, size_t capacity) {
    StrokeRun run;
    if (points == NULL || count < 2u) return 0u;
    run.emit = NULL;
    run.user_data = NULL;
    run.out = out;
    run.capacity = out != NULL ? capacity : 0u;
    run.direct = 1;
    run.emitted = 0u;
    run.stopped = 0;
    stroke_side_run(points, count, reverse, radius, steps_per_rad, &run);
    return run.emitted;
}

size_t qgr_stroke_outline_write(const QgrStrokePoint *points, size_t count,
                                double radius, double steps_per_rad,
                                QgrStrokePoint *out, size_t capacity) {
    StrokeRun run;
    if (points == NULL || count < 2u) return 0u;
    run.emit = NULL;
    run.user_data = NULL;
    run.out = out;
    run.capacity = out != NULL ? capacity : 0u;
    run.direct = 1;
    run.emitted = 0u;
    run.stopped = 0;
    stroke_side_run(points, count, 0, radius, steps_per_rad, &run);
    stroke_side_run(points, count, 1, radius, steps_per_rad, &run);
    return run.emitted;
}
