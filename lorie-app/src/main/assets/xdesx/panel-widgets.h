#include <errno.h>
/* One desktop window per bound Android widget. Coordinates stay local to X11.
 * The private controller socket carries only provider pixels, never the phone display. */
#include <cairo-xlib.h>
typedef struct {
    Panel *panel;
    GtkWidget *window;
    cairo_surface_t *image;
    int id,cols,rows,preferred_x,preferred_y;
    GdkRectangle slot;
    double start_x,start_y,offset_x,offset_y;
    gboolean pressed,moving;
    guint wheel_timer;
    double wheel;
    int wheel_x,wheel_y;
} AndroidTile;

struct WidgetBoard {
    AndroidTile items[12];
    int count,cell;
    GdkRectangle area;
    guint watch;
    guint32 header[3];
    int used;
    cairo_surface_t *incoming;
};
static gboolean tile_draw(GtkWidget *w,cairo_t *cr,AndroidTile *t) {
    Panel *p=t->panel;
    if(p->wallpaper){
        Display *d=GDK_DISPLAY_XDISPLAY(gtk_widget_get_display(w));
        cairo_surface_t *wall=cairo_xlib_surface_create(d,p->wallpaper,DefaultVisual(d,DefaultScreen(d)),
                                                       p->pixmap_width,p->pixmap_height);
        cairo_set_source_surface(cr,wall,-t->slot.x,-t->slot.y);
        cairo_pattern_set_extend(cairo_get_source(cr),CAIRO_EXTEND_REPEAT);
        cairo_paint(cr);
        cairo_surface_destroy(wall);
    }
    cairo_scale(cr,(double)t->slot.width/cairo_image_surface_get_width(t->image),
                   (double)t->slot.height/cairo_image_surface_get_height(t->image));
    cairo_set_source_surface(cr,t->image,0,0);
    cairo_paint(cr);
    return TRUE;
}
static void widgets_repaint(Panel *p) {
    if(p->board)for(int i=0;i<p->board->count;i++)gtk_widget_queue_draw(p->board->items[i].window);
}
// A span pays only its internal gaps. Spread the remaining travel between
// anchors, not into the image: Android's pixels and hit bounds keep their size.
typedef struct { int size,travel,steps; } TileAxis;
static TileAxis tile_axis(int length,int cell,int span) {
    int size=span*cell-MAX(1,cell/10),travel=length-size;
    return (TileAxis){size,travel,travel<0?-1:travel/cell};
}
static int tile_origin(TileAxis a,int index) {
    if(!a.steps)return a.travel/2;
    return (int)(((gint64)index*a.travel+a.steps/2)/a.steps);
}
static int tile_index(TileAxis a,double offset) {
    if(a.steps<=0)return 0;
    return lround(CLAMP(offset,0,a.travel)*a.steps/a.travel);
}
static gboolean tile_place(WidgetBoard *b,AndroidTile *tile,int before,int x,int y) {
    TileAxis ax=tile_axis(b->area.width,b->cell,tile->cols);
    TileAxis ay=tile_axis(b->area.height,b->cell,tile->rows);
    int nx=ax.steps,ny=ay.steps;
    if(nx<0 || ny<0)return FALSE;
    x=CLAMP(x,0,nx);y=CLAMP(y,0,ny);
    int best=G_MAXINT;
    GdkRectangle s={0,0,ax.size,ay.size};
    for(int row=0;row<=ny;row++)for(int col=0;col<=nx;col++){
        int score=(row-y)*(row-y)+(col-x)*(col-x);
        if(score>=best)continue;
        s.x=b->area.x+tile_origin(ax,col);s.y=b->area.y+tile_origin(ay,row);
        int j=0;
        for(;j<before;j++)if(&b->items[j]!=tile && gdk_rectangle_intersect(&s,&b->items[j].slot,NULL))break;
        if(j==before){tile->slot=s;best=score;if(!score)return TRUE;}
    }
    return best!=G_MAXINT;
}
static void tile_apply(AndroidTile *t) {
    gtk_window_move(GTK_WINDOW(t->window),t->slot.x,t->slot.y);
    gtk_window_resize(GTK_WINDOW(t->window),t->slot.width,t->slot.height);
    gtk_widget_show(t->window);
    gtk_widget_queue_draw(t->window);
}
static void widgets_layout(Panel *p) {
    WidgetBoard *b=p->board;
    if(!b || !b->count)return;
    b->area=dock_geometry();
    int scale=MAX(100,p->scale),margin=MAX(2,12*scale/100),top=(PANEL_TOP*scale+50)/100;
    b->area.x+=margin;b->area.y+=top+margin;
    b->area.width-=2*margin;b->area.height-=top+2*margin;
    // Keep saved coordinates intact when temporarily fitting a smaller output.
    for(b->cell=80*scale/100;b->cell>=2;b->cell=MAX(1,b->cell*9/10)){
        int i=0;
        for(;i<b->count;i++){
            AndroidTile *t=&b->items[i];
            if(!tile_place(b,t,i,t->preferred_x,t->preferred_y))break;
        }
        if(i==b->count)break;
    }
    for(int i=0;i<b->count;i++){
        AndroidTile *t=&b->items[i];
        t->pressed=FALSE;
        if(b->cell>=2)tile_apply(t);else gtk_widget_hide(t->window);
    }
}
// Both the physical wheel and two-finger scrolling reach X11 here. Batch
// smooth motion for one frame; never issue a click or start a desktop drag.
static gboolean tile_flush(gpointer data) {
    AndroidTile *t=data;
    t->wheel_timer=0;
    int units=lround(CLAMP(t->wheel,-8.,8.)*1000);
    t->wheel=CLAMP(t->wheel,-8.,8.)-units/1000.;
    if(units){
        char op[96];
        g_snprintf(op,sizeof op,"widgets-scroll-%d-%d-%d-%s-%d",t->id,t->wheel_x,t->wheel_y,
                   units>0?"down":"up",abs(units));
        action(op);
    }
    return G_SOURCE_REMOVE;
}
static gboolean tile_scroll(GtkWidget *w,GdkEventScroll *e,AndroidTile *t) {
    double delta=0;
    if(e->direction==GDK_SCROLL_SMOOTH)delta=e->delta_y;
    else if(e->direction==GDK_SCROLL_UP)delta=-1;
    else if(e->direction==GDK_SCROLL_DOWN)delta=1;
    if(!isfinite(delta) || !delta || t->pressed || !t->slot.width || !t->slot.height)return FALSE;
    t->wheel_x=(int)CLAMP(e->x*10000/t->slot.width,0,9999);
    t->wheel_y=(int)CLAMP(e->y*10000/t->slot.height,0,9999);
    t->wheel+=delta;
    if(!t->wheel_timer)t->wheel_timer=g_timeout_add(16,tile_flush,t);
    return TRUE;
}
static gboolean tile_press(GtkWidget *w,GdkEventButton *e,AndroidTile *t) {
    if(e->button==3){picker_open(t->panel,t->id);return TRUE;}
    if(e->button!=1)return FALSE;
    t->pressed=TRUE;t->moving=FALSE;
    t->start_x=e->x_root;t->start_y=e->y_root;t->offset_x=e->x;t->offset_y=e->y;
    return TRUE;
}
static gboolean tile_motion(GtkWidget *w,GdkEventMotion *e,AndroidTile *t) {
    if(!t->pressed || !(e->state&GDK_BUTTON1_MASK))return FALSE;
    if(!t->moving && fabs(e->x_root-t->start_x)+fabs(e->y_root-t->start_y)<6)return TRUE;
    t->moving=TRUE;
    if(t->panel->flags&DESK_LOCK)return TRUE;
    WidgetBoard *b=t->panel->board;
    int x=tile_index(tile_axis(b->area.width,b->cell,t->cols),e->x_root-t->offset_x-b->area.x);
    int y=tile_index(tile_axis(b->area.height,b->cell,t->rows),e->y_root-t->offset_y-b->area.y);
    GdkRectangle old=t->slot;
    if(tile_place(b,t,b->count,x,y) && (old.x!=t->slot.x || old.y!=t->slot.y))tile_apply(t);
    return TRUE;
}
static gboolean tile_release(GtkWidget *w,GdkEventButton *e,AndroidTile *t) {
    if(e->button!=1 || !t->pressed)return FALSE;
    t->pressed=FALSE;
    WidgetBoard *b=t->panel->board;
    if(t->moving){
        if(t->panel->flags&DESK_LOCK)return TRUE;
        t->preferred_x=tile_index(tile_axis(b->area.width,b->cell,t->cols),t->slot.x-b->area.x);
        t->preferred_y=tile_index(tile_axis(b->area.height,b->cell,t->rows),t->slot.y-b->area.y);
        char path[64],pos[48];
        g_snprintf(path,sizeof path,"config/widget-%d",t->id);
        g_snprintf(pos,sizeof pos,"%d %d",t->preferred_x,t->preferred_y);
        g_file_set_contents(path,pos,-1,NULL);
    }else if(e->x>=0 && e->y>=0 && e->x<t->slot.width && e->y<t->slot.height){
        char op[80];
        g_snprintf(op,sizeof op,"widgets-tap-%d-%d-%d",t->id,(int)(10000*e->x/t->slot.width),(int)(10000*e->y/t->slot.height));
        action(op);
    }
    return TRUE;
}
static void widget_count(Panel *p,int visible) {
    GtkButton *button=p->stack?g_object_get_data(G_OBJECT(p->stack),"widget-management"):NULL;
    if(!button)return;
    g_autofree char *text=g_strdup_printf("%s (%d)",T("管理小组件"),visible);
    gtk_button_set_label(button,text);
}
static void widgets_reset(WidgetBoard *b) {
    if(b->count)widget_count(b->items[0].panel,0);
    for(int i=0;i<b->count;i++){
        if(b->items[i].wheel_timer)g_source_remove(b->items[i].wheel_timer);
        gtk_widget_destroy(b->items[i].window);
        cairo_surface_destroy(b->items[i].image);
    }
    b->count=0;
}
static void widgets_close(Panel *p) {
    WidgetBoard *b=p->board;
    if(!b)return;
    if(b->watch)g_source_remove(b->watch);
    if(b->incoming)cairo_surface_destroy(b->incoming);
    widgets_reset(b);
    g_clear_pointer(&p->board,g_free);
}
static gboolean tile_update(Panel *p,int id,cairo_surface_t *frame) {
    WidgetBoard *b=p->board;
    int i=0;
    while(i<b->count && b->items[i].id!=id)i++;
    if(i>=G_N_ELEMENTS(b->items))return FALSE;
    AndroidTile *t=&b->items[i];
    if(i<b->count){
        cairo_surface_destroy(t->image);t->image=frame;
        gtk_widget_queue_draw(t->window);
        return TRUE;
    }
    b->count++;
    *t=(AndroidTile){.panel=p,.id=id,.image=frame,.preferred_x=G_MAXINT};
    t->cols=(cairo_image_surface_get_width(frame)/2+8)/80;
    t->rows=(cairo_image_surface_get_height(frame)/2+8)/80;
    char path[64];
    g_snprintf(path,sizeof path,"config/widget-%d",id);
    g_autofree char *pos=NULL;
    int x,y;
    if(g_file_get_contents(path,&pos,NULL,NULL) && sscanf(pos,"%d %d",&x,&y)==2){
        t->preferred_x=x;t->preferred_y=y;
    }
    GtkWidget *w=t->window=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(w),T("桌面小组件"));
    gtk_window_set_type_hint(GTK_WINDOW(w),GDK_WINDOW_TYPE_HINT_DESKTOP);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(w),TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(w),TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(w),FALSE);
    gtk_window_set_focus_on_map(GTK_WINDOW(w),FALSE);
    gtk_window_set_decorated(GTK_WINDOW(w),FALSE);
    gtk_window_set_deletable(GTK_WINDOW(w),FALSE);
    gtk_widget_add_events(w,GDK_BUTTON_PRESS_MASK|GDK_BUTTON_RELEASE_MASK|GDK_BUTTON1_MOTION_MASK|GDK_SCROLL_MASK|GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(w,"scroll-event",G_CALLBACK(tile_scroll),t);
    g_signal_connect(w,"draw",G_CALLBACK(tile_draw),t);
    g_signal_connect(w,"button-press-event",G_CALLBACK(tile_press),t);
    g_signal_connect(w,"motion-notify-event",G_CALLBACK(tile_motion),t);
    g_signal_connect(w,"button-release-event",G_CALLBACK(tile_release),t);
    widgets_layout(p);
    widget_count(p,b->count);
    return TRUE;
}
// Big-endian id, width, height followed by premultiplied RGBA. Consume at most one
// frame per main-loop turn. An incomplete frame never replaces a visible one.
static gboolean widgets_read(GIOChannel *io,GIOCondition condition,gpointer data) {
    Panel *p=data;
    WidgetBoard *b=p->board;
    int fd=g_io_channel_unix_get_fd(io);
    while(!(condition&(G_IO_ERR|G_IO_NVAL))){
        guchar *buf=b->incoming?cairo_image_surface_get_data(b->incoming):(guchar*)b->header;
        int size=b->incoming?cairo_image_surface_get_stride(b->incoming)*cairo_image_surface_get_height(b->incoming):12;
        int n=recv(fd,buf+b->used,size-b->used,MSG_DONTWAIT);
        if(n<0 && (errno==EAGAIN || errno==EINTR))return G_SOURCE_CONTINUE;
        if(n<=0)break;
        b->used+=n;
        if(b->used<size)continue;
        b->used=0;
        int id=GUINT32_FROM_BE(b->header[0]);
        if(!b->incoming){
            int w=GUINT32_FROM_BE(b->header[1]),h=GUINT32_FROM_BE(b->header[2]);
            if(!id && !w && !h){widgets_reset(b);return G_SOURCE_CONTINUE;}
            if(id<=0 || w<144 || h<144 || w>944 || h>944 || (w+16)%160 || (h+16)%160)break;
            b->incoming=cairo_image_surface_create(CAIRO_FORMAT_ARGB32,w,h);
            if(cairo_surface_status(b->incoming)!=CAIRO_STATUS_SUCCESS)break;
        }else{
            for(int i=0;i<size;i+=4){guchar red=buf[i];buf[i]=buf[i+2];buf[i+2]=red;}
            cairo_surface_mark_dirty(b->incoming);
            if(!tile_update(p,id,b->incoming))break;
            b->incoming=NULL;
            return G_SOURCE_CONTINUE;
        }
    }
    b->watch=0;
    widgets_close(p);
    return G_SOURCE_REMOVE;
}
static void widgets_connect(Panel *p) {
    widgets_close(p);
    int fd=menu_connect_flags(SOCK_NONBLOCK);
    if(fd<0)return;
    const char request[]="widgets-v1\n";
    if(send(fd,request,sizeof request-1,MSG_NOSIGNAL)!=sizeof request-1){close(fd);return;}
    GIOChannel *io=g_io_channel_unix_new(fd);
    g_io_channel_set_close_on_unref(io,TRUE);
    p->board=g_new0(WidgetBoard,1);
    p->board->watch=g_io_add_watch(io,G_IO_IN|G_IO_ERR|G_IO_NVAL|G_IO_HUP,widgets_read,p);
    g_io_channel_unref(io);
}
