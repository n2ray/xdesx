static const char *settings_icon_path(const Panel *p) {
    return p->dark ? "share/xdesx/settings-white.png" : "share/xdesx/settings.png";
}
static gboolean draw_logo(GtkWidget *w,cairo_t *cr,Panel *p) {
    double width=gtk_widget_get_allocated_width(w), size=.85*width, ink=.2*size, edge=ink/2, mid=size/2;
    double gap=(ink+1)/sqrt(2.);
    cairo_translate(cr,(width-size)/2.,(gtk_widget_get_allocated_height(w)-size)/2.);
    GdkRGBA color;
    GtkStyleContext *style=gtk_widget_get_style_context(w);
    gtk_style_context_get_color(style,gtk_style_context_get_state(style),&color);
    gdk_cairo_set_source_rgba(cr,&color);
    cairo_set_line_width(cr,ink);
    cairo_set_line_cap(cr,CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr,edge,edge); cairo_line_to(cr,size-edge,size-edge);
    cairo_move_to(cr,edge,size-edge); cairo_line_to(cr,mid-gap,mid+gap);
    cairo_move_to(cr,mid+gap,mid-gap); cairo_line_to(cr,size-edge,edge); cairo_stroke(cr);
    return FALSE;
}
/* Status artwork shares a 20-unit square centered within each GTK allocation. */
static void status_canvas(GtkWidget *w,cairo_t *cr,Panel *p) {
    double k=p->scale>0 ? p->scale/100. : 1.;
    cairo_translate(cr,(gtk_widget_get_allocated_width(w)-20*k)/2.,
                       (gtk_widget_get_allocated_height(w)-20*k)/2.);
    cairo_scale(cr,k,k);
    GdkRGBA ink;
    GtkStyleContext *style=gtk_widget_get_style_context(w);
    gtk_style_context_get_color(style,gtk_style_context_get_state(style),&ink);
    gdk_cairo_set_source_rgba(cr,&ink);
    cairo_set_line_width(cr,1.5);
    cairo_set_line_cap(cr,CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr,CAIRO_LINE_JOIN_ROUND);
}
static gboolean draw_keyboard(GtkWidget *w,cairo_t *cr,Panel *p) {
    status_canvas(w,cr,p);
    cairo_rectangle(cr,1.4,4,17.2,12);cairo_stroke(cr);
    for(int row=0;row<2;row++) for(int key=0;key<4;key++)
        cairo_rectangle(cr,4+3.5*key,6.3+2.7*row,1.5,1.4);
    cairo_rectangle(cr,5.5,12.3,9,1.4);cairo_fill(cr);
    return FALSE;
}
static gboolean draw_shortcut(GtkWidget *w,cairo_t *cr,Panel *p) {
    status_canvas(w,cr,p);
    if (w==p->clock_art) {
        cairo_arc(cr,10,10,7.4,0,2*G_PI); cairo_stroke(cr);
        cairo_move_to(cr,10,5.5); cairo_line_to(cr,10,10); cairo_line_to(cr,13.2,12);
    } else if (w==p->date_art) {
        cairo_rectangle(cr,2.7,4.2,14.6,12.9);
        cairo_move_to(cr,3,8); cairo_line_to(cr,17,8);
        cairo_move_to(cr,6.6,2.5); cairo_line_to(cr,6.6,5.7);
        cairo_move_to(cr,13.4,2.5); cairo_line_to(cr,13.4,5.7);
    } else {
        cairo_move_to(cr,2,7.5); cairo_line_to(cr,5.5,7.5); cairo_line_to(cr,10,3.8);
        cairo_line_to(cr,10,16.2); cairo_line_to(cr,5.5,12.5); cairo_line_to(cr,2,12.5);
        cairo_close_path(cr); cairo_stroke(cr);
        cairo_arc(cr,9,10,5.2,-.68,.68); cairo_stroke(cr);
        cairo_arc(cr,9,10,8.5,-.68,.68);
    }
    cairo_stroke(cr);
    return FALSE;
}
static gboolean draw_status(GtkWidget *w,cairo_t *cr,Panel *p) {
    status_canvas(w,cr,p);
    if (w == p->power_icon) {
        cairo_rectangle(cr,1.3,5,15,10);cairo_stroke(cr);
        cairo_rectangle(cr,17.5,8,1.6,4);cairo_fill(cr);
        if (p->battery>=0) { cairo_rectangle(cr,3.2,7,11.3*p->battery/100.,6);cairo_fill(cr); }
        if(p->charging) { cairo_set_source_rgb(cr,.38,.42,.48);cairo_move_to(cr,10.5,3.8);cairo_line_to(cr,7.4,10.8);cairo_line_to(cr,11.7,9.3);cairo_line_to(cr,8.6,16.2);cairo_stroke(cr); }
        return FALSE;
    }
    if (g_str_has_prefix(p->network,"Wi-Fi")) {
        for (int i=1;i<=3;i++) {
            cairo_save(cr);
            if (i>p->wifi_bars) cairo_set_source_rgba(cr,.5,.5,.5,.45);
            cairo_arc(cr,10,16,3.9*i,-2.36,-.78); cairo_stroke(cr);
            cairo_restore(cr);
        }
        cairo_arc(cr,10,16,1,0,2*G_PI);cairo_fill(cr);
    } else if (g_str_has_prefix(p->network,"移动")) {
        for(int i=0;i<4;i++) cairo_rectangle(cr,2+i*4.3,13-i*3,2.7,3+i*3);
        cairo_fill(cr);
    } else {
        cairo_rectangle(cr,2,3.4,16,10.4); cairo_move_to(cr,10,14);cairo_line_to(cr,10,17);
        cairo_move_to(cr,6,17);cairo_line_to(cr,14,17);cairo_stroke(cr);
        if(g_str_has_prefix(p->network,"离线")) { cairo_move_to(cr,2,2);cairo_line_to(cr,18,18);cairo_stroke(cr); }
    }
    return FALSE;
}
static void desktop_cursor(Panel *p) {
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    int size=(24*p->scale+50)/100;
    XcursorSetTheme(d,"Xdesx"); XcursorSetDefaultSize(d,size);
    gdk_x11_display_set_cursor_theme(gdk_display_get_default(),"Xdesx",size);
    const char *names[]={"left_ptr","default","arrow","top_left_arrow","xterm","text","top_left_corner","top_right_corner",
        "bottom_left_corner","bottom_right_corner","top_side","bottom_side","left_side","right_side","ew-resize","ns-resize","nesw-resize","nwse-resize",
        "pointer","hand1","hand2","watch","wait","progress","left_ptr_watch","crosshair","cross","col-resize","row-resize",
        "sb_h_double_arrow","sb_v_double_arrow","move","fleur","grab","grabbing","not-allowed","help","copy","alias",NULL};
    // Programs started after a UI size change load their cursors at this size too (libXcursor reads it first)
    char env[16]; snprintf(env,sizeof(env),"%d",size); g_setenv("XCURSOR_SIZE",env,TRUE);
    for(int i=0;names[i];i++) {
        Cursor c=XcursorLibraryLoadCursor(d,names[i]);
        if (!c) continue;
        XFixesChangeCursorByName(d,c,names[i]);
        if (i==0) XDefineCursor(d,DefaultRootWindow(d),c);
        XFreeCursor(d,c);
    }
    XFlush(d);
}
