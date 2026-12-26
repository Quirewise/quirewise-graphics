#include "quirewise/graphics/graphics.h"
#include "quirewise/graphics/display_list.h"
#include <cstdio>
int main() {
    QgrGradientStop stop = {0.0, 0.25, 0.5, 0.75};
    double rgb[3] = {0, 0, 0};
    if (qgr_abi_version() != 1u || !qgr_ramp_color(&stop, 1u, 0.0, rgb) || rgb[2] != 0.75) return 1;
    QgrDisplayList *list = qgr_display_list_create();
    if (list == nullptr || qgr_display_list_move_to(list, 1, 2) != QGR_STATUS_OK ||
        qgr_display_list_fill(list, QGR_FILL_RULE_NONZERO) != QGR_STATUS_OK ||
        qgr_display_list_finish(list) != QGR_STATUS_OK ||
        qgr_display_list_command_count(list) != 2u) return 2;
    qgr_display_list_destroy(list);
    std::printf("graphics C++ consumer ok: %s\n", qgr_version_string());
    return 0;
}
