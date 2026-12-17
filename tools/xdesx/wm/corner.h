#pragma once

/* Sample at pixel centres so title and content meet at the same outline. */
static int corner_inset(int radius,int y) {
    if (y>=radius) return 0;
    int dx=radius,dy=2*(radius-y)-1;
    while (dx && (2*dx-1)*(2*dx-1)+dy*dy>4*radius*radius) --dx;
    return radius-dx;
}
