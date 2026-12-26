#include "quirewise/graphics/graphics.h"
#include "quirewise/graphics/display_list.h"
#include <cstdio>
int main() {
    double rgb[3], t = 0.0;
    if (qgr_abi_version() != 1u || qgr_radial_parameter(0,0,0,0,0,10,5,0,0,0,&t) != 1 || t != 0.5) return 1;
    QgrDisplayList *list = qgr_display_list_create();
    if (list == nullptr || qgr_display_list_set_line_width(list, 2.0) != QGR_STATUS_OK ||
        qgr_display_list_set_blend_mode(list, QGR_BLEND_SCREEN) != QGR_STATUS_OK ||
        qgr_display_list_stroke(list) != QGR_STATUS_OK ||
        qgr_display_list_finish(list) != QGR_STATUS_OK ||
        qgr_display_list_command_count(list) != 1u) return 2;
    qgr_display_list_destroy(list);
    (void)rgb;
    std::printf("graphics installed C++ consumer ok: %s\n", qgr_version_string());
    return 0;
}
