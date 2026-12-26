#include "quirewise/graphics/graphics.h"
#include <stdio.h>
int main(void) {
    QgrGradientStop stops[2] = {{0.0, 0.0, 0.0, 0.0}, {1.0, 1.0, 1.0, 1.0}};
    double rgb[3], t = 0.0;
    if (!qgr_ramp_color(stops, 2u, 0.25, rgb) ||
        !qgr_axial_parameter(0.0,0.0,10.0,0.0,5.0,0.0,0,0,&t)) return 1;
    printf("Quirewise Graphics %s ramp(0.25)=(%.2f,%.2f,%.2f) axial_t=%.2f\n",
           qgr_version_string(), rgb[0], rgb[1], rgb[2], t);
    return rgb[0] == 0.25 && rgb[1] == 0.25 && rgb[2] == 0.25 && t == 0.5 ? 0 : 2;
}
