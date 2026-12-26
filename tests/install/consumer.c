#include "quirewise/graphics/graphics.h"
#include "quirewise/graphics/display_list.h"
#include <stdio.h>
int main(void) {
    QgrGradientStop stop = {0.0, 0.25, 0.5, 0.75};
    double rgb[3], t = 0.0;
    QgrDisplayList *list;
    uint8_t pixel[4] = {1u, 2u, 3u, 4u};
    QgrImageResource image;
    QgrGradientStop gradient_stops[2] = {{0.0, 1.0, 0.0, 0.0}, {1.0, 0.0, 0.0, 1.0}};
    QgrGradientResource gradient = {0};
    QgrGouraudVertex mesh_vertices[3] = {{0.0, 0.0, 1.0, 0.0, 0.0}, {4.0, 0.0, 0.0, 1.0, 0.0}, {0.0, 4.0, 0.0, 0.0, 1.0}};
    QgrMeshTriangle mesh_triangle = {0u, 1u, 2u};
    QgrMeshResource mesh = {mesh_vertices, 3u, &mesh_triangle, 1u};
    QgrResourceUsage usage = {0};
    uint32_t index = 0u, borrowed_index = 0u, gradient_index = 0u, mesh_index = 0u;
    if (qgr_abi_version() != 1u || !qgr_ramp_color(&stop, 1u, 0.0, rgb) || rgb[0] != 0.25) return 1;
    if (!qgr_axial_parameter(0,0,10,0,5,0,0,0,&t) || t != 0.5) return 2;
    list = qgr_display_list_create();
    if (list == NULL) return 3;
    if (qgr_display_list_set_resource_budget(list, 1u << 20) != QGR_STATUS_OK) return 3;
    if (qgr_display_list_begin_soft_mask(list, 1) != QGR_STATUS_OK ||
        qgr_display_list_end_soft_mask(list) != QGR_STATUS_OK) return 3;
    image.data = pixel; image.size = sizeof(pixel);
    image.media_type = "application/octet-stream";
    image.width = 1u; image.height = 1u;
    image.bits_per_component = 8; image.color_components = 4;
    image.mask = NULL; image.mask_size = 0u;
    image.mask_width = 0u; image.mask_height = 0u;
    image.has_decode = 0;
    for (int i = 0; i < 6; ++i) image.decode[i] = 0.0;
    if (qgr_display_list_set_blend_mode(list, QGR_BLEND_MULTIPLY) != QGR_STATUS_OK) return 4;
    if (qgr_display_list_add_image(list, &image, &index) != QGR_STATUS_OK) return 4;
    if (qgr_display_list_add_image_borrowed(list, &image, &borrowed_index) != QGR_STATUS_OK ||
        borrowed_index != 1u || qgr_display_list_image_at(list, borrowed_index)->data != pixel) return 5;
    if (qgr_display_list_draw_image(list, index, 0, 0, 1, 1) != QGR_STATUS_OK) return 5;
    if (qgr_display_list_draw_image(list, borrowed_index, 0, 0, 1, 1) != QGR_STATUS_OK ||
        qgr_display_list_command_at(list, 2u)->data.image.blend_mode != QGR_BLEND_MULTIPLY) return 5;
    gradient.kind = QGR_GRADIENT_AXIAL;
    gradient.x1 = 10.0; gradient.c0[0] = 1.0; gradient.c1[2] = 1.0;
    gradient.exponent = 1.0; gradient.extend1 = 1;
    gradient.stops = gradient_stops; gradient.stop_count = 2u;
    if (qgr_display_list_add_gradient(list, &gradient, &gradient_index) != QGR_STATUS_OK ||
        gradient_index != 0u || qgr_display_list_gradient_count(list) != 1u ||
        qgr_display_list_draw_gradient(list, gradient_index) != QGR_STATUS_OK) return 5;
    if (qgr_display_list_add_mesh(list, &mesh, &mesh_index) != QGR_STATUS_OK ||
        mesh_index != 0u || qgr_display_list_mesh_count(list) != 1u ||
        qgr_display_list_draw_mesh(list, mesh_index) != QGR_STATUS_OK) return 5;
    usage.struct_size = sizeof(usage);
    if (qgr_display_list_resource_usage(list, &usage) != QGR_STATUS_OK ||
        usage.image_count != 2u || usage.gradient_count != 1u ||
        usage.mesh_count != 1u || usage.total_bytes == 0u ||
        usage.total_bytes > usage.budget_bytes ||
        usage.budget_bytes != (1u << 20)) return 5;
    if (qgr_display_list_finish(list) != QGR_STATUS_OK ||
        qgr_display_list_command_count(list) != 6u) return 6;
    qgr_display_list_destroy(list);
    printf("graphics installed C consumer ok: %s\n", qgr_version_string());
    return 0;
}
