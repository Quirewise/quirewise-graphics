/*
 * Device-independent display list and shared image resource tests.
 *
 * The test acts as both a non-PDF producer and a simple consumer/inspector:
 * resolved paint state and matrices, path/clip commands, deep-copied image
 * resources, explicit sharing across 100 draws, immutability after finish,
 * validation, state-stack limits and balanced save/restore.
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "quirewise/graphics/display_list.h"

static int checks;
static int failures;

#define CHECK(condition, message)                                           \
    do {                                                                    \
        ++checks;                                                           \
        if (!(condition)) {                                                 \
            ++failures;                                                     \
            fprintf(stderr, "display_list_test: %s\n", message);           \
        }                                                                   \
    } while (0)

static int same_matrix(const QgrMatrix *m, double a, double b, double c,
                       double d, double e, double f) {
    return m->a == a && m->b == b && m->c == c && m->d == d && m->e == e &&
           m->f == f;
}

static void test_shared_image_resources_and_ownership(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrImageResource desc;
    uint32_t first = UINT32_MAX, second = UINT32_MAX, bad = UINT32_MAX;
    uint8_t payload[16];
    uint8_t mask[4] = {1u, 2u, 3u, 4u};
    QgrMatrix matrix = {2.0, 0.0, 0.0, 3.0, 4.0, 5.0};
    double decode[6] = {1.0, 0.0, 0.5, 0.5, 0.0, 1.0};
    size_t i;

    CHECK(list != NULL, "display list creates");
    if (list == NULL) return;
    for (i = 0u; i < sizeof(payload); ++i) payload[i] = (uint8_t)(i + 7u);
    memset(&desc, 0, sizeof(desc));
    desc.data = payload;
    desc.size = sizeof(payload);
    desc.media_type = "image/x-test-rgba";
    desc.width = 2u;
    desc.height = 2u;
    desc.bits_per_component = 8;
    desc.color_components = 4;
    desc.mask = mask;
    desc.mask_size = sizeof(mask);
    desc.mask_width = 2u;
    desc.mask_height = 2u;
    desc.has_decode = 1;
    memcpy(desc.decode, decode, sizeof(decode));

    CHECK(qgr_display_list_add_image(list, &desc, &first) == QGR_STATUS_OK &&
              first == 0u,
          "first image resource is indexed zero");
    CHECK(qgr_display_list_add_image(list, &desc, &second) == QGR_STATUS_OK &&
              second == 1u,
          "identical descriptors are explicit separate resources");
    CHECK(qgr_display_list_add_image(list, &desc, &bad) == QGR_STATUS_OK &&
              bad == 2u,
          "explicit duplicate may be added for a different identity");
    CHECK(qgr_display_list_image_count(list) == 3u,
          "image resource count includes all explicit additions");

    payload[0] = 0xEEu;
    mask[0] = 0xFFu;
    desc.media_type = "changed";
    CHECK(qgr_display_list_image_at(list, 0u) != NULL &&
              qgr_display_list_image_at(list, 0u)->data[0] == 7u &&
              qgr_display_list_image_at(list, 0u)->mask[0] == 1u &&
              strcmp(qgr_display_list_image_at(list, 0u)->media_type,
                     "image/x-test-rgba") == 0,
          "image add deep-copies payload, mask and media type");
    CHECK(qgr_display_list_image_at(list, 0u)->has_decode == 1 &&
              qgr_display_list_image_at(list, 0u)->decode[2] == 0.5,
          "decode hint is retained");
    CHECK(qgr_display_list_image_at(list, 0u)->data !=
              qgr_display_list_image_at(list, 1u)->data,
          "separate resource descriptors own separate copies");

    CHECK(qgr_display_list_set_transform(list, &matrix) == QGR_STATUS_OK &&
              qgr_display_list_set_fill_alpha(list, 0.5) == QGR_STATUS_OK &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_SCREEN) ==
                  QGR_STATUS_OK,
          "image draw state sets");
    for (i = 0u; i < 100u; ++i) {
        CHECK(qgr_display_list_draw_image(list, first, 0.0, 0.0, 2.0, 2.0) ==
                  QGR_STATUS_OK,
              "image draw appends");
    }
    CHECK(qgr_display_list_command_count(list) == 100u,
          "100 draws produce 100 commands");
    for (i = 0u; i < qgr_display_list_command_count(list); ++i) {
        const QgrDisplayCommand *command =
            qgr_display_list_command_at(list, i);
        CHECK(command != NULL && command->kind == QGR_COMMAND_DRAW_IMAGE &&
                  command->data.image.image_index == first &&
                  command->data.image.alpha == 0.5 &&
                  command->data.image.blend_mode == QGR_BLEND_SCREEN &&
                  command->data.image.width == 2.0 &&
                  same_matrix(&command->matrix, 2.0, 0.0, 0.0, 3.0, 4.0, 5.0),
              "every command references the shared resource and resolved state");
    }
    CHECK(qgr_display_list_image_count(list) == 3u,
          "drawing never creates or coalesces resources");
    CHECK(qgr_display_list_finish(list) == QGR_STATUS_OK &&
              qgr_display_list_is_finished(list),
          "shared-resource list finishes");
    qgr_display_list_destroy(list);
    qgr_display_list_destroy(NULL);
}

static void test_resolved_paints_geometry_and_clip(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrMatrix page = {1.0, 0.0, 0.0, 1.0, 10.0, 20.0};
    QgrMatrix local = {0.0, 1.0, -1.0, 0.0, 3.0, 4.0};
    QgrMatrix stroke_matrix = {2.5, 0.25, -0.5, 1.25, 6.0, -7.0};
    const QgrDisplayCommand *c;
    size_t i;

    CHECK(list != NULL, "resolved command list creates");
    if (list == NULL) return;
    CHECK(qgr_display_list_set_fill_color(list, 1.2, -0.2, 0.5) ==
              QGR_STATUS_OK &&
              qgr_display_list_set_fill_alpha(list, 0.5) == QGR_STATUS_OK &&
              qgr_display_list_set_stroke_color(list, 0.2, 0.4, 0.6) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_line_width(list, 3.0) == QGR_STATUS_OK &&
              qgr_display_list_set_stroke_alpha(list, 0.75) == QGR_STATUS_OK &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_MULTIPLY) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_transform(list, &page) == QGR_STATUS_OK,
          "initial paint state sets");
    CHECK(qgr_display_list_save_state(list) == QGR_STATUS_OK,
          "state save succeeds");
    CHECK(qgr_display_list_set_fill_color(list, 0.1, 0.2, 0.3) ==
              QGR_STATUS_OK &&
              qgr_display_list_set_fill_alpha(list, 0.25) == QGR_STATUS_OK &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_COLOR) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_transform(list, &local) == QGR_STATUS_OK &&
              qgr_display_list_rect(list, 1.0, 2.0, 3.0, 4.0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_fill(list, QGR_FILL_RULE_EVEN_ODD) ==
                  QGR_STATUS_OK,
          "saved state change and even-odd rectangle fill append");
    CHECK(qgr_display_list_restore_state(list) == QGR_STATUS_OK &&
              qgr_display_list_move_to(list, 0.0, 0.0) == QGR_STATUS_OK &&
              qgr_display_list_line_to(list, 10.0, 0.0) == QGR_STATUS_OK &&
              qgr_display_list_curve_to(list, 12.0, 1.0, 14.0, 2.0, 15.0,
                                        3.0) == QGR_STATUS_OK &&
              qgr_display_list_close_path(list) == QGR_STATUS_OK &&
              qgr_display_list_fill(list, QGR_FILL_RULE_NONZERO) ==
                  QGR_STATUS_OK &&
              qgr_display_list_clip(list, QGR_FILL_RULE_EVEN_ODD) ==
                  QGR_STATUS_OK &&
              qgr_display_list_end_path(list) == QGR_STATUS_OK,
          "restored path, fill, clip and end-path append");
    CHECK(qgr_display_list_set_transform(list, &stroke_matrix) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_LUMINOSITY) ==
                  QGR_STATUS_OK &&
              qgr_display_list_stroke(list) == QGR_STATUS_OK,
          "stroke appends under separate matrix");
    CHECK(qgr_display_list_command_count(list) == 12u,
          "resolved list includes twelve commands with scope markers");
    CHECK(qgr_display_list_finish(list) == QGR_STATUS_OK,
          "resolved list finishes");

    for (i = 0u; i < qgr_display_list_command_count(list); ++i) {
        c = qgr_display_list_command_at(list, i);
        CHECK(c != NULL && c->size == sizeof(QgrDisplayCommand),
              "every command has the fixed version-1 record size");
    }
    c = qgr_display_list_command_at(list, 0u);
    CHECK(c != NULL && c->kind == QGR_COMMAND_SAVE &&
              same_matrix(&c->matrix, 1.0, 0.0, 0.0, 1.0, 10.0, 20.0),
          "save emits a scope marker with current matrix");
    c = qgr_display_list_command_at(list, 1u);
    CHECK(c != NULL && c->kind == QGR_COMMAND_RECT &&
              c->data.rect.x == 1.0 && c->data.rect.width == 3.0 &&
              same_matrix(&c->matrix, 0.0, 1.0, -1.0, 0.0, 3.0, 4.0),
          "rectangle snapshots local transform");
    c = qgr_display_list_command_at(list, 2u);
    CHECK(c != NULL && c->kind == QGR_COMMAND_FILL &&
              c->data.fill.rule == QGR_FILL_RULE_EVEN_ODD &&
              c->data.fill.r == 0.1 && c->data.fill.g == 0.2 &&
              c->data.fill.b == 0.3 && c->data.fill.alpha == 0.25 &&
              c->data.fill.blend_mode == QGR_BLEND_COLOR,
          "fill snapshots color, alpha, blend mode and rule");
    c = qgr_display_list_command_at(list, 3u);
    CHECK(c != NULL && c->kind == QGR_COMMAND_RESTORE &&
              same_matrix(&c->matrix, 1.0, 0.0, 0.0, 1.0, 10.0, 20.0),
          "restore emits a scope marker with restored matrix");
    c = qgr_display_list_command_at(list, 4u);
    CHECK(c != NULL && c->kind == QGR_COMMAND_MOVE_TO &&
              c->data.point.x == 0.0 && c->data.point.y == 0.0 &&
              same_matrix(&c->matrix, 1.0, 0.0, 0.0, 1.0, 10.0, 20.0),
          "restore reinstates page transform");
    c = qgr_display_list_command_at(list, 8u);
    CHECK(c != NULL && c->kind == QGR_COMMAND_FILL &&
              c->data.fill.rule == QGR_FILL_RULE_NONZERO &&
              c->data.fill.r == 1.0 && c->data.fill.g == 0.0 &&
              c->data.fill.b == 0.5 && c->data.fill.alpha == 0.5 &&
              c->data.fill.blend_mode == QGR_BLEND_MULTIPLY,
          "restore reinstates clamped fill paint");
    c = qgr_display_list_command_at(list, 9u);
    CHECK(c != NULL && c->kind == QGR_COMMAND_CLIP &&
              c->data.clip.rule == QGR_FILL_RULE_EVEN_ODD,
          "clip snapshot carries rule and inherited matrix");
    c = qgr_display_list_command_at(list, 10u);
    CHECK(c != NULL && c->kind == QGR_COMMAND_END_PATH,
          "end-path command preserves order");
    c = qgr_display_list_command_at(list, 11u);
    CHECK(c != NULL && c->kind == QGR_COMMAND_STROKE &&
              c->data.stroke.width == 3.0 && c->data.stroke.r == 0.2 &&
              c->data.stroke.g == 0.4 && c->data.stroke.b == 0.6 &&
              c->data.stroke.alpha == 0.75 &&
              c->data.stroke.blend_mode == QGR_BLEND_LUMINOSITY &&
              same_matrix(&c->matrix, 2.5, 0.25, -0.5, 1.25, 6.0, -7.0),
          "stroke snapshots width, color, alpha and matrix");
    CHECK(qgr_display_list_command_at(list, 12u) == NULL &&
              qgr_display_list_image_at(list, 0u) == NULL,
          "out-of-range read access returns NULL");
    qgr_display_list_destroy(list);
}

static void test_borrowed_image_resources_and_lifetime(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrImageResource resource;
    QgrImageResource invalid;
    char media_type[] = "borrowed/raw";
    uint8_t payload[4] = {9u, 8u, 7u, 6u};
    uint8_t mask[2] = {3u, 5u};
    const QgrImageResource *view;
    uint32_t index = UINT32_MAX;

    CHECK(list != NULL, "borrowed-resource list creates");
    if (list == NULL) return;
    memset(&resource, 0, sizeof(resource));
    resource.data = payload;
    resource.size = sizeof(payload);
    resource.media_type = media_type;
    resource.width = 2u;
    resource.height = 1u;
    resource.bits_per_component = 8;
    resource.color_components = 4;
    resource.mask = mask;
    resource.mask_size = sizeof(mask);
    resource.mask_width = 2u;
    resource.mask_height = 1u;
    resource.has_decode = 3;
    resource.decode[0] = 0.25;
    resource.decode[5] = 0.75;
    invalid = resource;
    invalid.data = NULL;
    CHECK(qgr_display_list_add_image_borrowed(list, &invalid, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "borrowed variant validates incomplete descriptors");
    CHECK(qgr_display_list_add_image_borrowed(list, &resource, &index) ==
              QGR_STATUS_OK && index == 0u,
          "borrowed resource receives explicit index");
    view = qgr_display_list_image_at(list, 0u);
    CHECK(view != NULL && view->data == payload && view->mask == mask &&
              view->media_type == media_type,
          "borrowed variant stores source pointers without copying");
    CHECK(view->has_decode == 1 && view->decode[0] == 0.25 &&
              view->decode[5] == 0.75,
          "borrowed view copies decode values and normalizes the flag");
    CHECK(qgr_display_list_draw_image(list, 0u, 0.0, 0.0, 2.0, 1.0) ==
              QGR_STATUS_OK &&
              qgr_display_list_finish(list) == QGR_STATUS_OK,
          "borrowed resource can back draws and freeze");
    qgr_display_list_destroy(list);
    /* Stack storage remains caller-owned after list destroy. */
    payload[0] = 0xAAu;
    mask[0] = 0xBBu;
    CHECK(payload[0] == 0xAAu && mask[0] == 0xBBu,
          "destroy does not free borrowed storage");
}

static void test_gradient_resources_and_draw(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrGradientStop stops[2] = {{0.0, 0.9, 0.1, 0.2},
                                {1.0, 0.2, 0.3, 0.8}};
    QgrGradientResource axial;
    QgrGradientResource radial;
    QgrGradientResource invalid;
    QgrMatrix first = {1.0, 0.0, 0.0, 1.0, 20.0, 30.0};
    QgrMatrix second = {2.0, 0.0, 0.0, 3.0, 4.0, 5.0};
    uint32_t axial_index = UINT32_MAX, radial_index = UINT32_MAX;
    const QgrDisplayCommand *command;
    const QgrGradientResource *view;

    CHECK(list != NULL, "gradient list creates");
    if (list == NULL) return;
    memset(&axial, 0, sizeof(axial));
    axial.kind = QGR_GRADIENT_AXIAL;
    axial.x0 = 0.0; axial.y0 = 0.0; axial.x1 = 100.0; axial.y1 = 20.0;
    axial.r0 = 3.0; axial.r1 = 4.0;
    axial.c0[0] = 1.2; axial.c0[1] = -0.2; axial.c0[2] = 0.5;
    axial.c1[0] = 0.1; axial.c1[1] = 0.2; axial.c1[2] = 0.3;
    axial.exponent = 1.0;
    axial.extend0 = 2; axial.extend1 = 1;
    axial.stops = stops; axial.stop_count = 2u;
    memset(&radial, 0, sizeof(radial));
    radial.kind = QGR_GRADIENT_RADIAL;
    radial.x0 = 10.0; radial.y0 = 20.0; radial.x1 = 30.0; radial.y1 = 40.0;
    radial.r0 = 5.0; radial.r1 = 15.0;
    radial.c0[0] = 1.0; radial.c0[1] = 1.0;
    radial.c1[2] = 1.0;
    radial.exponent = 2.0;
    CHECK(qgr_display_list_add_gradient(list, &axial, &axial_index) ==
              QGR_STATUS_OK && axial_index == 0u &&
              qgr_display_list_gradient_count(list) == 1u,
          "axial gradient resource is deep-copied and indexed");
    view = qgr_display_list_gradient_at(list, axial_index);
    CHECK(view != NULL && view->stops != stops &&
              view->stop_count == 2u && view->x1 == 100.0 &&
              view->c0[0] == 1.0 && view->c0[1] == 0.0 &&
              view->extend0 == 1 && view->r0 == 0.0 && view->r1 == 0.0,
          "gradient validates/copies stops, clamps colours and normalizes flags");
    stops[0].r = 0.0;
    CHECK(view->stops[0].r == 0.9,
          "gradient stops are independent of caller storage");
    CHECK(qgr_display_list_add_gradient(list, &radial, &radial_index) ==
              QGR_STATUS_OK && radial_index == 1u &&
              qgr_display_list_gradient_count(list) == 2u,
          "radial gradient resource is indexed");
    view = qgr_display_list_gradient_at(list, radial_index);
    CHECK(view != NULL && view->kind == QGR_GRADIENT_RADIAL &&
              view->r0 == 5.0 && view->r1 == 15.0 &&
              view->stops == NULL && view->stop_count == 0u,
          "radial radii and endpoint fallback are retained");
    invalid = axial;
    invalid.kind = 99;
    CHECK(qgr_display_list_add_gradient(list, &invalid, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "unknown gradient kind is rejected");
    invalid = axial;
    invalid.stops = NULL;
    CHECK(qgr_display_list_add_gradient(list, &invalid, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "missing gradient stops are rejected");
    invalid = axial;
    invalid.x1 = INFINITY;
    CHECK(qgr_display_list_add_gradient(list, &invalid, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "non-finite gradient coordinate is rejected");
    invalid = axial;
    invalid.stops = &stops[0];
    invalid.stops = &(QgrGradientStop){0.0, NAN, 0.0, 0.0};
    invalid.stop_count = 1u;
    CHECK(qgr_display_list_add_gradient(list, &invalid, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_gradient_count(list) == 2u,
          "non-finite gradient stop is rejected without append");
    CHECK(qgr_display_list_set_transform(list, &first) == QGR_STATUS_OK &&
              qgr_display_list_set_fill_alpha(list, 0.4) == QGR_STATUS_OK &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_SCREEN) ==
                  QGR_STATUS_OK &&
              qgr_display_list_draw_gradient(list, axial_index) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_transform(list, &second) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_fill_alpha(list, 0.7) == QGR_STATUS_OK &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_DIFFERENCE) ==
                  QGR_STATUS_OK &&
              qgr_display_list_draw_gradient(list, radial_index) ==
                  QGR_STATUS_OK,
          "gradient commands append with resolved state");
    CHECK(qgr_display_list_command_count(list) == 2u,
          "two gradient draws produce two commands");
    command = qgr_display_list_command_at(list, 0u);
    CHECK(command != NULL && command->kind == QGR_COMMAND_DRAW_GRADIENT &&
              command->data.gradient.gradient_index == axial_index &&
              command->data.gradient.alpha == 0.4 &&
              command->data.gradient.blend_mode == QGR_BLEND_SCREEN &&
              same_matrix(&command->matrix, 1.0, 0.0, 0.0, 1.0, 20.0, 30.0),
          "first gradient command snapshots index, alpha, blend and matrix");
    command = qgr_display_list_command_at(list, 1u);
    CHECK(command != NULL &&
              command->data.gradient.gradient_index == radial_index &&
              command->data.gradient.alpha == 0.7 &&
              command->data.gradient.blend_mode == QGR_BLEND_DIFFERENCE &&
              same_matrix(&command->matrix, 2.0, 0.0, 0.0, 3.0, 4.0, 5.0),
          "second gradient command snapshots its own state");
    CHECK(qgr_display_list_draw_gradient(list, 2u) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_gradient_at(list, 2u) == NULL,
          "absent gradient resource is rejected");
    CHECK(qgr_display_list_finish(list) == QGR_STATUS_OK &&
              qgr_display_list_draw_gradient(list, axial_index) ==
                  QGR_STATUS_ERR_FINALIZED,
          "finished list rejects gradient draw mutation");
    qgr_display_list_destroy(list);
}

static void test_mesh_resources_and_draw(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrGouraudVertex vertices[3] = {{0.0, 0.0, 1.2, 0.0, 0.0},
                                    {10.0, 0.0, 0.0, 1.0, 0.0},
                                    {0.0, 10.0, 0.0, 0.0, 1.0}};
    QgrMeshTriangle triangles[1] = {{0u, 1u, 2u}};
    QgrMeshResource mesh;
    QgrMeshResource invalid;
    QgrMatrix matrix = {1.0, 0.0, 0.0, 1.0, 5.0, 6.0};
    uint32_t index = UINT32_MAX;
    const QgrMeshResource *view;
    const QgrDisplayCommand *command;

    CHECK(list != NULL, "mesh list creates");
    if (list == NULL) return;
    mesh.vertices = vertices;
    mesh.vertex_count = 3u;
    mesh.triangles = triangles;
    mesh.triangle_count = 1u;
    CHECK(qgr_display_list_add_mesh(list, &mesh, &index) == QGR_STATUS_OK &&
              index == 0u && qgr_display_list_mesh_count(list) == 1u,
          "mesh resource is deep-copied and indexed");
    view = qgr_display_list_mesh_at(list, index);
    CHECK(view != NULL && view->vertices != vertices &&
              view->triangles != triangles && view->vertex_count == 3u &&
              view->triangle_count == 1u && view->vertices[0].r == 1.0 &&
              view->triangles[0].v2 == 2u,
          "mesh copies arrays and clamps vertex RGB");
    vertices[0].x = -7.0;
    triangles[0].v0 = 2u;
    CHECK(view->vertices[0].x == 0.0 && view->triangles[0].v0 == 0u,
          "mesh storage is independent of caller arrays");
    invalid = mesh;
    invalid.triangles = &(QgrMeshTriangle){0u, 3u, 2u};
    CHECK(qgr_display_list_add_mesh(list, &invalid, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "mesh rejects out-of-range triangle index");
    invalid = mesh;
    invalid.vertices = &(QgrGouraudVertex){NAN, 0.0, 1.0, 1.0, 1.0};
    invalid.vertex_count = 1u;
    CHECK(qgr_display_list_add_mesh(list, &invalid, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "mesh rejects non-finite vertex");
    invalid = mesh;
    invalid.triangle_count = 0u;
    CHECK(qgr_display_list_add_mesh(list, &invalid, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_add_mesh(list, NULL, NULL) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_mesh_count(list) == 1u,
          "mesh rejects empty/missing descriptors without append");
    CHECK(qgr_display_list_set_transform(list, &matrix) == QGR_STATUS_OK &&
              qgr_display_list_set_fill_alpha(list, 0.6) == QGR_STATUS_OK &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_OVERLAY) ==
                  QGR_STATUS_OK &&
              qgr_display_list_draw_mesh(list, index) == QGR_STATUS_OK &&
              qgr_display_list_command_count(list) == 1u,
          "mesh draw command appends");
    command = qgr_display_list_command_at(list, 0u);
    CHECK(command != NULL && command->kind == QGR_COMMAND_DRAW_MESH &&
              command->data.mesh.mesh_index == index &&
              command->data.mesh.alpha == 0.6 &&
              command->data.mesh.blend_mode == QGR_BLEND_OVERLAY &&
              same_matrix(&command->matrix, 1.0, 0.0, 0.0, 1.0, 5.0, 6.0),
          "mesh command snapshots index, alpha, blend mode and matrix");
    CHECK(qgr_display_list_draw_mesh(list, 1u) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_mesh_at(list, 1u) == NULL,
          "absent mesh resource is rejected");
    CHECK(qgr_display_list_finish(list) == QGR_STATUS_OK &&
              qgr_display_list_draw_mesh(list, index) ==
                  QGR_STATUS_ERR_FINALIZED,
          "finished list rejects mesh draw mutation");
    qgr_display_list_destroy(list);
}

static void test_resource_budget_and_usage(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrResourceUsage usage;
    QgrImageResource image;
    char media[] = "image/raw";
    uint8_t payload[4] = {1u, 2u, 3u, 4u};
    uint8_t mask[2] = {0u, 255u};
    QgrGradientStop stops[2] = {{0.0, 1.0, 0.0, 0.0},
                                {1.0, 0.0, 0.0, 1.0}};
    QgrGradientResource gradient;
    QgrGouraudVertex vertices[3] = {{0.0, 0.0, 1.0, 0.0, 0.0},
                                    {4.0, 0.0, 0.0, 1.0, 0.0},
                                    {0.0, 4.0, 0.0, 0.0, 1.0}};
    QgrMeshTriangle triangle = {0u, 1u, 2u};
    QgrMeshResource mesh;
    uint32_t index = 0u, borrowed_index = 0u, extra_index = 0u;
    size_t image_cost, gradient_cost, mesh_cost, total;

    CHECK(list != NULL, "resource-usage list creates");
    if (list == NULL) return;
    memset(&usage, 0, sizeof(usage));
    usage.struct_size = sizeof(usage);
    CHECK(qgr_display_list_resource_usage(list, &usage) == QGR_STATUS_OK &&
              usage.image_count == 0u && usage.gradient_count == 0u &&
              usage.mesh_count == 0u && usage.total_bytes == 0u &&
              usage.budget_bytes == 0u,
          "new listing reports zero resource usage and unlimited budget");
    usage.struct_size = 1u;
    CHECK(qgr_display_list_resource_usage(list, &usage) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_resource_usage(list, NULL) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_resource_usage(NULL, &usage) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
          "resource usage validates list, output and struct_size");

    memset(&image, 0, sizeof(image));
    image.data = payload;
    image.size = sizeof(payload);
    image.media_type = media;
    image.width = 2u;
    image.height = 1u;
    image.bits_per_component = 8;
    image.color_components = 4;
    image.mask = mask;
    image.mask_size = sizeof(mask);
    image.mask_width = 2u;
    image.mask_height = 1u;
    memset(&gradient, 0, sizeof(gradient));
    gradient.kind = QGR_GRADIENT_AXIAL;
    gradient.x1 = 10.0;
    gradient.c0[0] = 1.0;
    gradient.c1[2] = 1.0;
    gradient.exponent = 1.0;
    gradient.stops = stops;
    gradient.stop_count = 2u;
    mesh.vertices = vertices;
    mesh.vertex_count = 3u;
    mesh.triangles = &triangle;
    mesh.triangle_count = 1u;
    image_cost = sizeof(payload) + sizeof(media) + sizeof(mask);
    gradient_cost = 2u * sizeof(QgrGradientStop);
    mesh_cost = 3u * sizeof(QgrGouraudVertex) + sizeof(QgrMeshTriangle);
    total = image_cost + gradient_cost + mesh_cost;
    CHECK(qgr_display_list_add_gradient(list, &gradient, &index) ==
              QGR_STATUS_OK &&
              qgr_display_list_add_mesh(list, &mesh, &index) ==
                  QGR_STATUS_OK &&
              qgr_display_list_add_image(list, &image, &index) ==
                  QGR_STATUS_OK,
          "owned gradient, mesh and image resources add");
    usage.struct_size = sizeof(usage);
    CHECK(qgr_display_list_resource_usage(list, &usage) == QGR_STATUS_OK &&
              usage.image_count == 1u && usage.gradient_count == 1u &&
              usage.mesh_count == 1u && usage.image_bytes == image_cost &&
              usage.gradient_bytes == gradient_cost &&
              usage.mesh_bytes == mesh_cost && usage.total_bytes == total &&
              usage.budget_bytes == 0u,
          "usage reports exact owned payload bytes by resource kind");
    CHECK(qgr_display_list_add_image_borrowed(list, &image,
                                               &borrowed_index) ==
              QGR_STATUS_OK &&
              qgr_display_list_resource_usage(list, &usage) ==
                  QGR_STATUS_OK &&
              usage.image_count == 2u && usage.image_bytes == image_cost &&
              usage.total_bytes == total,
          "borrowed image adds a resource but zero owned payload bytes");
    CHECK(qgr_display_list_set_resource_budget(list, total - 1u) ==
              QGR_STATUS_ERR_RESOURCE_LIMIT &&
              qgr_display_list_resource_usage(list, &usage) ==
                  QGR_STATUS_OK && usage.budget_bytes == 0u,
          "budget below current owned bytes is rejected without change");
    CHECK(qgr_display_list_set_resource_budget(list, total) ==
              QGR_STATUS_OK &&
              qgr_display_list_resource_usage(list, &usage) ==
                  QGR_STATUS_OK && usage.budget_bytes == total,
          "budget equal to current owned bytes is accepted");
    gradient.stop_count = 1u;
    CHECK(qgr_display_list_add_gradient(list, &gradient, NULL) ==
              QGR_STATUS_ERR_RESOURCE_LIMIT &&
              qgr_display_list_add_image(list, &image, NULL) ==
                  QGR_STATUS_ERR_RESOURCE_LIMIT &&
              qgr_display_list_add_mesh(list, &mesh, NULL) ==
                  QGR_STATUS_ERR_RESOURCE_LIMIT &&
              qgr_display_list_resource_usage(list, &usage) ==
                  QGR_STATUS_OK &&
              usage.gradient_count == 1u && usage.image_count == 2u &&
              usage.mesh_count == 1u && usage.total_bytes == total,
          "budget denial appends no owned resource and changes no usage");
    CHECK(qgr_display_list_add_image_borrowed(list, &image, &extra_index) ==
              QGR_STATUS_OK &&
              qgr_display_list_resource_usage(list, &usage) ==
                  QGR_STATUS_OK &&
              usage.image_count == 3u && usage.image_bytes == image_cost &&
              usage.total_bytes == total,
          "zero-owned-cost borrow still fits an exhausted budget");
    qgr_display_list_set_resource_budget(list, 0u);
    CHECK(qgr_display_list_add_gradient(list, &gradient, &extra_index) ==
              QGR_STATUS_OK &&
              qgr_display_list_resource_usage(list, &usage) ==
                  QGR_STATUS_OK &&
              usage.gradient_count == 2u && usage.budget_bytes == 0u &&
              usage.total_bytes == total + sizeof(QgrGradientStop),
          "zero budget removes the cap and later resources are accounted");
    CHECK(qgr_display_list_finish(list) == QGR_STATUS_OK &&
              qgr_display_list_set_resource_budget(list, SIZE_MAX) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_resource_usage(list, &usage) ==
                  QGR_STATUS_OK &&
              usage.total_bytes == total + sizeof(QgrGradientStop),
          "finished list allows usage reads and rejects budget changes");
    qgr_display_list_destroy(list);
}

static void test_borrowed_gradient_and_mesh_resources(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrGradientStop stops[2] = {{0.0, 1.0, 0.0, 0.0},
                                {1.0, 0.0, 0.0, 1.0}};
    QgrGradientResource gradient;
    QgrGouraudVertex vertices[3] = {{0.0, 0.0, 1.0, 0.0, 0.0},
                                    {4.0, 0.0, 0.0, 1.0, 0.0},
                                    {0.0, 4.0, 0.0, 0.0, 1.0}};
    QgrMeshTriangle triangle = {0u, 1u, 2u};
    QgrMeshResource mesh;
    QgrResourceUsage usage;
    uint32_t gradient_index = 9u, mesh_index = 9u, rejected = 77u;
    memset(&gradient, 0, sizeof(gradient));
    gradient.kind = QGR_GRADIENT_RADIAL;
    gradient.x1 = 8.0;
    gradient.y1 = 6.0;
    gradient.r1 = 10.0;
    gradient.c0[0] = 1.0;
    gradient.c1[2] = 1.0;
    gradient.exponent = 1.5;
    gradient.extend0 = 2;
    gradient.extend1 = 0;
    gradient.stops = stops;
    gradient.stop_count = 2u;
    mesh.vertices = vertices;
    mesh.vertex_count = 3u;
    mesh.triangles = &triangle;
    mesh.triangle_count = 1u;
    CHECK(list != NULL, "borrowed paint-resource list creates");
    if (list == NULL) return;
    CHECK(qgr_display_list_add_gradient_borrowed(list, &gradient,
                                                  &gradient_index) ==
                  QGR_STATUS_OK &&
              gradient_index == 0u &&
              qgr_display_list_gradient_count(list) == 1u &&
              qgr_display_list_gradient_at(list, 0u)->stops == stops &&
              qgr_display_list_gradient_at(list, 0u)->stop_count == 2u &&
              qgr_display_list_gradient_at(list, 0u)->extend0 == 1 &&
              qgr_display_list_gradient_at(list, 0u)->extend1 == 0,
          "borrowed gradient normalizes metadata and retains stop pointer");
    CHECK(qgr_display_list_add_mesh_borrowed(list, &mesh, &mesh_index) ==
                  QGR_STATUS_OK &&
              mesh_index == 0u && qgr_display_list_mesh_count(list) == 1u &&
              qgr_display_list_mesh_at(list, 0u)->vertices == vertices &&
              qgr_display_list_mesh_at(list, 0u)->triangles == &triangle &&
              qgr_display_list_mesh_at(list, 0u)->vertex_count == 3u &&
              qgr_display_list_mesh_at(list, 0u)->triangle_count == 1u,
          "borrowed mesh retains caller vertex and triangle arrays");
    memset(&usage, 0, sizeof(usage));
    usage.struct_size = sizeof(usage);
    CHECK(qgr_display_list_resource_usage(list, &usage) == QGR_STATUS_OK &&
              usage.gradient_count == 1u && usage.mesh_count == 1u &&
              usage.gradient_bytes == 0u && usage.mesh_bytes == 0u &&
              usage.total_bytes == 0u && usage.budget_bytes == 0u,
          "borrowed paint resources count but own zero payload bytes");
    stops[0].r = 0.25;
    vertices[0].g = 0.5;
    CHECK(qgr_display_list_gradient_at(list, 0u)->stops[0].r == 0.25 &&
              qgr_display_list_mesh_at(list, 0u)->vertices[0].g == 0.5,
          "borrowed views observe caller array contents without copying");
    CHECK(qgr_display_list_draw_gradient(list, gradient_index) ==
                  QGR_STATUS_OK &&
              qgr_display_list_draw_mesh(list, mesh_index) == QGR_STATUS_OK &&
              qgr_display_list_finish(list) == QGR_STATUS_OK,
          "borrowed gradient and mesh back draws and freeze");
    qgr_display_list_destroy(list);

    list = qgr_display_list_create();
    CHECK(list != NULL, "borrowed validation list creates");
    if (list == NULL) return;
    stops[0].r = 1.25;
    CHECK(qgr_display_list_add_gradient_borrowed(list, &gradient, &rejected) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              rejected == 77u &&
              qgr_display_list_gradient_count(list) == 0u,
          "borrowed gradient rejects out-of-range RGB without modifying data");
    stops[0].r = 0.25;
    vertices[0].g = -0.1;
    rejected = 77u;
    CHECK(qgr_display_list_add_mesh_borrowed(list, &mesh, &rejected) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              rejected == 77u && qgr_display_list_mesh_count(list) == 0u,
          "borrowed mesh rejects out-of-range RGB without modifying data");
    qgr_display_list_destroy(list);
}

static void test_soft_mask_scope_markers(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrDisplayList *bad = qgr_display_list_create();
    QgrDisplayList *depth = qgr_display_list_create();
    const QgrDisplayCommand *command;
    size_t i;

    CHECK(list != NULL && bad != NULL && depth != NULL,
          "soft-mask lists create");
    if (list == NULL || bad == NULL || depth == NULL) {
        qgr_display_list_destroy(list);
        qgr_display_list_destroy(bad);
        qgr_display_list_destroy(depth);
        return;
    }
    CHECK(qgr_display_list_begin_soft_mask(list, 7) == QGR_STATUS_OK &&
              qgr_display_list_rect(list, 0.0, 0.0, 4.0, 4.0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_fill(list, QGR_FILL_RULE_NONZERO) ==
                  QGR_STATUS_OK &&
              qgr_display_list_end_soft_mask(list) == QGR_STATUS_OK &&
              qgr_display_list_begin_soft_mask(list, 0) == QGR_STATUS_OK &&
              qgr_display_list_end_soft_mask(list) == QGR_STATUS_OK,
          "soft-mask scopes and enclosed commands append");
    CHECK(qgr_display_list_command_count(list) == 6u,
          "soft-mask markers are part of the command stream");
    command = qgr_display_list_command_at(list, 0u);
    CHECK(command != NULL &&
              command->kind == QGR_COMMAND_SOFT_MASK_BEGIN &&
              command->data.soft_mask.luminosity == 1,
          "begin marker normalizes nonzero luminosity to 1");
    command = qgr_display_list_command_at(list, 3u);
    CHECK(command != NULL && command->kind == QGR_COMMAND_SOFT_MASK_END,
          "end marker closes the first scope");
    command = qgr_display_list_command_at(list, 4u);
    CHECK(command != NULL &&
              command->kind == QGR_COMMAND_SOFT_MASK_BEGIN &&
              command->data.soft_mask.luminosity == 0,
          "second begin preserves alpha-mask selection");
    command = qgr_display_list_command_at(list, 5u);
    CHECK(command != NULL && command->kind == QGR_COMMAND_SOFT_MASK_END &&
              qgr_display_list_finish(list) == QGR_STATUS_OK,
          "balanced soft-mask list finishes");
    CHECK(qgr_display_list_begin_soft_mask(bad, 1) == QGR_STATUS_OK &&
              qgr_display_list_begin_soft_mask(bad, 0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_soft_mask_depth(bad) == 2u &&
              qgr_display_list_end_soft_mask(bad) == QGR_STATUS_OK &&
              qgr_display_list_soft_mask_depth(bad) == 1u &&
              qgr_display_list_end_soft_mask(bad) == QGR_STATUS_OK &&
              qgr_display_list_soft_mask_depth(bad) == 0u &&
              qgr_display_list_soft_mask_depth(NULL) == 0u &&
              qgr_display_list_end_soft_mask(bad) ==
                  QGR_STATUS_ERR_STATE_UNDERFLOW,
          "nested scopes close innermost first and unmatched end is rejected");
    CHECK(qgr_display_list_begin_soft_mask(bad, 0) == QGR_STATUS_OK &&
              qgr_display_list_finish(bad) ==
                  QGR_STATUS_ERR_STATE_BALANCE &&
              !qgr_display_list_is_finished(bad) &&
              qgr_display_list_end_soft_mask(bad) == QGR_STATUS_OK &&
              qgr_display_list_finish(bad) == QGR_STATUS_OK &&
              qgr_display_list_begin_soft_mask(bad, 1) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_end_soft_mask(bad) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_begin_soft_mask(NULL, 1) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
          "unbalanced finish, closing and frozen mutation follow state rules");
    for (i = 0u; i < QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH; ++i) {
        CHECK(qgr_display_list_begin_soft_mask(depth, (int)(i & 1u)) ==
                  QGR_STATUS_OK &&
                  qgr_display_list_soft_mask_depth(depth) == i + 1u,
              "nested soft-mask scope opens within the depth limit");
    }
    CHECK(qgr_display_list_command_count(depth) ==
                  QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH &&
              qgr_display_list_begin_soft_mask(depth, 1) ==
                  QGR_STATUS_ERR_RESOURCE_LIMIT &&
              qgr_display_list_soft_mask_depth(depth) ==
                  QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH &&
              qgr_display_list_command_count(depth) ==
                  QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH,
          "scope beyond maximum depth is rejected without appending a marker");
    for (i = 0u; i < QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH; ++i) {
        CHECK(qgr_display_list_end_soft_mask(depth) == QGR_STATUS_OK &&
                  qgr_display_list_soft_mask_depth(depth) ==
                      QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH - i - 1u,
              "nested soft-mask scope closes within the depth limit");
    }
    CHECK(qgr_display_list_finish(depth) == QGR_STATUS_OK &&
              qgr_display_list_command_count(depth) ==
                  2u * QGR_DISPLAY_LIST_MAX_SOFT_MASK_DEPTH,
          "fully nested soft masks finish balanced");
    qgr_display_list_destroy(list);
    qgr_display_list_destroy(bad);
    qgr_display_list_destroy(depth);
}

static void test_group_scope_markers(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrDisplayList *bad = qgr_display_list_create();
    QgrDisplayList *depth = qgr_display_list_create();
    const QgrDisplayCommand *command;
    size_t i;

    CHECK(list != NULL && bad != NULL && depth != NULL, "group lists create");
    if (list == NULL || bad == NULL || depth == NULL) {
        qgr_display_list_destroy(list);
        qgr_display_list_destroy(bad);
        qgr_display_list_destroy(depth);
        return;
    }
    CHECK(qgr_display_list_set_fill_alpha(list, 0.25) == QGR_STATUS_OK &&
              qgr_display_list_set_stroke_alpha(list, 0.5) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_MULTIPLY) ==
                  QGR_STATUS_OK &&
              qgr_display_list_begin_group(list, 5, 0) == QGR_STATUS_OK &&
              qgr_display_list_rect(list, 0.0, 0.0, 4.0, 4.0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_fill(list, QGR_FILL_RULE_NONZERO) ==
                  QGR_STATUS_OK &&
              qgr_display_list_end_group(list) == QGR_STATUS_OK &&
              qgr_display_list_begin_group(list, 0, 1) == QGR_STATUS_OK &&
              qgr_display_list_end_group(list) == QGR_STATUS_OK,
          "group scopes and enclosed commands append");
    CHECK(qgr_display_list_command_count(list) == 6u,
          "group markers are part of the command stream");
    command = qgr_display_list_command_at(list, 0u);
    CHECK(command != NULL &&
              command->kind == QGR_COMMAND_GROUP_BEGIN &&
              command->data.group.isolated == 1 &&
              command->data.group.knockout == 0 &&
              command->data.group.fill_alpha == 0.25 &&
              command->data.group.stroke_alpha == 0.5 &&
              command->data.group.blend_mode == QGR_BLEND_MULTIPLY,
          "begin marker normalizes flags and snapshots alpha and blend state");
    command = qgr_display_list_command_at(list, 2u);
    CHECK(command != NULL && command->kind == QGR_COMMAND_FILL &&
              command->data.fill.alpha == 0.25 &&
              command->data.fill.blend_mode == QGR_BLEND_MULTIPLY,
          "group markers do not alter the builder paint state");
    command = qgr_display_list_command_at(list, 3u);
    CHECK(command != NULL && command->kind == QGR_COMMAND_GROUP_END,
          "end marker closes the first group scope");
    command = qgr_display_list_command_at(list, 4u);
    CHECK(command != NULL &&
              command->kind == QGR_COMMAND_GROUP_BEGIN &&
              command->data.group.isolated == 0 &&
              command->data.group.knockout == 1 &&
              command->data.group.fill_alpha == 0.25 &&
              command->data.group.stroke_alpha == 0.5 &&
              command->data.group.blend_mode == QGR_BLEND_MULTIPLY,
          "second begin preserves the normalized knockout selection and snapshot");
    command = qgr_display_list_command_at(list, 5u);
    CHECK(command != NULL && command->kind == QGR_COMMAND_GROUP_END &&
              qgr_display_list_finish(list) == QGR_STATUS_OK,
          "balanced group list finishes");
    CHECK(qgr_display_list_begin_group(bad, 1, 0) == QGR_STATUS_OK &&
              qgr_display_list_begin_group(bad, 0, 1) == QGR_STATUS_OK &&
              qgr_display_list_group_depth(bad) == 2u &&
              qgr_display_list_end_group(bad) == QGR_STATUS_OK &&
              qgr_display_list_group_depth(bad) == 1u &&
              qgr_display_list_end_group(bad) == QGR_STATUS_OK &&
              qgr_display_list_group_depth(bad) == 0u &&
              qgr_display_list_group_depth(NULL) == 0u &&
              qgr_display_list_end_group(bad) ==
                  QGR_STATUS_ERR_STATE_UNDERFLOW,
          "nested group scopes close innermost first and unmatched end is rejected");
    CHECK(qgr_display_list_begin_group(bad, 0, 0) == QGR_STATUS_OK &&
              qgr_display_list_finish(bad) ==
                  QGR_STATUS_ERR_STATE_BALANCE &&
              !qgr_display_list_is_finished(bad) &&
              qgr_display_list_end_group(bad) == QGR_STATUS_OK &&
              qgr_display_list_finish(bad) == QGR_STATUS_OK &&
              qgr_display_list_begin_group(bad, 1, 0) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_end_group(bad) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_begin_group(NULL, 1, 0) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_end_group(NULL) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
          "unbalanced finish, closing and frozen group mutation follow state rules");
    CHECK(qgr_display_list_soft_mask_depth(bad) == 0u,
          "group scopes do not change the soft-mask depth");
    for (i = 0u; i < QGR_DISPLAY_LIST_MAX_GROUP_DEPTH; ++i) {
        CHECK(qgr_display_list_begin_group(depth, (int)(i & 1u),
                                           (int)((i >> 1) & 1u)) ==
                      QGR_STATUS_OK &&
                  qgr_display_list_group_depth(depth) == i + 1u,
              "nested group scope opens within the depth limit");
    }
    CHECK(qgr_display_list_command_count(depth) ==
                  QGR_DISPLAY_LIST_MAX_GROUP_DEPTH &&
              qgr_display_list_begin_group(depth, 1, 1) ==
                  QGR_STATUS_ERR_RESOURCE_LIMIT &&
              qgr_display_list_group_depth(depth) ==
                  QGR_DISPLAY_LIST_MAX_GROUP_DEPTH &&
              qgr_display_list_command_count(depth) ==
                  QGR_DISPLAY_LIST_MAX_GROUP_DEPTH,
          "group scope beyond maximum depth is rejected without appending a marker");
    for (i = 0u; i < QGR_DISPLAY_LIST_MAX_GROUP_DEPTH; ++i) {
        CHECK(qgr_display_list_end_group(depth) == QGR_STATUS_OK &&
                  qgr_display_list_group_depth(depth) ==
                      QGR_DISPLAY_LIST_MAX_GROUP_DEPTH - i - 1u,
              "nested group scope closes within the depth limit");
    }
    CHECK(qgr_display_list_finish(depth) == QGR_STATUS_OK &&
              qgr_display_list_command_count(depth) ==
                  2u * QGR_DISPLAY_LIST_MAX_GROUP_DEPTH,
          "fully nested group scopes finish balanced");
    qgr_display_list_destroy(list);
    qgr_display_list_destroy(bad);
    qgr_display_list_destroy(depth);
}

static void test_finalization_validation_and_balance(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrImageResource invalid;
    QgrImageResource valid;
    uint8_t byte = 9u;
    QgrMatrix bad_matrix = {1.0, 0.0, 0.0, 1.0, INFINITY, 0.0};
    QgrMatrix identity = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    size_t i;
    int all_saved = 1;

    CHECK(list != NULL, "validation list creates");
    if (list == NULL) return;
    memset(&invalid, 0, sizeof(invalid));
    memset(&valid, 0, sizeof(valid));
    valid.data = &byte;
    valid.size = 1u;
    valid.media_type = "raw";
    valid.width = 1u;
    valid.height = 1u;
    valid.bits_per_component = 8;
    valid.color_components = 1;
    CHECK(qgr_display_list_set_fill_color(list, NAN, 0.0, 0.0) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "non-finite fill color is rejected");
    CHECK(qgr_display_list_set_stroke_color(list, 0.0, INFINITY, 0.0) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "non-finite stroke color is rejected");
    CHECK(qgr_display_list_set_line_width(list, -1.0) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "negative line width is rejected");
    CHECK(qgr_display_list_set_fill_alpha(list, NAN) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_set_stroke_alpha(list, INFINITY) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
          "non-finite alpha is rejected");
    CHECK(qgr_display_list_set_blend_mode(list, -1) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_set_blend_mode(list, 16) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_NORMAL) ==
                  QGR_STATUS_OK,
          "unknown blend modes are rejected");
    CHECK(qgr_display_list_set_transform(list, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_set_transform(list, &bad_matrix) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
          "NULL/non-finite transform is rejected");
    CHECK(qgr_display_list_move_to(list, INFINITY, 0.0) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_line_to(list, 0.0, NAN) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_curve_to(list, 0, 0, 0, 0, NAN, 0) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_rect(list, 0, 0, INFINITY, 1.0) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
          "non-finite path values are rejected");
    CHECK(qgr_display_list_fill(list, 2) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_clip(list, -1) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
          "unknown fill rule is rejected");
    CHECK(qgr_display_list_draw_image(list, 0u, 0, 0, 1, 1) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "draw of absent image resource is rejected");
    CHECK(qgr_display_list_add_image(list, NULL, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_add_image(list, &invalid, NULL) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
          "incomplete image descriptor is rejected");
    invalid = valid;
    invalid.bits_per_component = 7;
    CHECK(qgr_display_list_add_image(list, &invalid, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "unsupported component depth is rejected");
    invalid = valid;
    invalid.mask = &byte;
    invalid.mask_size = 0u;
    CHECK(qgr_display_list_add_image(list, &invalid, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "inconsistent mask descriptor is rejected");
    CHECK(qgr_display_list_add_image(list, &valid, NULL) == QGR_STATUS_OK &&
              qgr_display_list_command_count(list) == 0u &&
              qgr_display_list_image_count(list) == 1u,
          "failed builder calls append nothing");
    CHECK(qgr_display_list_restore_state(list) ==
              QGR_STATUS_ERR_STATE_UNDERFLOW,
          "restore without save reports underflow");
    CHECK(qgr_display_list_save_state(list) == QGR_STATUS_OK &&
              qgr_display_list_finish(list) ==
                  QGR_STATUS_ERR_STATE_BALANCE &&
              !qgr_display_list_is_finished(list),
          "finish refuses an unbalanced builder");
    CHECK(qgr_display_list_restore_state(list) == QGR_STATUS_OK &&
              qgr_display_list_finish(list) == QGR_STATUS_OK &&
              qgr_display_list_finish(list) == QGR_STATUS_OK,
          "balanced finish is idempotent");
    CHECK(qgr_display_list_add_image(list, &valid, NULL) ==
              QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_set_fill_color(list, 0, 0, 0) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_set_transform(list, &identity) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_MULTIPLY) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_rect(list, 0, 0, 1, 1) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_fill(list, 0) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_draw_image(list, 0u, 0, 0, 1, 1) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_restore_state(list) ==
                  QGR_STATUS_ERR_FINALIZED,
          "finished list rejects every mutation with FINALIZED");
    qgr_display_list_destroy(list);

    list = qgr_display_list_create();
    CHECK(list != NULL, "depth-limit list creates");
    if (list == NULL) return;
    for (i = 0u; i < QGR_DISPLAY_LIST_MAX_SAVE_DEPTH; ++i) {
        if (qgr_display_list_save_state(list) != QGR_STATUS_OK) all_saved = 0;
    }
    CHECK(all_saved, "save stack accepts the documented depth");
    CHECK(qgr_display_list_save_state(list) ==
              QGR_STATUS_ERR_RESOURCE_LIMIT,
          "save stack rejects one level beyond its limit");
    for (i = 0u; i < QGR_DISPLAY_LIST_MAX_SAVE_DEPTH; ++i) {
        (void)qgr_display_list_restore_state(list);
    }
    CHECK(qgr_display_list_restore_state(list) ==
              QGR_STATUS_ERR_STATE_UNDERFLOW &&
              qgr_display_list_finish(list) == QGR_STATUS_OK,
          "balanced limit list drains and finishes");
    qgr_display_list_destroy(list);
}

static void test_clone_shared_resources(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrDisplayList *clone = NULL;
    QgrDisplayList *third = NULL;
    QgrDisplayList *open = qgr_display_list_create();
    QgrDisplayList *open_clone = NULL;
    QgrImageResource image;
    QgrGradientResource gradient;
    QgrMeshResource mesh;
    QgrGradientStop stops[2] = {{0.0, 0.9, 0.1, 0.2}, {1.0, 0.2, 0.3, 0.8}};
    QgrGouraudVertex vertices[3] = {{0.0, 0.0, 1.0, 0.0, 0.0},
                                    {10.0, 0.0, 0.0, 1.0, 0.0},
                                    {0.0, 10.0, 0.0, 0.0, 1.0}};
    QgrMeshTriangle triangles[1] = {{0u, 1u, 2u}};
    uint8_t payload[16];
    uint8_t mask[4] = {1u, 2u, 3u, 4u};
    uint32_t image_index = UINT32_MAX, gradient_index = UINT32_MAX;
    uint32_t mesh_index = UINT32_MAX, extra = UINT32_MAX;
    QgrResourceUsage usage_original, usage_clone;
    const QgrImageResource *io;
    const QgrGradientResource *go;
    const QgrMeshResource *mo;
    size_t i;

    CHECK(list != NULL && open != NULL, "clone source lists create");
    if (list == NULL || open == NULL) return;
    for (i = 0u; i < sizeof(payload); ++i) payload[i] = (uint8_t)(i + 3u);
    memset(&image, 0, sizeof(image));
    image.data = payload;
    image.size = sizeof(payload);
    image.media_type = "image/png";
    image.width = 2u;
    image.height = 2u;
    image.bits_per_component = 8u;
    image.color_components = 3u;
    image.mask = mask;
    image.mask_size = sizeof(mask);
    image.mask_width = 2u;
    image.mask_height = 2u;
    CHECK(qgr_display_list_add_image(list, &image, &image_index) ==
              QGR_STATUS_OK,
          "clone source image is stored");
    memset(&gradient, 0, sizeof(gradient));
    gradient.kind = QGR_GRADIENT_AXIAL;
    gradient.x1 = 100.0;
    gradient.y1 = 20.0;
    gradient.c0[0] = 1.0;
    gradient.c1[2] = 1.0;
    gradient.exponent = 1.0;
    gradient.stops = stops;
    gradient.stop_count = 2u;
    CHECK(qgr_display_list_add_gradient(list, &gradient, &gradient_index) ==
              QGR_STATUS_OK,
          "clone source gradient is stored");
    mesh.vertices = vertices;
    mesh.vertex_count = 3u;
    mesh.triangles = triangles;
    mesh.triangle_count = 1u;
    CHECK(qgr_display_list_add_mesh(list, &mesh, &mesh_index) ==
              QGR_STATUS_OK,
          "clone source mesh is stored");
    CHECK(qgr_display_list_set_fill_color(list, 0.2, 0.4, 0.6) ==
              QGR_STATUS_OK &&
              qgr_display_list_draw_image(list, image_index, 0.0, 0.0, 2.0,
                                          2.0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_draw_gradient(list, gradient_index) ==
                  QGR_STATUS_OK &&
              qgr_display_list_draw_mesh(list, mesh_index) == QGR_STATUS_OK &&
              qgr_display_list_finish(list) == QGR_STATUS_OK,
          "clone source paints three resource kinds and finishes");
    CHECK(qgr_display_list_clone(NULL, &clone) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT && clone == NULL,
          "clone rejects a NULL source and clears the output");
    CHECK(qgr_display_list_clone(list, NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "clone rejects a NULL output");
    CHECK(qgr_display_list_clone(list, &clone) == QGR_STATUS_OK &&
              clone != NULL && clone != list,
          "finished list clones");
    CHECK(qgr_display_list_command_count(clone) == 3u &&
              qgr_display_list_image_count(clone) == 1u &&
              qgr_display_list_gradient_count(clone) == 1u &&
              qgr_display_list_mesh_count(clone) == 1u,
          "clone copies the command and resource tables");
    CHECK(memcmp(qgr_display_list_command_at(clone, 0u),
                 qgr_display_list_command_at(list, 0u),
                 sizeof(QgrDisplayCommand)) == 0 &&
              memcmp(qgr_display_list_command_at(clone, 1u),
                     qgr_display_list_command_at(list, 1u),
                     sizeof(QgrDisplayCommand)) == 0 &&
              memcmp(qgr_display_list_command_at(clone, 2u),
                     qgr_display_list_command_at(list, 2u),
                     sizeof(QgrDisplayCommand)) == 0,
          "clone commands are byte-identical to the source commands");
    io = qgr_display_list_image_at(list, 0u);
    go = qgr_display_list_gradient_at(list, 0u);
    mo = qgr_display_list_mesh_at(list, 0u);
    CHECK(io == qgr_display_list_image_at(clone, 0u) &&
              go == qgr_display_list_gradient_at(clone, 0u) &&
              mo == qgr_display_list_mesh_at(clone, 0u),
          "clone shares resource descriptors and payload pointers");
    CHECK(io != NULL && io->data != payload && io->data[0] == payload[0] &&
              io->data[15] == payload[15] && io->mask != mask &&
              io->mask[0] == mask[0] && io->size == sizeof(payload),
          "shared image still owns an independent payload copy");
    memset(&usage_original, 0, sizeof(usage_original));
    memset(&usage_clone, 0, sizeof(usage_clone));
    usage_original.struct_size = sizeof(usage_original);
    usage_clone.struct_size = sizeof(usage_clone);
    CHECK(qgr_display_list_resource_usage(list, &usage_original) ==
              QGR_STATUS_OK &&
              qgr_display_list_resource_usage(clone, &usage_clone) ==
                  QGR_STATUS_OK &&
              usage_clone.image_bytes == usage_original.image_bytes &&
              usage_clone.gradient_bytes == usage_original.gradient_bytes &&
              usage_clone.mesh_bytes == usage_original.mesh_bytes &&
              usage_clone.total_bytes == usage_original.total_bytes &&
              usage_clone.total_bytes > 0u,
          "clone reports the same resource accounting");
    CHECK(qgr_display_list_clone(clone, &third) == QGR_STATUS_OK &&
              third != NULL,
          "a clone can itself be cloned");
    qgr_display_list_destroy(list);
    qgr_display_list_destroy(clone);
    CHECK(qgr_display_list_image_at(third, 0u) != NULL &&
              qgr_display_list_image_at(third, 0u)->data[1] == payload[1] &&
              qgr_display_list_gradient_at(third, 0u) != NULL &&
              qgr_display_list_gradient_at(third, 0u)->stops[1].g == 0.3 &&
              qgr_display_list_mesh_at(third, 0u) != NULL &&
              qgr_display_list_mesh_at(third, 0u)->vertices[1].x == 10.0 &&
              qgr_display_list_command_count(third) == 3u,
          "shared payloads stay valid after other owners are destroyed");
    qgr_display_list_destroy(third);
    CHECK(qgr_display_list_add_image(open, &image, &extra) == QGR_STATUS_OK &&
              qgr_display_list_draw_image(open, extra, 0.0, 0.0, 2.0, 2.0) ==
                  QGR_STATUS_OK,
          "open source stores and draws an image");
    CHECK(qgr_display_list_clone(open, &open_clone) == QGR_STATUS_OK &&
              open_clone != NULL &&
              qgr_display_list_command_count(open_clone) == 1u,
          "an open builder clones as an open builder");
    CHECK(qgr_display_list_set_fill_color(open_clone, 0.1, 0.2, 0.3) ==
              QGR_STATUS_OK &&
              qgr_display_list_add_image(open_clone, &image, &extra) ==
                  QGR_STATUS_OK && extra == 1u &&
              qgr_display_list_image_count(open_clone) == 2u &&
              qgr_display_list_image_count(open) == 1u &&
              qgr_display_list_draw_image(open_clone, extra, 0.0, 0.0, 2.0,
                                          2.0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_command_count(open_clone) == 2u &&
              qgr_display_list_command_count(open) == 1u,
          "an open clone grows its own tables without touching the source");
    CHECK(qgr_display_list_draw_image(open, 1u, 0.0, 0.0, 2.0, 2.0) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT,
          "the source does not see resources added to its clone");
    qgr_display_list_destroy(open);
    CHECK(qgr_display_list_image_at(open_clone, 1u) != NULL &&
              qgr_display_list_image_at(open_clone, 1u)->data[0] == payload[0] &&
              qgr_display_list_image_at(open_clone, 0u) != NULL,
          "the open clone survives destruction of its source");
    qgr_display_list_destroy(open_clone);
}

static void test_compact_unreferenced_resources(void) {
    QgrDisplayList *list = qgr_display_list_create();
    QgrDisplayList *clone = NULL;
    QgrDisplayList *empty = qgr_display_list_create();
    QgrImageResource image_a, image_b;
    QgrGradientResource gradient_a, gradient_b;
    QgrGradientStop stops[2] = {{0.0, 1.0, 0.0, 0.0}, {1.0, 0.0, 0.0, 1.0}};
    QgrGouraudVertex vertices_a[3] = {{0.0, 0.0, 1.0, 1.0, 1.0},
                                      {1.0, 0.0, 1.0, 1.0, 1.0},
                                      {0.0, 1.0, 1.0, 1.0, 1.0}};
    QgrGouraudVertex vertices_b[3] = {{0.0, 0.0, 1.0, 0.0, 0.0},
                                      {2.0, 0.0, 0.0, 1.0, 0.0},
                                      {0.0, 2.0, 0.0, 0.0, 1.0}};
    QgrMeshTriangle triangles[1] = {{0u, 1u, 2u}};
    QgrMeshResource mesh_a, mesh_b;
    uint8_t payload_a[24], payload_b[8], mask_a[4] = {9u, 8u, 7u, 6u};
    uint32_t image_index = UINT32_MAX, gradient_index = UINT32_MAX;
    uint32_t mesh_index = UINT32_MAX, extra = UINT32_MAX;
    const QgrImageResource *view_b;
    const QgrGradientResource *gradient_view;
    const QgrMeshResource *mesh_view;
    QgrResourceUsage before, after;
    size_t i;

    CHECK(list != NULL && empty != NULL, "compact test lists create");
    if (list == NULL || empty == NULL) return;
    for (i = 0u; i < sizeof(payload_a); ++i) payload_a[i] = (uint8_t)(i + 1u);
    for (i = 0u; i < sizeof(payload_b); ++i) payload_b[i] = (uint8_t)(i + 50u);
    memset(&image_a, 0, sizeof(image_a));
    image_a.data = payload_a;
    image_a.size = sizeof(payload_a);
    image_a.media_type = "image/png";
    image_a.width = 2u;
    image_a.height = 2u;
    image_a.bits_per_component = 8u;
    image_a.color_components = 3u;
    image_a.mask = mask_a;
    image_a.mask_size = sizeof(mask_a);
    image_a.mask_width = 2u;
    image_a.mask_height = 2u;
    image_b = image_a;
    image_b.data = payload_b;
    image_b.size = sizeof(payload_b);
    image_b.mask = NULL;
    image_b.mask_size = 0u;
    image_b.mask_width = 0u;
    image_b.mask_height = 0u;
    CHECK(qgr_display_list_add_image(list, &image_a, &image_index) ==
              QGR_STATUS_OK &&
              image_index == 0u &&
              qgr_display_list_add_image(list, &image_b, &image_index) ==
                  QGR_STATUS_OK &&
              image_index == 1u,
          "two owned images are stored");
    memset(&gradient_a, 0, sizeof(gradient_a));
    gradient_a.kind = QGR_GRADIENT_AXIAL;
    gradient_a.x1 = 100.0;
    gradient_a.y1 = 0.0;
    gradient_a.c0[0] = 1.0;
    gradient_a.c1[2] = 1.0;
    gradient_a.exponent = 1.0;
    gradient_a.stops = stops;
    gradient_a.stop_count = 2u;
    gradient_b = gradient_a;
    gradient_b.stops = NULL;
    gradient_b.stop_count = 0u;
    CHECK(qgr_display_list_add_gradient(list, &gradient_a, &gradient_index) ==
              QGR_STATUS_OK &&
              gradient_index == 0u &&
              qgr_display_list_add_gradient(list, &gradient_b, &gradient_index) ==
                  QGR_STATUS_OK &&
              gradient_index == 1u,
          "two gradients are stored");
    mesh_a.vertices = vertices_a;
    mesh_a.vertex_count = 3u;
    mesh_a.triangles = triangles;
    mesh_a.triangle_count = 1u;
    mesh_b = mesh_a;
    mesh_b.vertices = vertices_b;
    CHECK(qgr_display_list_add_mesh(list, &mesh_a, &mesh_index) ==
              QGR_STATUS_OK &&
              mesh_index == 0u &&
              qgr_display_list_add_mesh(list, &mesh_b, &mesh_index) ==
                  QGR_STATUS_OK &&
              mesh_index == 1u,
          "two meshes are stored");
    CHECK(qgr_display_list_set_fill_color(list, 0.25, 0.5, 0.75) ==
              QGR_STATUS_OK &&
              qgr_display_list_draw_image(list, 1u, 0.0, 0.0, 2.0, 2.0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_draw_gradient(list, 0u) == QGR_STATUS_OK &&
              qgr_display_list_draw_mesh(list, 1u) == QGR_STATUS_OK,
          "only the second image, first gradient and second mesh are painted");
    view_b = qgr_display_list_image_at(list, 1u);
    gradient_view = qgr_display_list_gradient_at(list, 0u);
    mesh_view = qgr_display_list_mesh_at(list, 1u);
    memset(&before, 0, sizeof(before));
    before.struct_size = sizeof(before);
    CHECK(qgr_display_list_resource_usage(list, &before) == QGR_STATUS_OK &&
              before.image_count == 2u && before.gradient_count == 2u &&
              before.mesh_count == 2u && before.total_bytes > 214u,
          "usage before compaction counts all stored resources");
    CHECK(qgr_display_list_clone(list, &clone) == QGR_STATUS_OK &&
              clone != NULL,
          "a clone is taken before compaction");
    CHECK(qgr_display_list_compact_resources(NULL) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_compact_resources(empty) == QGR_STATUS_OK,
          "compaction validates input and accepts an empty builder");
    CHECK(qgr_display_list_compact_resources(list) == QGR_STATUS_OK &&
              qgr_display_list_image_count(list) == 1u &&
              qgr_display_list_gradient_count(list) == 1u &&
              qgr_display_list_mesh_count(list) == 1u &&
              qgr_display_list_command_count(list) == 3u,
          "compaction drops unreferenced resources and keeps commands");
    CHECK(qgr_display_list_image_at(list, 0u) == view_b &&
              qgr_display_list_gradient_at(list, 0u) == gradient_view &&
              qgr_display_list_mesh_at(list, 0u) == mesh_view &&
              qgr_display_list_image_at(list, 1u) == NULL &&
              qgr_display_list_gradient_at(list, 1u) == NULL &&
              qgr_display_list_mesh_at(list, 1u) == NULL,
          "surviving resources keep their view pointers at the compacted index");
    CHECK(qgr_display_list_command_at(list, 0u)->kind == QGR_COMMAND_DRAW_IMAGE &&
              qgr_display_list_command_at(list, 0u)->data.image.image_index ==
                  0u &&
              qgr_display_list_command_at(list, 1u)->kind ==
                  QGR_COMMAND_DRAW_GRADIENT &&
              qgr_display_list_command_at(list, 1u)->data.gradient.gradient_index ==
                  0u &&
              qgr_display_list_command_at(list, 2u)->kind ==
                  QGR_COMMAND_DRAW_MESH &&
              qgr_display_list_command_at(list, 2u)->data.mesh.mesh_index == 0u,
          "paint commands are remapped to the compacted indices");
    memset(&after, 0, sizeof(after));
    after.struct_size = sizeof(after);
    CHECK(qgr_display_list_resource_usage(list, &after) == QGR_STATUS_OK &&
              after.image_bytes == 18u && after.gradient_bytes == 64u &&
              after.mesh_bytes == 132u && after.total_bytes == 214u &&
              after.image_count == 1u && after.gradient_count == 1u &&
              after.mesh_count == 1u && after.budget_bytes == before.budget_bytes,
          "usage is recomputed for surviving owned payload bytes");
    CHECK(qgr_display_list_compact_resources(list) == QGR_STATUS_OK &&
              qgr_display_list_image_count(list) == 1u &&
              qgr_display_list_gradient_count(list) == 1u &&
              qgr_display_list_mesh_count(list) == 1u,
          "compaction is idempotent");
    CHECK(qgr_display_list_image_at(clone, 1u) == view_b &&
              qgr_display_list_image_at(clone, 1u)->data[0] == payload_b[0] &&
              qgr_display_list_image_count(clone) == 2u &&
              qgr_display_list_gradient_count(clone) == 2u &&
              qgr_display_list_mesh_count(clone) == 2u,
          "a clone keeps the dropped resources alive after compaction");
    CHECK(qgr_display_list_add_image(list, &image_a, &extra) ==
              QGR_STATUS_OK && extra == 1u &&
              qgr_display_list_draw_image(list, extra, 0.0, 0.0, 2.0, 2.0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_command_count(list) == 4u &&
              qgr_display_list_image_count(list) == 2u,
          "the compacted builder can store new resources again");
    CHECK(qgr_display_list_finish(list) == QGR_STATUS_OK &&
              qgr_display_list_compact_resources(list) ==
                  QGR_STATUS_ERR_FINALIZED,
          "a finished list rejects compaction");
    qgr_display_list_destroy(empty);
    qgr_display_list_destroy(clone);
    qgr_display_list_destroy(list);
}


static void test_glyph_runs(void) {
    QgrDisplayList *list = qgr_display_list_create(), *clone = NULL;
    QgrResourceUsage usage = {0};
    QgrGlyphSegment path[] = {
        {QGR_GLYPH_MOVE, {0,0}}, {QGR_GLYPH_CUBIC, {0,1,1,1,1,0}},
        {QGR_GLYPH_CLOSE, {0}}
    };
    QgrPlacedGlyph glyph = {42, 2, 0, 3, {1,0,0,1,2,3}, 0, 0};
    const QgrGlyphRun *owned, *borrowed;
    const size_t bytes = sizeof(path) + sizeof(glyph);
    uint8_t sample = 0;
    QgrImageResource image = {0};
    uint32_t mode;
    usage.struct_size = sizeof(usage);
    CHECK(list != NULL, "allocate glyph builder");
    if (!list) return;
    CHECK(qgr_display_list_draw_glyphs(list, path, SIZE_MAX, &glyph, 1, 0) ==
              QGR_STATUS_ERR_RESOURCE_LIMIT &&
          qgr_display_list_draw_glyphs(list, path, 3, &glyph, SIZE_MAX, 0) ==
              QGR_STATUS_ERR_RESOURCE_LIMIT, "glyph array arithmetic checked");
    CHECK(qgr_display_list_draw_glyphs(list, path, 3, &glyph, 1, 8) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT, "bad paint mode");
    CHECK(qgr_display_list_draw_glyphs_ex(list, path, 3, &glyph, 1, 0, 2u) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT, "unknown glyph run flags");
    glyph.first_segment = 1;
    glyph.segment_count = 2;
    CHECK(qgr_display_list_draw_glyphs(list, path, 3, &glyph, 1, 0) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT, "span starts inside contour");
    glyph.first_segment = 0;
    glyph.segment_count = SIZE_MAX;
    CHECK(qgr_display_list_draw_glyphs(list, path, 3, &glyph, 1, 0) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT, "bad span length");
    glyph.segment_count = 3;
    path[1].xy[5] = NAN;
    CHECK(qgr_display_list_draw_glyphs_borrowed(list, path, 3, &glyph, 1, 0) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT, "nonfinite cubic endpoint");
    path[1].xy[5] = 0.0;
    glyph.placement.e = INFINITY;
    CHECK(qgr_display_list_draw_glyphs(list, path, 3, &glyph, 1, 0) ==
              QGR_STATUS_ERR_INVALID_ARGUMENT, "nonfinite placement");
    glyph.placement.e = 2.0;
    glyph.advance_1000 = 1000u;
    CHECK(qgr_display_list_set_resource_budget(list, bytes - 1) == QGR_STATUS_OK &&
          qgr_display_list_draw_glyphs(list, path, 3, &glyph, 1, 0) ==
              QGR_STATUS_ERR_RESOURCE_LIMIT &&
          qgr_display_list_command_count(list) == 0u &&
          qgr_display_list_resource_usage(list, &usage) == QGR_STATUS_OK &&
          usage.total_bytes == 0u, "rejected runs leave builder and usage intact");
    CHECK(qgr_display_list_set_resource_budget(list, bytes) == QGR_STATUS_OK &&
          qgr_display_list_draw_glyphs(list, path, 3, &glyph, 1, 0) == QGR_STATUS_OK,
          "exact byte budget");
    for (mode = 0; mode <= QGR_TEXT_CLIP; ++mode) {
        CHECK(qgr_display_list_draw_glyphs_borrowed(list, path, 3, &glyph, 1,
              mode) == QGR_STATUS_OK &&
              qgr_display_list_command_at(list, mode + 1)->data.glyph_run->paint_mode ==
              mode, "borrowed paint mode and no additional payload cost");
    }
    if (qgr_display_list_command_count(list) != 9u) goto cleanup;
    owned = qgr_display_list_command_at(list, 0)->data.glyph_run;
    borrowed = qgr_display_list_command_at(list, 1)->data.glyph_run;
    CHECK(owned->segments != path && owned->glyphs != &glyph &&
          borrowed->segments == path && borrowed->glyphs == &glyph,
          "distinct array ownership contracts");
    CHECK(owned->flags == 0u && owned->glyphs[0].advance_1000 == 1000u,
          "default glyph run keeps flags clear and copies advance metadata");
    {
        QgrDisplayList *flagged = qgr_display_list_create();
        CHECK(flagged != NULL &&
                  qgr_display_list_draw_glyphs_with_font(
                      flagged, path, 3, &glyph, 1, 0,
                      QGR_GLYPH_RUN_FLAG_LEGACY_QUAD, 2048u,
                      UINT64_C(0x123456789ABCDEF0)) ==
                      QGR_STATUS_OK &&
                  qgr_display_list_command_count(flagged) == 1u &&
                  qgr_display_list_command_at(flagged, 0)->data.glyph_run->flags ==
                      QGR_GLYPH_RUN_FLAG_LEGACY_QUAD &&
                  qgr_display_list_command_at(flagged, 0)->data.glyph_run->font_identity ==
                      UINT64_C(0x123456789ABCDEF0) &&
                  qgr_display_list_command_at(flagged, 0)->data.glyph_run->font_size ==
                      2048u,
              "extended run records legacy quad mode and stable font identity");
        QgrPlacedGlyph annotated = glyph;
        annotated.reserved = 0x80000000u;
        CHECK(qgr_display_list_draw_glyphs_ex(flagged, path, 3, &annotated, 1,
                  0, QGR_GLYPH_RUN_FLAG_PROVENANCE) == QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_command_count(flagged) == 1,
              "unknown placement provenance is rejected atomically");
        annotated.reserved = QGR_GLYPH_SUBSTITUTED | QGR_GLYPH_SELF_DRAWN;
        CHECK(qgr_display_list_draw_glyphs_ex(flagged, path, 3, &annotated, 1,
                  0, QGR_GLYPH_RUN_FLAG_PROVENANCE) == QGR_STATUS_OK &&
              qgr_display_list_command_at(flagged, 1)->data.glyph_run->glyphs[0].reserved ==
                  annotated.reserved, "placement provenance survives copying");
        {
            QgrDisplayList *pending = NULL;
            CHECK(qgr_display_list_draw_glyphs_ex(flagged, path, 3, &glyph, 1,
                      QGR_TEXT_FILL, QGR_GLYPH_RUN_FLAG_DEFER_CLIP) ==
                      QGR_STATUS_ERR_INVALID_ARGUMENT &&
                  qgr_display_list_command_count(flagged) == 2,
                  "only clipping runs may defer coverage");
            CHECK(qgr_display_list_draw_glyphs_ex(flagged, path, 3, &glyph, 1,
                      QGR_TEXT_STROKE_CLIP, QGR_GLYPH_RUN_FLAG_DEFER_CLIP) ==
                      QGR_STATUS_OK &&
                  qgr_display_list_draw_glyphs(flagged, path, 3, &glyph, 1,
                      QGR_TEXT_FILL) == QGR_STATUS_OK &&
                  qgr_display_list_finish(flagged) == QGR_STATUS_ERR_STATE_BALANCE,
                  "ordinary text cannot close pending coverage");
            CHECK(qgr_display_list_save_state(flagged) == QGR_STATUS_ERR_STATE_BALANCE &&
                  qgr_display_list_end_path(flagged) == QGR_STATUS_ERR_STATE_BALANCE &&
                  qgr_display_list_command_count(flagged) == 4,
                  "pending text clip rejects non-glyph commands atomically");
            CHECK(qgr_display_list_clone(flagged, &pending) == QGR_STATUS_OK &&
                  qgr_display_list_finish(pending) == QGR_STATUS_ERR_STATE_BALANCE,
                  "unfinished clone inherits the deferred clip");
            CHECK(qgr_display_list_draw_glyphs(flagged, path, 3, &glyph, 1,
                      QGR_TEXT_CLIP) == QGR_STATUS_OK &&
                  qgr_display_list_finish(flagged) == QGR_STATUS_OK,
                  "final clip closes the union");
            qgr_display_list_destroy(flagged);
            CHECK(qgr_display_list_draw_glyphs_borrowed(pending, path, 3, &glyph,
                      1, QGR_TEXT_FILL_STROKE_CLIP) == QGR_STATUS_OK &&
                  qgr_display_list_finish(pending) == QGR_STATUS_OK,
                  "borrowed run closes a clone independently");
            qgr_display_list_destroy(pending);
        }
    }
    image.data = &sample;
    image.size = image.width = image.height = image.color_components = 1;
    image.bits_per_component = 8;
    image.media_type = "gray";
    CHECK(qgr_display_list_set_resource_budget(list, 0) == QGR_STATUS_OK &&
          qgr_display_list_add_image(list, &image, NULL) == QGR_STATUS_OK &&
          qgr_display_list_compact_resources(list) == QGR_STATUS_OK &&
          qgr_display_list_resource_usage(list, &usage) == QGR_STATUS_OK &&
          usage.total_bytes == bytes && usage.image_count == 0u,
          "compaction drops unused image but retains glyph accounting");
    CHECK(qgr_display_list_finish(list) == QGR_STATUS_OK &&
          qgr_display_list_draw_glyphs(list, path, 3, &glyph, 1, 0) ==
              QGR_STATUS_ERR_FINALIZED, "finished glyph list immutable");
    CHECK(qgr_display_list_clone(list, &clone) == QGR_STATUS_OK &&
          qgr_display_list_command_at(clone, 0)->data.glyph_run == owned &&
          qgr_display_list_command_at(clone, 1)->data.glyph_run == borrowed,
          "clone shares immutable run payloads");
    if (clone) {
        qgr_display_list_destroy(list);
        list = NULL;
        CHECK(qgr_display_list_resource_usage(clone, &usage) == QGR_STATUS_OK &&
              usage.total_bytes == bytes && owned->glyphs[0].glyph_id == 42u &&
              borrowed->segments[1].verb == QGR_GLYPH_CUBIC,
              "clone outlives original with correct accounting");
    }
cleanup:
    qgr_display_list_destroy(clone);
    qgr_display_list_destroy(list);
}

static void test_pattern_resources_and_paint(void) {
    QgrDisplayList *content = qgr_display_list_create();
    QgrDisplayList *list = qgr_display_list_create();
    QgrDisplayList *clone = NULL;
    QgrDisplayList *open = qgr_display_list_create();
    QgrDisplayList *open_clone = NULL;
    QgrDisplayList *survivor = qgr_display_list_create();
    QgrDisplayList *budget_list = qgr_display_list_create();
    QgrDisplayList *compact_list = qgr_display_list_create();
    QgrDisplayList *pending_content = qgr_display_list_create();
    QgrDisplayList *borrow_open = qgr_display_list_create();
    QgrImageResource image;
    QgrPatternResource pattern;
    QgrMatrix matrix = {1.0, 0.0, 0.0, 1.0, 2.0, 3.0};
    QgrMatrix paint_matrix = {2.0, 0.0, 0.0, 3.0, 4.0, 5.0};
    QgrResourceUsage usage;
    uint32_t owned = UINT32_MAX, borrowed = UINT32_MAX, unused = UINT32_MAX;
    uint32_t bad = UINT32_MAX, other = UINT32_MAX;
    uint8_t pixel[4] = {10u, 20u, 30u, 40u};
    const QgrPatternResource *stored;
    const QgrDisplayCommand *command;

    CHECK(content != NULL && list != NULL && open != NULL &&
              survivor != NULL && budget_list != NULL &&
              compact_list != NULL && pending_content != NULL &&
              borrow_open != NULL,
          "pattern test lists create");
    if (content == NULL || list == NULL || open == NULL || survivor == NULL ||
        budget_list == NULL || compact_list == NULL ||
        pending_content == NULL || borrow_open == NULL) {
        goto cleanup;
    }
    memset(&image, 0, sizeof(image));
    image.data = pixel;
    image.size = sizeof(pixel);
    image.media_type = "rgba";
    image.width = 1u;
    image.height = 1u;
    image.bits_per_component = 8;
    image.color_components = 4;
    CHECK(qgr_display_list_add_image(content, &image, NULL) == QGR_STATUS_OK &&
              qgr_display_list_draw_image(content, 0u, 0.0, 0.0, 1.0, 1.0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_rect(content, 0.0, 0.0, 8.0, 6.0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_fill(content, QGR_FILL_RULE_NONZERO) ==
                  QGR_STATUS_OK &&
              qgr_display_list_finish(content) == QGR_STATUS_OK,
          "pattern content builds an image plus rect/fill tile");
    memset(&usage, 0, sizeof(usage));
    usage.struct_size = sizeof(usage);
    CHECK(qgr_display_list_resource_usage(content, &usage) == QGR_STATUS_OK &&
              usage.total_bytes == 9u && usage.image_count == 1u,
          "pattern content owns nine payload bytes");

    memset(&pattern, 0, sizeof(pattern));
    pattern.content = content;
    pattern.bbox[0] = 0.0;
    pattern.bbox[1] = 0.0;
    pattern.bbox[2] = 8.0;
    pattern.bbox[3] = 6.0;
    pattern.xstep = 8.0;
    pattern.ystep = 6.0;
    pattern.matrix = matrix;
    pattern.has_matrix = 3;
    pattern.paint_type = QGR_PATTERN_COLORED;
    CHECK(qgr_display_list_pattern_count(list) == 0u &&
              qgr_display_list_pattern_at(list, 0u) == NULL,
          "empty pattern table reads as zero");
    CHECK(qgr_display_list_add_pattern(list, &pattern, &owned) ==
              QGR_STATUS_OK && owned == 0u &&
              qgr_display_list_pattern_count(list) == 1u,
          "owned pattern is indexed zero");
    stored = qgr_display_list_pattern_at(list, owned);
    CHECK(stored != NULL && stored->content != content &&
              stored->content != NULL &&
              qgr_display_list_is_finished(stored->content) &&
              qgr_display_list_command_count(stored->content) == 3u &&
              stored->xstep == 8.0 && stored->ystep == 6.0 &&
              stored->bbox[2] == 8.0 && stored->bbox[3] == 6.0 &&
              same_matrix(&stored->matrix, 1.0, 0.0, 0.0, 1.0, 2.0, 3.0) &&
              stored->has_matrix == 1 &&
              stored->paint_type == QGR_PATTERN_COLORED,
          "owned pattern stores a finished content clone and normalized metadata");
    CHECK(qgr_display_list_image_at(stored->content, 0u) != NULL &&
              qgr_display_list_image_at(stored->content, 0u)->data ==
                  qgr_display_list_image_at(content, 0u)->data &&
              qgr_display_list_image_at(stored->content, 0u)->data != pixel,
          "owned pattern clone shares immutable payloads without aliasing caller bytes");
    CHECK(qgr_display_list_add_pattern_borrowed(list, &pattern, &borrowed) ==
              QGR_STATUS_OK && borrowed == 1u &&
              qgr_display_list_pattern_count(list) == 2u &&
              qgr_display_list_pattern_at(list, borrowed)->content == content,
          "borrowed pattern retains the caller content pointer");
    memset(&usage, 0, sizeof(usage));
    usage.struct_size = sizeof(usage);
    CHECK(qgr_display_list_resource_usage(list, &usage) == QGR_STATUS_OK &&
              usage.pattern_count == 2u && usage.pattern_bytes == 9u &&
              usage.total_bytes == 9u,
          "borrowed pattern counts zero owned bytes");

    CHECK(qgr_display_list_set_fill_color(list, 0.2, 0.4, 0.6) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_fill_alpha(list, 0.5) == QGR_STATUS_OK &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_MULTIPLY) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_transform(list, &paint_matrix) ==
                  QGR_STATUS_OK &&
              qgr_display_list_rect(list, 1.0, 2.0, 3.0, 4.0) ==
                  QGR_STATUS_OK &&
              qgr_display_list_fill_pattern(list, owned,
                                            QGR_FILL_RULE_EVEN_ODD) ==
                  QGR_STATUS_OK,
          "pattern fill appends with current fill state");
    command = qgr_display_list_command_at(list, 1u);
    CHECK(command != NULL && command->kind == QGR_COMMAND_FILL_PATTERN &&
              command->data.pattern.pattern_index == owned &&
              command->data.pattern.rule == QGR_FILL_RULE_EVEN_ODD &&
              command->data.pattern.r == 0.2 &&
              command->data.pattern.g == 0.4 &&
              command->data.pattern.b == 0.6 &&
              command->data.pattern.alpha == 0.5 &&
              command->data.pattern.width == 0.0 &&
              command->data.pattern.blend_mode == QGR_BLEND_MULTIPLY &&
              same_matrix(&command->matrix, 2.0, 0.0, 0.0, 3.0, 4.0, 5.0),
          "fill pattern snapshots colour, alpha, rule, blend and matrix");
    CHECK(qgr_display_list_set_stroke_color(list, 0.7, 0.8, 0.9) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_stroke_alpha(list, 0.25) ==
                  QGR_STATUS_OK &&
              qgr_display_list_set_line_width(list, 2.5) == QGR_STATUS_OK &&
              qgr_display_list_set_blend_mode(list, QGR_BLEND_SCREEN) ==
                  QGR_STATUS_OK &&
              qgr_display_list_stroke_pattern(list, borrowed) ==
                  QGR_STATUS_OK,
          "pattern stroke appends with current stroke state");
    command = qgr_display_list_command_at(list, 2u);
    CHECK(command != NULL && command->kind == QGR_COMMAND_STROKE_PATTERN &&
              command->data.pattern.pattern_index == borrowed &&
              command->data.pattern.rule == 0 &&
              command->data.pattern.r == 0.7 &&
              command->data.pattern.g == 0.8 &&
              command->data.pattern.b == 0.9 &&
              command->data.pattern.alpha == 0.25 &&
              command->data.pattern.width == 2.5 &&
              command->data.pattern.blend_mode == QGR_BLEND_SCREEN,
          "stroke pattern snapshots colour, alpha, width and blend");
    CHECK(qgr_display_list_fill_pattern(list, 2u, 0) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_fill_pattern(list, owned, 7) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_stroke_pattern(list, 2u) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT &&
              qgr_display_list_command_count(list) == 3u,
          "unknown pattern indices and fill rules reject atomically");
    CHECK(qgr_display_list_finish(list) == QGR_STATUS_OK,
          "pattern list finishes");
    CHECK(qgr_display_list_fill_pattern(list, owned, 0) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_stroke_pattern(list, owned) ==
                  QGR_STATUS_ERR_FINALIZED &&
              qgr_display_list_add_pattern(list, &pattern, NULL) ==
                  QGR_STATUS_ERR_FINALIZED,
          "finished pattern list is immutable");

    CHECK(qgr_display_list_clone(list, &clone) == QGR_STATUS_OK &&
              clone != NULL &&
              qgr_display_list_pattern_at(clone, 0u) ==
                  qgr_display_list_pattern_at(list, 0u) &&
              qgr_display_list_pattern_at(clone, 1u) ==
                  qgr_display_list_pattern_at(list, 1u) &&
              qgr_display_list_pattern_at(clone, 0u)->content ==
                  qgr_display_list_pattern_at(list, 0u)->content,
          "clone shares pattern descriptors and content pointers");
    memset(&usage, 0, sizeof(usage));
    usage.struct_size = sizeof(usage);
    CHECK(qgr_display_list_resource_usage(clone, &usage) == QGR_STATUS_OK &&
              usage.pattern_count == 2u && usage.pattern_bytes == 9u,
          "clone reports the same pattern accounting");

    CHECK(qgr_display_list_add_pattern(open, &pattern, &other) ==
                  QGR_STATUS_OK && other == 0u &&
              qgr_display_list_clone(open, &open_clone) == QGR_STATUS_OK &&
              open_clone != NULL,
          "open pattern builder clones");
    CHECK(qgr_display_list_add_pattern(open_clone, &pattern, &other) ==
                  QGR_STATUS_OK && other == 1u &&
              qgr_display_list_pattern_count(open) == 1u &&
              qgr_display_list_pattern_count(open_clone) == 2u &&
              qgr_display_list_pattern_at(open, 0u) ==
                  qgr_display_list_pattern_at(open_clone, 0u),
          "open clone owns an independent pattern table");
    qgr_display_list_destroy(open);
    open = NULL;
    CHECK(qgr_display_list_pattern_at(open_clone, 0u) != NULL &&
              qgr_display_list_pattern_count(open_clone) == 2u,
          "pattern clone outlives its open source");

    qgr_display_list_destroy(list);
    list = NULL;
    CHECK(qgr_display_list_pattern_at(clone, 0u) != NULL &&
              qgr_display_list_command_count(
                  qgr_display_list_pattern_at(clone, 0u)->content) == 3u &&
              qgr_display_list_pattern_at(clone, 1u)->content == content,
          "finished pattern clone keeps owned and borrowed content alive");
    qgr_display_list_destroy(clone);
    clone = NULL;

    CHECK(qgr_display_list_add_pattern(survivor, &pattern, NULL) ==
              QGR_STATUS_OK,
          "owned pattern added before destroying its source");
    qgr_display_list_destroy(content);
    content = NULL;
    stored = qgr_display_list_pattern_at(survivor, 0u);
    CHECK(stored != NULL && stored->content != NULL &&
              qgr_display_list_image_at(stored->content, 0u) != NULL &&
              qgr_display_list_image_at(stored->content, 0u)->data[0] == 10u,
          "owned pattern tile outlives the source content list");
    qgr_display_list_destroy(survivor);
    survivor = NULL;

    content = qgr_display_list_create();
    CHECK(content != NULL &&
              qgr_display_list_add_image(content, &image, NULL) ==
                  QGR_STATUS_OK &&
              qgr_display_list_finish(content) == QGR_STATUS_OK,
          "fresh source content is built for validation and budget checks");
    if (content != NULL) {
        pattern.content = content;
    }

    {
        QgrPatternResource invalid;
        invalid = pattern;
        invalid.content = NULL;
        CHECK(qgr_display_list_add_pattern(budget_list, NULL, &bad) ==
                      QGR_STATUS_ERR_INVALID_ARGUMENT &&
                  qgr_display_list_add_pattern(budget_list, &invalid, &bad) ==
                      QGR_STATUS_ERR_INVALID_ARGUMENT &&
                  bad == UINT32_MAX,
              "pattern rejects NULL descriptor and NULL content");
        invalid = pattern;
        invalid.bbox[2] = invalid.bbox[0];
        CHECK(qgr_display_list_add_pattern(budget_list, &invalid, &bad) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
              "pattern rejects an empty x bounding box");
        invalid = pattern;
        invalid.bbox[1] = NAN;
        CHECK(qgr_display_list_add_pattern(budget_list, &invalid, &bad) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
              "pattern rejects a non-finite bounding box");
        invalid = pattern;
        invalid.xstep = 0.0;
        CHECK(qgr_display_list_add_pattern(budget_list, &invalid, &bad) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
              "pattern rejects a zero x step");
        invalid = pattern;
        invalid.ystep = INFINITY;
        CHECK(qgr_display_list_add_pattern(budget_list, &invalid, &bad) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
              "pattern rejects a non-finite y step");
        invalid = pattern;
        invalid.matrix.e = NAN;
        CHECK(qgr_display_list_add_pattern(budget_list, &invalid, &bad) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
              "pattern rejects a non-finite matrix");
        invalid = pattern;
        invalid.paint_type = 3;
        CHECK(qgr_display_list_add_pattern(budget_list, &invalid, &bad) ==
                  QGR_STATUS_ERR_INVALID_ARGUMENT,
              "pattern rejects an unknown paint type");
        invalid = pattern;
        invalid.xstep = -8.0;
        invalid.ystep = -6.0;
        invalid.has_matrix = 0;
        invalid.paint_type = QGR_PATTERN_UNCOLORED;
        CHECK(qgr_display_list_add_pattern(borrow_open, &invalid, &bad) ==
                      QGR_STATUS_OK &&
                  qgr_display_list_pattern_at(borrow_open, bad)->has_matrix ==
                      0 &&
                  qgr_display_list_pattern_at(borrow_open, bad)->paint_type ==
                      QGR_PATTERN_UNCOLORED,
              "negative steps, absent matrix and uncolored paint are accepted");
    }

    {
        QgrDisplayList *open_content = qgr_display_list_create();
        QgrPatternResource open_pattern;
        QgrDisplayList *owner = qgr_display_list_create();
        QgrDisplayList *borrower = qgr_display_list_create();
        CHECK(open_content != NULL && owner != NULL && borrower != NULL,
              "open-content pattern lists create");
        if (open_content != NULL && owner != NULL && borrower != NULL) {
            memset(&open_pattern, 0, sizeof(open_pattern));
            open_pattern.content = open_content;
            open_pattern.bbox[2] = 1.0;
            open_pattern.bbox[3] = 1.0;
            open_pattern.xstep = 1.0;
            open_pattern.ystep = 1.0;
            open_pattern.matrix.a = 1.0;
            open_pattern.matrix.d = 1.0;
            open_pattern.paint_type = QGR_PATTERN_COLORED;
            CHECK(qgr_display_list_add_pattern(owner, &open_pattern, NULL) ==
                      QGR_STATUS_ERR_INVALID_ARGUMENT,
                  "owned pattern requires finished content");
            CHECK(qgr_display_list_add_pattern_borrowed(
                      borrower, &open_pattern, NULL) == QGR_STATUS_OK,
                  "borrowed pattern may retain open content for later finish");
            CHECK(qgr_display_list_finish(open_content) == QGR_STATUS_OK &&
                      qgr_display_list_finish(borrower) == QGR_STATUS_OK,
                  "borrowed open content can finish before its parent");
        }
        qgr_display_list_destroy(owner);
        qgr_display_list_destroy(borrower);
        qgr_display_list_destroy(open_content);
    }

    if (content != NULL) {
        CHECK(qgr_display_list_set_resource_budget(budget_list, 8u) ==
                      QGR_STATUS_OK &&
                  qgr_display_list_add_pattern(budget_list, &pattern, &bad) ==
                      QGR_STATUS_ERR_RESOURCE_LIMIT &&
                  qgr_display_list_pattern_count(budget_list) == 0u,
              "pattern owned content respects the admission budget");
        CHECK(qgr_display_list_set_resource_budget(budget_list, 9u) ==
                      QGR_STATUS_OK &&
                  qgr_display_list_add_pattern(budget_list, &pattern, &bad) ==
                      QGR_STATUS_OK &&
                  bad == 0u,
              "pattern owned content fits an exact byte budget");
        memset(&usage, 0, sizeof(usage));
        usage.struct_size = sizeof(usage);
        CHECK(qgr_display_list_resource_usage(budget_list, &usage) ==
                      QGR_STATUS_OK &&
                  usage.pattern_count == 1u && usage.pattern_bytes == 9u &&
                  usage.total_bytes == 9u && usage.budget_bytes == 9u,
              "pattern resource usage reports owned bytes and budget");
        CHECK(qgr_display_list_set_resource_budget(budget_list, 8u) ==
                  QGR_STATUS_ERR_RESOURCE_LIMIT,
              "pattern budget cannot be lowered below current owned bytes");

        CHECK(qgr_display_list_add_pattern(compact_list, &pattern, NULL) ==
                      QGR_STATUS_OK &&
                  qgr_display_list_add_pattern(compact_list, &pattern,
                                               &unused) == QGR_STATUS_OK &&
                  unused == 1u &&
                  qgr_display_list_rect(compact_list, 0.0, 0.0, 4.0, 4.0) ==
                      QGR_STATUS_OK &&
                  qgr_display_list_fill_pattern(compact_list, unused, 0) ==
                      QGR_STATUS_OK,
              "two owned pattern resources and one referenced draw");
        CHECK(qgr_display_list_compact_resources(compact_list) ==
                      QGR_STATUS_OK &&
                  qgr_display_list_pattern_count(compact_list) == 1u &&
                  qgr_display_list_command_at(compact_list, 1u)
                          ->data.pattern.pattern_index == 0u,
              "compaction drops the unreferenced pattern and remaps its draw");
        memset(&usage, 0, sizeof(usage));
        usage.struct_size = sizeof(usage);
        CHECK(qgr_display_list_resource_usage(compact_list, &usage) ==
                      QGR_STATUS_OK &&
                  usage.pattern_count == 1u && usage.pattern_bytes == 9u &&
                  usage.total_bytes == 9u,
              "compaction recomputes pattern owned bytes");
        qgr_display_list_destroy(content);
        content = NULL;
    }

cleanup:
    qgr_display_list_destroy(content);
    qgr_display_list_destroy(list);
    qgr_display_list_destroy(clone);
    qgr_display_list_destroy(open);
    qgr_display_list_destroy(open_clone);
    qgr_display_list_destroy(survivor);
    qgr_display_list_destroy(budget_list);
    qgr_display_list_destroy(compact_list);
    qgr_display_list_destroy(pending_content);
    qgr_display_list_destroy(borrow_open);
}

int main(void) {
    test_glyph_runs();
    test_shared_image_resources_and_ownership();
    test_resolved_paints_geometry_and_clip();
    test_borrowed_image_resources_and_lifetime();
    test_gradient_resources_and_draw();
    test_mesh_resources_and_draw();
    test_resource_budget_and_usage();
    test_borrowed_gradient_and_mesh_resources();
    test_soft_mask_scope_markers();
    test_group_scope_markers();
    test_finalization_validation_and_balance();
    test_clone_shared_resources();
    test_compact_unreferenced_resources();
    test_pattern_resources_and_paint();
    if (failures != 0) {
        fprintf(stderr, "display_list_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("display_list_test: %d checks passed\n", checks);
    return 0;
}
