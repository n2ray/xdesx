/* Independent desktop client, below app windows. Draw only when the panel's
 * Android-formatted time or media controls change. Moving never repaints the root pixmap. */
static void clock_line(cairo_t *cr, GtkWidget *w,const char *s,int size,int y) {
    PangoLayout *layout=gtk_widget_create_pango_layout(w,s);
    PangoFontDescription *font=pango_font_description_new();
    pango_font_description_set_absolute_size(font,size*PANGO_SCALE);
    pango_layout_set_font_description(layout,font);
    pango_font_description_free(font);
    int width,height;
    pango_layout_get_pixel_size(layout,&width,&height);
    double scale=MIN(1.,(gtk_widget_get_allocated_width(w)-12.)/MAX(1,width));
    cairo_save(cr);
    cairo_translate(cr,(gtk_widget_get_allocated_width(w)-scale*width)/2,y-scale*height/2);
    cairo_scale(cr,scale,scale);
    pango_cairo_show_layout(cr,layout);
    cairo_restore(cr);
    g_object_unref(layout);
}
static gboolean clock_draw(GtkWidget *w,cairo_t *cr,Panel *p) {
    cairo_set_source_rgb(cr,.09,.13,.20);
    cairo_paint(cr);
    cairo_set_source_rgb(cr,1,1,1);
    int media=p->media_state;
    int h=p->clock_face;
    if(p->flags&DESK_MUSIC){
        int width=gtk_widget_get_allocated_width(w),row=p->clock_height-h;
        if(h){
            cairo_set_source_rgb(cr,.32,.38,.48);
            cairo_rectangle(cr,10,h,MAX(1,width-20),1);
            cairo_fill(cr);
        }
        cairo_set_source_rgb(cr,1,1,1);
        if(media<=0){
            clock_line(cr,w,media<0?T("允许通知访问"):T("暂无媒体播放"),MAX(1,row*.26),h+row/2);
        }else{
            for(int i=0;i<3;i++){
                int bit=i==0?4:i==1?16:8;
                cairo_save(cr);
                cairo_translate(cr,width*(i+.5)/3,h+row*.5);
                cairo_scale(cr,(i==0?-1:1)*row/48.,row/48.);
                cairo_set_source_rgba(cr,1,1,1,media&bit?1:.35);
                if(i==1 && (media&2)){
                    cairo_rectangle(cr,-6,-7,4,14);cairo_rectangle(cr,2,-7,4,14);
                }else{
                    cairo_move_to(cr,-6,-7);cairo_line_to(cr,5,0);cairo_line_to(cr,-6,7);
                    cairo_close_path(cr);
                    if(i!=1)cairo_rectangle(cr,5,-7,2,14);
                }
                cairo_fill(cr);
                cairo_restore(cr);
            }
        }
    }
    if(!h)return TRUE;
    cairo_set_source_rgb(cr,1,1,1);
    const char *time=gtk_label_get_text(GTK_LABEL(p->clock_label));
    clock_line(cr,w,time,MAX(1,h*.58),h*.37);
    clock_line(cr,w,gtk_label_get_text(GTK_LABEL(p->date_label)),MAX(1,h*.15),h*.79);
    return TRUE;
}
static GdkRectangle clock_bounds(Panel *p){
    GdkRectangle area=dock_geometry();
    int bar=PANEL_TOP*MAX(100,p->scale)/100;
    int margin=MIN(10*p->scale/100,MAX(0,(area.height-bar)/8));
    area.x+=margin;area.y+=bar+margin;
    area.width=MAX(0,area.width-p->clock_width-2*margin);
    area.height=MAX(0,area.height-bar-p->clock_height-2*margin);
    return area;
}
static void clock_place(Panel *p){
    GdkRectangle r=p->clock_area;
    gtk_window_move(GTK_WINDOW(p->clock_window),r.x+lround(r.width*p->clock_x),r.y+lround(r.height*p->clock_y));
}
static gboolean clock_press(GtkWidget *w,GdkEventButton *e,Panel *p){
    if(e->button==3){
        settings_open(NULL,p);
        gtk_stack_set_visible_child_name(GTK_STACK(p->stack),"wallpaper");
        return TRUE;
    }
    if(e->button!=1)return FALSE;
    p->clock_drag=TRUE;p->clock_moved=FALSE;
    p->drag_x=e->x;p->drag_y=e->y;
    return TRUE;
}
static gboolean clock_motion(GtkWidget *w,GdkEventMotion *e,Panel *p){
    if(!p->clock_drag || (p->flags&DESK_LOCK) || !(e->state&GDK_BUTTON1_MASK))return FALSE;
    if(!p->clock_moved && fabs(e->x-p->drag_x)+fabs(e->y-p->drag_y)<5)return TRUE;
    p->clock_moved=TRUE;
    GdkRectangle r=p->clock_area;
    p->clock_x=CLAMP((e->x_root-p->drag_x-r.x)/MAX(1,r.width),0.,1.);
    p->clock_y=CLAMP((e->y_root-p->drag_y-r.y)/MAX(1,r.height),0.,1.);
    gtk_window_move(GTK_WINDOW(w),r.x+lround(p->clock_x*r.width),r.y+lround(p->clock_y*r.height));
    return TRUE;
}
static gboolean clock_release(GtkWidget *w,GdkEventButton *e,Panel *p){
    if(e->button!=1 || !p->clock_drag)return FALSE;
    p->clock_drag=FALSE;
    if(p->clock_moved)save_desktop_options(p);
    else if((p->flags&DESK_MUSIC) && e->y>=p->clock_face){
        if(p->media_state<0)action("notify-access");
        else if(p->media_state>0){
            int index=CLAMP((int)(3*e->x/p->clock_width),0,2);
            if(p->media_state&(index==0?4:index==1?16:8))
                action(index==0?"music-prev":index==1?"music-toggle":"music-next");
        }
    }else gtk_button_clicked(GTK_BUTTON(p->status));
    return TRUE;
}
static void clock_layout(Panel *p){
    p->clock_drag=FALSE;
    if(!(p->flags&(DESK_CLOCK|DESK_MUSIC))){
        if(p->clock_window)gtk_widget_destroy(p->clock_window);
        p->clock_window=NULL;
        return;
    }
    if(!p->clock_window){
        GtkWidget *w=p->clock_window=gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_type_hint(GTK_WINDOW(w),GDK_WINDOW_TYPE_HINT_DESKTOP);
        gtk_window_set_skip_taskbar_hint(GTK_WINDOW(w),TRUE);
        gtk_window_set_skip_pager_hint(GTK_WINDOW(w),TRUE);
        gtk_window_set_accept_focus(GTK_WINDOW(w),FALSE);
        gtk_window_set_focus_on_map(GTK_WINDOW(w),FALSE);
        gtk_window_set_decorated(GTK_WINDOW(w),FALSE);
        gtk_window_set_deletable(GTK_WINDOW(w),FALSE);
        gtk_widget_add_events(w,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK|GDK_BUTTON1_MOTION_MASK);
        g_signal_connect(w,"draw",G_CALLBACK(clock_draw),p);
        g_signal_connect(w,"button-press-event",G_CALLBACK(clock_press),p);
        g_signal_connect(w,"motion-notify-event",G_CALLBACK(clock_motion),p);
        g_signal_connect(w,"button-release-event",G_CALLBACK(clock_release),p);
    }
    GtkWindow *w=GTK_WINDOW(p->clock_window);
    gtk_window_set_title(w,T("桌面小组件"));
    GdkRectangle area=dock_geometry();
    int scale=MAX(100,p->scale);
    int face=(p->flags&DESK_CLOCK)?(p->flags&DESK_COMPACT?68:104):0;
    int music=(p->flags&DESK_MUSIC)?48:0;
    int height=MIN((face+music)*scale/100,MAX(1,area.height-(PANEL_TOP+20)*scale/100));
    p->clock_width=MIN(MAX(1,area.width-20*scale/100),(face==68?150:198)*scale/100);
    p->clock_height=height;
    p->clock_face=height*face/(face+music);
    p->clock_area=clock_bounds(p);
    gtk_window_resize(w,p->clock_width,height);
    clock_place(p);
    gtk_widget_show(p->clock_window);
    gtk_widget_queue_draw(p->clock_window);
}
static void clock_home(GtkButton *button,Panel *p){
    p->clock_x=.91;p->clock_y=.08;
    if(p->clock_window)clock_place(p);
    save_desktop_options(p);
}
