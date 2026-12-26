#include "quirewise/graphics/graphics.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); } } while (0)
static int near(double a, double b) { return fabs(a - b) < 1e-12; }
typedef struct StrokeSink {
    double x[128], y[128];
    size_t accepted, calls, limit;
} StrokeSink;
static int stroke_emit(void *user, double x, double y) {
    StrokeSink *s = (StrokeSink *)user;
    s->calls++;
    if (s->limit != 0u && s->accepted >= s->limit) return 0;
    if (s->accepted < 128u) { s->x[s->accepted] = x; s->y[s->accepted] = y; }
    s->accepted++;
    return 1;
}
int main(void) {
    static const QgrGradientStop ramp[] = {
        {0.0, 0.0, 0.0, 0.0}, {0.25, 1.0, 0.0, 0.0},
        {0.5, 1.0, 0.0, 0.0}, {1.0, 0.0, 0.0, 1.0}
    };
    static const QgrGradientStop extrap[] = {{0.2, 1.0, 0.0, 0.0}, {0.8, 0.0, 0.0, 1.0}};
    static const QgrGradientStop single[] = {{0.3, 0.25, 0.5, 0.75}};
    double rgb[3] = {9, 9, 9}, t = -1.0;
    CHECK(qgr_abi_version() == 1u && !strcmp(qgr_version_string(), "0.1.0"));
    CHECK(qgr_ramp_color(NULL, 4u, 0.5, rgb) == 0 && rgb[0] == 9);
    CHECK(qgr_ramp_color(ramp, 4u, 0.5, NULL) == 0);
    CHECK(qgr_ramp_color(ramp, 0u, 0.5, rgb) == 0 && rgb[0] == 9);
    CHECK(qgr_ramp_color(ramp, 4u, 0.625, rgb) == 1);
    CHECK(near(rgb[0], 0.75) && near(rgb[1], 0.0) && near(rgb[2], 0.25));
    CHECK(qgr_ramp_color(ramp, 4u, 2.0, rgb) == 1 && rgb[2] == 1.0 && rgb[0] == 0.0);
    CHECK(qgr_ramp_color(ramp, 2u, 0.25, rgb) == 1 && rgb[0] == 1.0 && rgb[2] == 0.0); /* duplicate t -> first */
    CHECK(qgr_ramp_color(extrap, 2u, 0.0, rgb) == 1);
    CHECK(near(rgb[0], 1.0 + (0.0 - 1.0) * (-0.2 / 0.6)) && near(rgb[2], 0.0 + (1.0) * (-0.2 / 0.6)));
    CHECK(qgr_ramp_color(single, 1u, 0.99, rgb) == 1 && near(rgb[0], 0.25) && near(rgb[2], 0.75));
    CHECK(qgr_shading_color(NULL, 0u, 0, 0.25, 0.2, 0.4, 0.6, 1.0, 0.8, 0.2, rgb) == 1);
    CHECK(near(rgb[0], 0.4) && near(rgb[1], 0.5) && near(rgb[2], 0.5));
    CHECK(qgr_shading_color(ramp, 4u, 1, 0.625, 9, 9, 9, -9, -9, -9, rgb) == 1);
    CHECK(near(rgb[0], 0.75) && near(rgb[1], 0.0) && near(rgb[2], 0.25));
    rgb[0] = 7.0;
    CHECK(qgr_shading_color(NULL, 0u, 1, 0.5, 1, 1, 1, 2, 2, 2, rgb) == 0 && rgb[0] == 7.0);
    CHECK(qgr_shading_color(NULL, 0u, 0, 0.5, 1, 1, 1, 2, 2, 2, NULL) == 0);

    CHECK(qgr_axial_parameter(10, 20, 30, 40, 20, 30, 0, 0, &t) == 1 && near(t, 0.5));
    CHECK(qgr_axial_parameter(10, 20, 30, 40, 0, 0, 0, 0, &t) == 0);
    CHECK(qgr_axial_parameter(10, 20, 30, 40, 0, 0, 1, 0, &t) == 1 && t == 0.0);
    CHECK(qgr_axial_parameter(10, 20, 30, 40, 31, 41, 0, 0, &t) == 0);
    CHECK(qgr_axial_parameter(10, 20, 30, 40, 31, 41, 0, 1, &t) == 1 && t == 1.0);
    CHECK(qgr_axial_parameter(10, 10, 10, 10, 10, 10, 1, 1, &t) == 0);
    CHECK(qgr_axial_parameter(0, 0, 1, 0, 0, 0, 0, 0, NULL) == 0);

    CHECK(qgr_radial_parameter(0, 0, 0, 0, 0, 10, 5, 0, 0, 0, &t) == 1 && near(t, 0.5));
    CHECK(qgr_radial_parameter(0, 0, 0, 0, 0, 10, 20, 0, 0, 0, &t) == 0);
    CHECK(qgr_radial_parameter(0, 0, 0, 0, 0, 10, 20, 0, 0, 1, &t) == 1 && t == 1.0);
    /* Linear near-zero quadratic coefficient: r1-r0 == distance. */
    CHECK(qgr_radial_parameter(0, 0, 10, 0, 0, 10, 5, 0, 0, 0, &t) == 1 && near(t, 0.25));
    CHECK(qgr_radial_parameter(0, 0, 10, 0, 0, 10, -5, 0, 0, 0, &t) == 0);
    CHECK(qgr_radial_parameter(0, 0, 10, 0, 0, 10, -5, 0, 1, 0, &t) == 1 && t == 0.0);
    CHECK(qgr_radial_parameter(0, 0, 0, 0, 0, 0, 1, 1, 1, 1, &t) == 1 && t == 0.0);
    CHECK(qgr_radial_parameter(0, 0, 0, 0, 0, 10, 5, 0, 0, 0, NULL) == 0);
    {
        QgrGouraudVertex tri[3] = {{0,0, 1,0,0}, {10,0, 0,1,0}, {0,10, 0,0,1}};
        QgrGouraudVertex degenerate[3] = {{0,0,1,0,0}, {5,5,0,1,0}, {10,10,0,0,1}};
        CHECK(qgr_gouraud_triangle(NULL, 1, 1, rgb) == 0);
        CHECK(qgr_gouraud_triangle(tri, 1, 1, NULL) == 0);
        rgb[0] = rgb[1] = rgb[2] = 7.0;
        CHECK(qgr_gouraud_triangle(tri, 2.5, 5.0, rgb) == 1);
        CHECK(near(rgb[0], 0.25) && near(rgb[1], 0.25) && near(rgb[2], 0.5));
        CHECK(qgr_gouraud_triangle(tri, 0.0, 0.0, rgb) == 1); /* boundary */
        CHECK(near(rgb[0], 1.0) && near(rgb[1], 0.0) && near(rgb[2], 0.0));
        rgb[0] = rgb[1] = rgb[2] = 7.0;
        CHECK(qgr_gouraud_triangle(tri, -0.1, 0.0, rgb) == 0 && rgb[0] == 7.0);
        CHECK(qgr_gouraud_triangle(tri, 9.0, 9.0, rgb) == 0 && rgb[2] == 7.0);
        CHECK(qgr_gouraud_triangle(degenerate, 5.0, 5.0, rgb) == 0);
        /* Reverse winding uses the other sign test but same barycentric colour. */
        {
            QgrGouraudVertex rev[3] = {tri[0], tri[2], tri[1]};
            CHECK(qgr_gouraud_triangle(rev, 2.5, 5.0, rgb) == 1);
            CHECK(near(rgb[0], 0.25) && near(rgb[1], 0.25) && near(rgb[2], 0.5));
        }
    }
    {
        QgrStrokePoint line[2] = {{0.0,0.0,1},{10.0,0.0,0}};
        QgrStrokePoint same[2] = {{3.0,4.0,1},{3.0,4.0,0}};
        StrokeSink a = {{0},{0},0u,0u,0u}, b = {{0},{0},0u,0u,0u}, stop = {{0},{0},0u,0u,3u};
        CHECK(qgr_stroke_side(NULL, 2u, 0, 1.0, 1.5, stroke_emit, &a) == 0u);
        CHECK(qgr_stroke_side(line, 2u, 0, 1.0, 1.5, NULL, &a) == 0u);
        CHECK(qgr_stroke_outline(line, 1u, 1.0, 1.5, stroke_emit, &a) == 0u && a.calls == 0u);
        CHECK(qgr_stroke_side(line, 2u, 0, 1.0, 1.5, stroke_emit, &a) == 7u);
        CHECK(a.accepted == 7u && a.y[0] == 1.0 && a.y[1] == 1.0 && a.y[6] == -1.0 && isfinite(a.x[4]));
        CHECK(qgr_stroke_outline(line, 2u, 1.0, 1.5, stroke_emit, &b) == 14u);
        CHECK(b.accepted == 14u && b.y[13] == 1.0 && b.x[13] == 0.0);
        CHECK(qgr_stroke_outline(line, 2u, 1.0, 1.5, stroke_emit, &stop) == 3u);
        CHECK(stop.calls == 4u && stop.y[2] == b.y[2]);
        {
            QgrStrokePoint direct[20];
            CHECK(qgr_stroke_side_write(line, 2u, 0, 1.0, 1.5, NULL, 0u) == 7u);
            memset(direct, 0, sizeof(direct));
            CHECK(qgr_stroke_side_write(line, 2u, 0, 1.0, 1.5, direct, 4u) == 7u);
            CHECK(direct[0].y == 1.0 && direct[3].x == a.x[3] && direct[3].y == a.y[3] && direct[0].move == 0);
            memset(direct, 0, sizeof(direct));
            CHECK(qgr_stroke_outline_write(line, 2u, 1.0, 1.5, direct, 20u) == 14u);
            CHECK(direct[13].x == b.x[13] && direct[13].y == b.y[13] && direct[7].x == b.x[7]);
        }
        a.accepted = a.calls = 0u; a.limit = 0u;
        CHECK(qgr_stroke_side(same, 2u, 0, 1.0, 1.5, stroke_emit, &a) == 0u);
    }
    if (failures) { fprintf(stderr, "graphics_test: %d failures/%d checks\n", failures, checks); return 1; }
    printf("graphics_test: %d checks passed\n", checks);
    return 0;
}
