#include <cairo-xlib.h>

static GdkRGBA wallpaper_color(const char *mode) {
    GdkRGBA color;
    if (mode && mode[0]=='#' && strlen(mode)==7 && gdk_rgba_parse(&color,mode)) return color;
    if (!g_strcmp0(mode,"slate")) return (GdkRGBA){.17,.21,.25,1};
    if (!g_strcmp0(mode,"blue")) return (GdkRGBA){.20,.32,.46,1};
    return (GdkRGBA){.85,.847,.839,1};
}

/* Android 11 already decodes WebP. The host test can use libwebp instead.
 * Never decode both themes or retain a decoded wallpaper in the panel. */
#ifdef __ANDROID__
#include <android/imagedecoder.h>
#elif defined(XDESX_HOST_WEBP)
#include <webp/decode.h>
#endif
static GdkPixbuf *fold_image(gboolean dark,int width,int height) {
    const char *path=dark?"share/xdesx/fold-dark.webp":"share/xdesx/fold-light.webp";
#if defined(__ANDROID__) || defined(XDESX_HOST_WEBP)
    g_autoptr(GMappedFile) file=g_mapped_file_new(path,FALSE,NULL);
    if(!file)return NULL;
    const guint8 *bytes=(const guint8 *)g_mapped_file_get_contents(file);
    gsize length=g_mapped_file_get_length(file);
    GdkPixbuf *pix=NULL;
#ifdef __ANDROID__
    AImageDecoder *dec=NULL;
    if(AImageDecoder_createFromBuffer(bytes,length,&dec)!=ANDROID_IMAGE_DECODER_SUCCESS)return NULL;
    const AImageDecoderHeaderInfo *info=AImageDecoder_getHeaderInfo(dec);
    int w=AImageDecoderHeaderInfo_getWidth(info),h=AImageDecoderHeaderInfo_getHeight(info);
    double sample=MIN(1.,MAX((double)width/w,(double)height/h));
    w=MAX(1,(int)ceil(w*sample));h=MAX(1,(int)ceil(h*sample));
    if(AImageDecoder_setTargetSize(dec,w,h)==ANDROID_IMAGE_DECODER_SUCCESS &&
       AImageDecoder_setAndroidBitmapFormat(dec,ANDROID_BITMAP_FORMAT_RGBA_8888)==ANDROID_IMAGE_DECODER_SUCCESS) {
        pix=gdk_pixbuf_new(GDK_COLORSPACE_RGB,TRUE,8,w,h);
        if(pix && AImageDecoder_decodeImage(dec,gdk_pixbuf_get_pixels(pix),gdk_pixbuf_get_rowstride(pix),
               gdk_pixbuf_get_byte_length(pix))!=ANDROID_IMAGE_DECODER_SUCCESS)g_clear_object(&pix);
    }
    AImageDecoder_delete(dec);
#else
    int w,h;
    if(!WebPGetInfo(bytes,length,&w,&h))return NULL;
    pix=gdk_pixbuf_new(GDK_COLORSPACE_RGB,TRUE,8,w,h);
    if(pix && !WebPDecodeRGBAInto(bytes,length,gdk_pixbuf_get_pixels(pix),gdk_pixbuf_get_byte_length(pix),
                                 gdk_pixbuf_get_rowstride(pix)))g_clear_object(&pix);
#endif
    return pix;
#else
    return gdk_pixbuf_new_from_file(path,NULL);
#endif
}
static gboolean fold_mode(const char *mode) {
    return !mode || !strcmp(mode,"auto") || !strcmp(mode,"light") || !strcmp(mode,"dark");
}
static gboolean photo_mode(const char *mode){
    return mode && (!strcmp(mode,"fit") || !strcmp(mode,"fill"));
}
static void wallpaper_buttons(Panel *p,const char *mode) {
    if(!p->settings || !p->stack)return;
    GtkWidget *page=gtk_stack_get_child_by_name(GTK_STACK(p->stack),"wallpaper");
    if(!page)return;
    GSList *buttons=g_object_get_data(G_OBJECT(page),"wall-buttons");
    for(GSList *i=buttons;i;i=i->next){
        GtkWidget *b=i->data;
        const char *key=g_object_get_data(G_OBJECT(b),"mode");
        gboolean chosen=!strcmp(key,mode?mode:"auto") || (!strcmp(key,"color") && mode && mode[0]=='#');
        GtkStyleContext *style=gtk_widget_get_style_context(b);
        if(chosen)gtk_style_context_add_class(style,"chosen");else gtk_style_context_remove_class(style,"chosen");
        if(!strcmp(key,"forget"))gtk_widget_set_sensitive(b,g_file_test("wallpaper.jpg",G_FILE_TEST_IS_REGULAR));
    }
}
static void wallpaper_error(Panel *p,gboolean failed){
    if(!p->settings || !p->stack)return;
    GtkWidget *status=g_object_get_data(G_OBJECT(p->stack),"wall-error");
    if(status)gtk_widget_set_visible(status,failed);
}
static void wallpaper_paint(cairo_t *cr,int w,int h,const char *mode,GdkPixbuf *image) {
    if(!image || !strcmp(mode,"fit")){
        GdkRGBA color=wallpaper_color(mode);
        gdk_cairo_set_source_rgba(cr,&color);
        cairo_paint(cr);
    }
    if(image){
        double iw=gdk_pixbuf_get_width(image),ih=gdk_pixbuf_get_height(image);
        double scale=!strcmp(mode,"fit")?MIN(w/iw,h/ih):MAX(w/iw,h/ih);
        cairo_translate(cr,(w-iw*scale)/2,(h-ih*scale)/2);
        cairo_scale(cr,scale,scale);
        cairo_rectangle(cr,0,0,iw,ih);cairo_clip(cr);
        gdk_cairo_set_source_pixbuf(cr,image,0,0);
        cairo_pattern_set_extend(cairo_get_source(cr),CAIRO_EXTEND_PAD);
        cairo_set_operator(cr,CAIRO_OPERATOR_SOURCE);
        cairo_paint(cr);
    }
}

// Bound the X upload buffer. A full-size Xlib source surface can leave a
// second wallpaper-sized shared-memory allocation in the Cairo display cache.
static gboolean upload_fold(Display *d,Pixmap pix,int w,int h,GdkPixbuf *image){
    const int rows=MIN(h,64);
    cairo_surface_t *strip=cairo_image_surface_create(CAIRO_FORMAT_RGB24,w,rows);
    cairo_t *cr=cairo_create(strip);
    XImage *upload=XCreateImage(d,DefaultVisual(d,DefaultScreen(d)),24,ZPixmap,0,
        (char *)cairo_image_surface_get_data(strip),w,rows,32,cairo_image_surface_get_stride(strip));
    if(!upload || upload->bits_per_pixel!=32 || upload->red_mask!=0xff0000 ||
       upload->green_mask!=0xff00 || upload->blue_mask!=0xff ||
       cairo_status(cr)!=CAIRO_STATUS_SUCCESS){
        if(upload){upload->data=NULL;XDestroyImage(upload);}
        cairo_destroy(cr);cairo_surface_destroy(strip);
        return FALSE;
    }
    upload->byte_order=G_BYTE_ORDER==G_LITTLE_ENDIAN?LSBFirst:MSBFirst;
    GC gc=XCreateGC(d,pix,0,NULL);
    // Keep a single source pattern throughout, using global image coordinates
    // for the bilinear filter at strip boundaries.
    double iw=gdk_pixbuf_get_width(image),ih=gdk_pixbuf_get_height(image);
    double scale=MAX(w/iw,h/ih);
    gdk_cairo_set_source_pixbuf(cr,image,0,0);
    cairo_pattern_t *source=cairo_get_source(cr);
    cairo_pattern_set_extend(source,CAIRO_EXTEND_PAD);
    for(int y=0;y<h;y+=rows){
        cairo_matrix_t m;
        cairo_matrix_init(&m,1/scale,0,0,1/scale,(iw-w/scale)/2,(ih-h/scale)/2+y/scale);
        cairo_pattern_set_matrix(source,&m);
        cairo_paint(cr);
        cairo_surface_flush(strip);
        XPutImage(d,pix,gc,upload,0,0,0,y,w,MIN(rows,h-y));
    }
    gboolean ok=cairo_status(cr)==CAIRO_STATUS_SUCCESS;
    XFreeGC(d,gc);
    upload->data=NULL; // Cairo owns the strip.
    XDestroyImage(upload);
    cairo_destroy(cr);cairo_surface_destroy(strip);
    return ok;
}
static void install_wallpaper(Panel *p,int w,int h,const char *mode,GdkPixbuf *image) {
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    Window root=DefaultRootWindow(d);
    Pixmap pix=XCreatePixmap(d,root,image?w:1,image?h:1,DefaultDepth(d,DefaultScreen(d)));
    gboolean ok=image && fold_mode(mode) && DefaultDepth(d,DefaultScreen(d))==24 &&
        upload_fold(d,pix,w,h,image);
    if(!ok){
        cairo_surface_t *s=cairo_xlib_surface_create(d,pix,DefaultVisual(d,DefaultScreen(d)),image?w:1,image?h:1);
        cairo_t *cr=cairo_create(s);
        wallpaper_paint(cr,w,h,mode,image);
        ok=cairo_status(cr)==CAIRO_STATUS_SUCCESS;
        cairo_destroy(cr);cairo_surface_destroy(s);
    }
    if(!ok){XFreePixmap(d,pix);wallpaper_error(p,TRUE);return;}
    XChangeProperty(d,root,XInternAtom(d,"_XROOTPMAP_ID",False),XA_PIXMAP,32,PropModeReplace,(unsigned char*)&pix,1);
    XSetWindowBackgroundPixmap(d,root,pix);XClearWindow(d,root);XFlush(d);
    if(p->wallpaper)XFreePixmap(d,p->wallpaper);
    p->wallpaper=pix;p->wallpaper_width=w;p->wallpaper_height=h;
    p->pixmap_width=image?w:1;p->pixmap_height=image?h:1;
    widgets_repaint(p);
    if(p->settings && p->stack){
        GtkWidget *monitor=g_object_get_data(G_OBJECT(p->stack),"monitor");
        if(monitor)gtk_widget_queue_draw(monitor);
    }
}
typedef struct { int w,h; gboolean dark; char mode[12]; } WallpaperJob;
static void decode_wallpaper(GTask *task,gpointer source,gpointer data,GCancellable *cancel){
    WallpaperJob *j=data;
    GdkPixbuf *image=fold_mode(j->mode)?fold_image(j->dark,j->w,j->h):
        gdk_pixbuf_new_from_file_at_scale("wallpaper.jpg",j->w,j->h,TRUE,NULL);
    g_task_return_pointer(task,image,image?g_object_unref:NULL);
}
static void wallpaper_ready(GObject *source,GAsyncResult *result,gpointer data) {
    GTask *task=G_TASK(result);
    if(g_cancellable_is_cancelled(g_task_get_cancellable(task)))return;
    Panel *p=data;
    g_clear_object(&p->wall_request);
    WallpaperJob *j=g_task_get_task_data(task);
    g_autoptr(GdkPixbuf) image=g_task_propagate_pointer(task,NULL);
    if(!image){
        if(!p->wallpaper)install_wallpaper(p,j->w,j->h,"default",NULL);
        wallpaper_error(p,TRUE);
        return;
    }
    install_wallpaper(p,j->w,j->h,j->mode,image);
}
static void cancel_wallpaper(Panel *p) {
    if(p->wall_request)g_cancellable_cancel(p->wall_request);
    g_clear_object(&p->wall_request);
}
static void paint_wallpaper(Panel *p) {
    cancel_timer(&p->wallpaper_timer);
    cancel_wallpaper(p);
    int w=wnck_screen_get_width(p->screen),h=wnck_screen_get_height(p->screen);
    if(w<=0 || h<=0)return;
    g_autofree char *mode=NULL;
    g_file_get_contents("wallpaper-mode",&mode,NULL,NULL);
    if(!mode)mode=g_strdup("auto");
    p->wall_auto=!strcmp(mode,"auto");
    wallpaper_buttons(p,mode);
    wallpaper_error(p,FALSE);
    if(!fold_mode(mode) && !photo_mode(mode)){
        install_wallpaper(p,w,h,mode,NULL);
        return;
    }
    WallpaperJob *j=g_new0(WallpaperJob,1);
    j->w=w;j->h=h;j->dark=!strcmp(mode,"dark") || (p->wall_auto && p->dark);
    g_strlcpy(j->mode,mode,sizeof j->mode);
    p->wall_request=g_cancellable_new();
    GTask *task=g_task_new(NULL,p->wall_request,wallpaper_ready,p);
    g_task_set_task_data(task,j,g_free);
    g_task_run_in_thread(task,decode_wallpaper);
    g_object_unref(task);
}

static gboolean wallpaper_resized(gpointer data) {
    Panel *p=data;
    p->wallpaper_timer=0;
    if (wnck_screen_get_width(p->screen)!=p->wallpaper_width ||
        wnck_screen_get_height(p->screen)!=p->wallpaper_height)
        paint_wallpaper(p);
    return G_SOURCE_REMOVE;
}
// A custom photo can take longer to decode and upload than the panel takes
// to draw. Submit the first panel frame before starting that work.
static gboolean first_dock_draw(GtkWidget *dock,cairo_t *cr,gpointer data) {
    (void)cr;
    Panel *p=data;
    g_signal_handlers_disconnect_by_func(dock,G_CALLBACK(first_dock_draw),p);
    if (!p->wallpaper_timer)
        p->wallpaper_timer=g_idle_add_full(G_PRIORITY_LOW,wallpaper_resized,p,NULL);
    return FALSE;
}
static void start_wallpaper(GtkWidget *dock,Panel *p) {
    gchar *mode=NULL;
    g_file_get_contents("wallpaper-mode",&mode,NULL,NULL);
    gboolean photo=fold_mode(mode) || photo_mode(mode);
    g_free(mode);
    if (photo)
        g_signal_connect_after(dock,"draw",G_CALLBACK(first_dock_draw),p);
    else
        paint_wallpaper(p);
}
// GDK can report both monitor and size changes for a single rotation. Let
// libwnck catch up and decode the image only for the settled dimensions.
static void queue_wallpaper(Panel *p,gboolean new_image) {
    if (new_image) p->wallpaper_width=p->wallpaper_height=0;
    if (p->wallpaper_timer) g_source_remove(p->wallpaper_timer);
    p->wallpaper_timer=g_timeout_add(80,wallpaper_resized,p);
}
static void wallpaper_choice(GtkButton *button,Panel *p){
    const char *mode=g_object_get_data(G_OBJECT(button),"mode");
    char hex[8];
    if(!strcmp(mode,"color")){
        g_autofree char *current=NULL;
        g_file_get_contents("wallpaper-mode",&current,NULL,NULL);
        GdkRGBA rgb=wallpaper_color(current);
        // Keep a reference across the nested loop if the parent closes.
        g_autoptr(GtkWidget) dialog=g_object_ref_sink(gtk_color_chooser_dialog_new(T("自选颜色"),GTK_WINDOW(p->settings)));
        GtkColorChooser *picker=GTK_COLOR_CHOOSER(dialog);
        gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog),TRUE);
        gtk_color_chooser_set_use_alpha(picker,FALSE);
        gtk_color_chooser_set_rgba(picker,&rgb);
        if(run_dialog(GTK_DIALOG(dialog))!=GTK_RESPONSE_OK){
            gtk_widget_destroy(dialog);
            return;
        }
        gtk_color_chooser_get_rgba(picker,&rgb);
        gtk_widget_destroy(dialog);
        g_snprintf(hex,sizeof hex,"#%02x%02x%02x",(unsigned)(255*CLAMP(rgb.red,0.,1.)+.5),
                   (unsigned)(255*CLAMP(rgb.green,0.,1.)+.5),(unsigned)(255*CLAMP(rgb.blue,0.,1.)+.5));
        mode=hex;
    }
    if(!strcmp(mode,"forget")){
        g_autoptr(GtkWidget) d=g_object_ref_sink(gtk_message_dialog_new(GTK_WINDOW(p->settings),
            GTK_DIALOG_DESTROY_WITH_PARENT,GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,"%s",T("仅移除桌面副本，手机原图不受影响。")));
        gtk_dialog_add_buttons(GTK_DIALOG(d),T("取消"),GTK_RESPONSE_CANCEL,T("删除"),GTK_RESPONSE_ACCEPT,NULL);
        int result=run_dialog(GTK_DIALOG(d));gtk_widget_destroy(d);
        if(result!=GTK_RESPONSE_ACCEPT)return;
        if(unlink("wallpaper.jpg")){wallpaper_error(p,TRUE);return;}
        g_autofree char *old=NULL;g_file_get_contents("wallpaper-mode",&old,NULL,NULL);
        if(!photo_mode(old)){wallpaper_buttons(p,old);return;}
        mode="auto";
    }
    if(!strcmp(mode,"pick")) {action("wallpaper-pick");return;}
    if((!strcmp(mode,"fit")||!strcmp(mode,"fill")) && !g_file_test("wallpaper.jpg",G_FILE_TEST_IS_REGULAR)){
        action("wallpaper-pick");return;
    }
    if(g_file_set_contents("wallpaper-mode",mode,-1,NULL)) paint_wallpaper(p);
}
static GtkWidget *settings_card(GtkWidget *);
static void wallpaper_controls(GtkWidget *page,Panel *p){
    const char *names[]={T("跟随系统"),T("浅色"),T("深色"),T("默认灰"),T("石墨"),T("海蓝"),T("自选颜色"),
                         T("从手机选择图片…"),T("适应"),T("填满"),T("移除本地壁纸副本")};
    const char *modes[]={"auto","light","dark","default","slate","blue","color","pick","fit","fill","forget"};
    GtkWidget *row=NULL,*card=NULL;
    GSList *buttons=NULL;
    for(guint i=0;i<G_N_ELEMENTS(modes);i++){
        if(i==0 || i==3 || i==7) {
            card=settings_card(page);
            g_autofree char *heading=g_strdup_printf("%s · %s",T("默认壁纸"),T("折光"));
            GtkWidget *title=gtk_label_new(i==0?heading:i==3?T("纯色背景"):T("我的图片"));
            gtk_label_set_xalign(GTK_LABEL(title),0);
            gtk_style_context_add_class(gtk_widget_get_style_context(title),"card-title");
            gtk_box_pack_start(GTK_BOX(card),title,FALSE,FALSE,0);
        }
        if(!i || i==3 || i==7 || i==10){
            row=gtk_flow_box_new();
            gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(row),GTK_SELECTION_NONE);
            gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(row),1);
            gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(row),4);
            gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(row),6);
            gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(row),4);
            gtk_box_pack_start(GTK_BOX(card),row,FALSE,FALSE,0);
        }
        GtkWidget *b=gtk_button_new_with_label(names[i]);
        g_object_set_data(G_OBJECT(b),"mode",(gpointer)modes[i]);
        g_signal_connect(b,"clicked",G_CALLBACK(wallpaper_choice),p);
        gtk_widget_set_halign(b,GTK_ALIGN_START);
        gtk_flow_box_insert(GTK_FLOW_BOX(row),b,-1);
        buttons=g_slist_prepend(buttons,b);
    }
    g_object_set_data_full(G_OBJECT(page),"wall-buttons",buttons,(GDestroyNotify)g_slist_free);
    GtkWidget *error=gtk_label_new(T("未能读取壁纸，已保留原背景"));
    gtk_widget_set_no_show_all(error,TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(error),TRUE);
    gtk_box_pack_start(GTK_BOX(page),error,FALSE,FALSE,0);
    g_object_set_data(G_OBJECT(p->stack),"wall-error",error);
    g_autofree char *mode=NULL;
    g_file_get_contents("wallpaper-mode",&mode,NULL,NULL);
    wallpaper_buttons(p,mode);
    GtkWidget *heading=gtk_label_new(T("桌面小组件"));
    gtk_label_set_xalign(GTK_LABEL(heading),0);
    gtk_style_context_add_class(gtk_widget_get_style_context(heading),"card-title");
    gtk_box_pack_start(GTK_BOX(page),heading,FALSE,FALSE,0);
}
