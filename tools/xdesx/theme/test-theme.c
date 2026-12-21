// SPDX-License-Identifier: GPL-3.0-only
#include <gtk/gtk.h>
#include <string.h>
#include "../wm/theme.h"

typedef struct { gboolean dark; int scale; GtkCssProvider *css; char palette[55]; } Panel;
#include "../../../lorie-app/src/main/assets/xdesx/panel-style.h"

int main(void) {
    Panel p = { .scale=100 };
    g_assert_false(read_system_palette(&p,"short"));
    for (int night=0;night<2;night++) {
        p.dark=night;
        p.palette[0]=0;
        char *fallback=desktop_css(&p);
        g_assert_true(read_system_palette(&p,panel_defaults[night]));
        g_assert_false(read_system_palette(&p,panel_defaults[night]));
        char *resolved=desktop_css(&p);
        g_assert_cmpstr(fallback,==,resolved);
        g_free(fallback);
        g_free(resolved);

        char custom[55];
        g_strlcpy(custom,p.palette,sizeof(custom));
        memcpy(custom+36,"012345",6);
        g_assert_true(read_system_palette(&p,custom));
        custom[0]='x';
        g_assert_false(read_system_palette(&p,custom));
        char *css=desktop_css(&p);
        g_assert_nonnull(strstr(css,"@define-color focus_ring #012345;"));
        g_assert_nonnull(strstr(css,night?"#ff9c96":"#b22a34"));
        g_free(css);
        g_assert_cmphex(window_themes[night].active,==,night?0x191e28:0xfafbfd);
        g_assert_cmphex(window_themes[night].edge,==,night?0x859fc6:0x567099);
    }
    puts("PASS GTK palette validation, CSS fallback, same-mode recolor and WM colors");
}
