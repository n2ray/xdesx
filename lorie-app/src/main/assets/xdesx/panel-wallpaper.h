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
static const char *wall_titles[]={"跟随系统","折光 · 浅色","折光 · 深色"};
static const char *wall_modes[]={"auto","light","dark"};
static const char *wall_tones[]={"#d9d9d7","#c5d9ec","#eadbc6","#a9c7bd","#32619b","#175755","#283343","#000000"};
static const char *wall_names[]={"浅灰","雾蓝","暖砂","青瓷","海蓝","松石","石墨","纯黑"};
static gboolean wall_hex(const char *text,char out[8]) {
    if(*text=='#')text++;
    if(strlen(text)!=6 || strspn(text,"0123456789abcdefABCDEF")!=6)return FALSE;
    out[0]='#';
    for(int i=0;i<6;i++)out[i+1]=g_ascii_tolower(text[i]);
    out[7]=0;
    return TRUE;
}
static void wall_rgb(GdkRGBA rgb,char hex[8]){
    g_snprintf(hex,8,"#%02x%02x%02x",(unsigned)(255*CLAMP(rgb.red,0.,1.)+.5),
               (unsigned)(255*CLAMP(rgb.green,0.,1.)+.5),(unsigned)(255*CLAMP(rgb.blue,0.,1.)+.5));
}
static void wallpaper_buttons(Panel *p,const char *mode) {
    if(!p->settings || !p->stack)return;
    GtkWidget *page=gtk_stack_get_child_by_name(GTK_STACK(p->stack),"wallpaper");
    if(!page)return;
    if(!mode)mode="auto";
    GtkWidget *entry=g_object_get_data(G_OBJECT(page),"wall-entry");
    if(!entry)return;
    char hex[8];wall_rgb(wallpaper_color(mode),hex);
    gboolean solid=!photo_mode(mode) && !fold_mode(mode);
    if(solid || !*gtk_entry_get_text(GTK_ENTRY(entry)))gtk_entry_set_text(GTK_ENTRY(entry),solid?hex:wall_tones[4]);
    const char *name=T("我的图片");
    for(int i=0;i<3;i++)if(!strcmp(mode,wall_modes[i]))name=i?T(wall_titles[i]):T("折光 · 跟随系统");
    g_autofree char *text=solid?g_strdup_printf("%s · %s",T("纯色背景"),hex):g_strdup(name);
    gtk_label_set_text(g_object_get_data(G_OBJECT(page),"wall-title"),text);
    gboolean saved=g_file_test("wallpaper.jpg",G_FILE_TEST_IS_REGULAR);
    GSList *buttons=g_object_get_data(G_OBJECT(page),"wall-buttons");
    for(GSList *i=buttons;i;i=i->next){
        GtkWidget *b=i->data;
        const char *key=g_object_get_data(G_OBJECT(b),"mode");
        gboolean chosen=!strcmp(key,mode) || (solid && !strcmp(key,hex)) || (!strcmp(key,"photo") && photo_mode(mode));
        GtkStyleContext *style=gtk_widget_get_style_context(b);
        if(chosen)gtk_style_context_add_class(style,"chosen");else gtk_style_context_remove_class(style,"chosen");
        if(!strcmp(key,"forget") || !strcmp(key,"photo"))gtk_widget_set_visible(b,saved);
        GtkWidget *check=g_object_get_data(G_OBJECT(b),"tick");
        if(check)gtk_widget_set_opacity(check,chosen?1:0);
        if(key[0]=='#')gtk_widget_queue_draw(gtk_bin_get_child(GTK_BIN(b)));
    }
    GtkWidget *layout=g_object_get_data(G_OBJECT(page),"wall-layout");
    gtk_widget_set_sensitive(layout,saved);
    if(photo_mode(mode) || gtk_combo_box_get_active(GTK_COMBO_BOX(layout))<0) {
        g_object_set_data(G_OBJECT(layout),"sync",GINT_TO_POINTER(1));
        gtk_combo_box_set_active(GTK_COMBO_BOX(layout),!strcmp(mode,"fit"));
        g_object_set_data(G_OBJECT(layout),"sync",NULL);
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
    g_strlcpy(p->painted_mode,mode,sizeof p->painted_mode);
    wallpaper_buttons(p,mode);
    widgets_repaint(p);
    if(p->settings && p->stack){
        GtkWidget *monitor=g_object_get_data(G_OBJECT(p->stack),"monitor");
        if(monitor)gtk_widget_queue_draw(monitor);
        GtkWidget *preview=g_object_get_data(G_OBJECT(p->stack),"wall-current");
        if(preview)gtk_widget_queue_draw(preview);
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
static void wallpaper_set(Panel *p,const char *mode){
    GtkWidget *page=p->stack?gtk_stack_get_child_by_name(GTK_STACK(p->stack),"wallpaper"):NULL;
    GtkEntry *entry=page?g_object_get_data(G_OBJECT(page),"wall-entry"):NULL;
    char hex[8];
    if(!strcmp(mode,"color")){
        g_autofree char *current=NULL;
        if(!entry)g_file_get_contents("wallpaper-mode",&current,NULL,NULL);
        GdkRGBA rgb=wallpaper_color(entry && wall_hex(gtk_entry_get_text(entry),hex)?hex:current);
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
        wall_rgb(rgb,hex);
        mode=hex;
    }
    if(!strcmp(mode,"apply")){
        if(!entry || !wall_hex(gtk_entry_get_text(entry),hex))return;
        mode=hex;
    }
    if(!strcmp(mode,"photo")){
        if(!page)return;
        GtkComboBox *layout=g_object_get_data(G_OBJECT(page),"wall-layout");
        mode=gtk_combo_box_get_active(layout)==1?"fit":"fill";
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
static GtkWidget *settings_combo(GtkWidget *combo);
static void wallpaper_choice(gpointer button,Panel *p){
    if(!g_object_get_data(G_OBJECT(button),"sync"))
        wallpaper_set(p,g_object_get_data(G_OBJECT(button),"mode"));
}
static GtkWidget *wall_button(Panel *p,GSList **buttons,const char *mode,const char *label){
    GtkWidget *b=label?gtk_button_new_with_label(label):gtk_button_new();
    g_object_set_data(G_OBJECT(b),"mode",(gpointer)mode);
    g_signal_connect(b,"clicked",G_CALLBACK(wallpaper_choice),p);
    *buttons=g_slist_prepend(*buttons,b);
    return b;
}
static void wall_heading(GtkWidget *box,const char *text){
    GtkWidget *heading=gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(heading),0);
    gtk_style_context_add_class(gtk_widget_get_style_context(heading),"card-title");
    gtk_box_pack_start(GTK_BOX(box),heading,FALSE,FALSE,0);
}
// Reuse the installed root pixmap, including the 1x1 solid-color case.
static gboolean wall_current(GtkWidget *view,cairo_t *cr,Panel *p){
    if(!p->wallpaper || !p->pixmap_width || !p->pixmap_height)return TRUE;
    Display *d=GDK_DISPLAY_XDISPLAY(gtk_widget_get_display(view));
    cairo_surface_t *surface=cairo_xlib_surface_create(d,p->wallpaper,DefaultVisual(d,DefaultScreen(d)),
                                                       p->pixmap_width,p->pixmap_height);
    cairo_scale(cr,(double)gtk_widget_get_allocated_width(view)/p->pixmap_width,
                   (double)gtk_widget_get_allocated_height(view)/p->pixmap_height);
    cairo_set_source_surface(cr,surface,0,0);
    cairo_pattern_set_extend(cairo_get_source(cr),CAIRO_EXTEND_PAD);
    cairo_paint(cr);
    cairo_surface_destroy(surface);
    return TRUE;
}
// Decode only two bounded previews, on first map. A closed page drops the result.
static void wall_thumbs(GTask *task,gpointer source,gpointer data,GCancellable *cancel){
    GPtrArray *images=g_ptr_array_new_with_free_func(g_object_unref);
    for(int i=0;i<2;i++){
        g_autoptr(GdkPixbuf) raw=fold_image(i,272,112);
        if(!raw)break;
        int w=gdk_pixbuf_get_width(raw),h=gdk_pixbuf_get_height(raw);
        GdkPixbuf *small=gdk_pixbuf_scale_simple(raw,272,MAX(1,272*h/w),GDK_INTERP_BILINEAR);
        if(!small)break;
        g_ptr_array_add(images,small);
    }
    g_task_return_pointer(task,images,(GDestroyNotify)g_ptr_array_unref);
}
static void wall_thumbs_ready(GObject *source,GAsyncResult *result,gpointer data){
    g_autoptr(GPtrArray) images=g_task_propagate_pointer(G_TASK(result),NULL);
    g_autoptr(GtkWidget) row=g_weak_ref_get(data);
    g_weak_ref_clear(data);g_free(data);
    if(!row || !gtk_widget_get_parent(row) || !images || images->len!=2)return;
    g_object_set_data_full(G_OBJECT(row),"thumbs",g_steal_pointer(&images),(GDestroyNotify)g_ptr_array_unref);
    gtk_widget_queue_draw(row);
}
static void wall_map(GtkWidget *row,gpointer unused){
    if(g_object_get_data(G_OBJECT(row),"started"))return;
    g_object_set_data(G_OBJECT(row),"started",GINT_TO_POINTER(1));
    GWeakRef *ref=g_new0(GWeakRef,1);g_weak_ref_init(ref,row);
    g_autoptr(GTask) task=g_task_new(NULL,NULL,wall_thumbs_ready,ref);
    g_task_run_in_thread(task,wall_thumbs);
}
static gboolean wall_sample(GtkWidget *area,cairo_t *cr,GtkWidget *row){
    GPtrArray *images=g_object_get_data(G_OBJECT(row),"thumbs");
    if(!images)return TRUE;
    int which=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(area),"index"));
    int w=gtk_widget_get_allocated_width(area),h=gtk_widget_get_allocated_height(area);
    // The automatic option shows both appearances using the same two thumbnails.
    if(!which){
        cairo_save(cr);
        wallpaper_paint(cr,w,h,"fill",g_ptr_array_index(images,0));
        cairo_restore(cr);
        cairo_move_to(cr,w*.54,0);cairo_line_to(cr,w,0);
        cairo_line_to(cr,w,h);cairo_line_to(cr,w*.39,h);cairo_close_path(cr);cairo_clip(cr);
    }
    wallpaper_paint(cr,w,h,"fill",g_ptr_array_index(images,which==1?0:1));
    return TRUE;
}
static gboolean wall_chip(GtkWidget *w,cairo_t *cr,GtkWidget *button){
    GdkRGBA rgb=wallpaper_color(g_object_get_data(G_OBJECT(button),"mode"));
    gdk_cairo_set_source_rgba(cr,&rgb);cairo_paint(cr);
    if(gtk_style_context_has_class(gtk_widget_get_style_context(button),"chosen")){
        double ink=rgb.red*.3+rgb.green*.6+rgb.blue*.1>.56?0:1;
        cairo_set_source_rgb(cr,ink,ink,ink);
        cairo_translate(cr,gtk_widget_get_allocated_width(w)*.5,gtk_widget_get_allocated_height(w)*.5);
        cairo_set_line_width(cr,2);cairo_move_to(cr,-6,0);cairo_line_to(cr,-2,4);cairo_line_to(cr,6,-5);cairo_stroke(cr);
    }
    return TRUE;
}
static gboolean wall_custom(GtkWidget *area,cairo_t *cr,GtkEntry *entry){
    char hex[8];
    if(wall_hex(gtk_entry_get_text(entry),hex)){
        GdkRGBA color=wallpaper_color(hex);
        gdk_cairo_set_source_rgba(cr,&color);
        cairo_paint(cr);
    }
    return TRUE;
}
static void wall_validate(GtkEntry *entry,GtkWidget *apply){
    char hex[8];
    gtk_widget_set_sensitive(apply,wall_hex(gtk_entry_get_text(entry),hex));
}
static void wallpaper_controls(GtkWidget *page,Panel *p){
    GSList *buttons=NULL;
    int scale=MAX(100,p->scale);
    GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,18);
    gtk_box_pack_start(GTK_BOX(settings_card(page)),row,FALSE,FALSE,0);
    GtkWidget *preview=gtk_drawing_area_new();
    gtk_widget_set_size_request(preview,224*scale/100,126*scale/100);
    gtk_widget_set_valign(preview,GTK_ALIGN_CENTER);
    g_signal_connect(preview,"draw",G_CALLBACK(wall_current),p);
    g_object_set_data(G_OBJECT(p->stack),"wall-current",preview);
    gtk_box_pack_start(GTK_BOX(row),preview,FALSE,FALSE,0);
    GtkWidget *facts=gtk_box_new(GTK_ORIENTATION_VERTICAL,5);
    gtk_widget_set_valign(facts,GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(row),facts,TRUE,TRUE,0);
    GtkWidget *title=gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(title),PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(title),0);
    gtk_style_context_add_class(gtk_widget_get_style_context(title),"card-title");
    g_object_set_data(G_OBJECT(page),"wall-title",title);
    gtk_box_pack_start(GTK_BOX(facts),title,FALSE,FALSE,0);
    GtkWidget *hint=gtk_label_new(T("仅用于 xdesx 桌面"));
    gtk_label_set_xalign(GTK_LABEL(hint),0);
    gtk_box_pack_start(GTK_BOX(facts),hint,FALSE,FALSE,0);
    GtkWidget *pick=wall_button(p,&buttons,"pick",T("从手机选择图片…"));
    gtk_style_context_add_class(gtk_widget_get_style_context(pick),"primary");
    gtk_widget_set_halign(pick,GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(facts),pick,FALSE,FALSE,3);
    wall_heading(page,T("默认壁纸"));
    row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,10);
    gtk_box_set_homogeneous(GTK_BOX(row),TRUE);
    gtk_box_pack_start(GTK_BOX(page),row,FALSE,FALSE,0);
    g_signal_connect(row,"map",G_CALLBACK(wall_map),NULL);
    for(int i=0;i<3;i++){
        GtkWidget *b=wall_button(p,&buttons,wall_modes[i],NULL);
        gtk_style_context_add_class(gtk_widget_get_style_context(b),"wall-card");
        GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,5);
        gtk_container_add(GTK_CONTAINER(b),box);
        GtkWidget *image=gtk_drawing_area_new();
        gtk_widget_set_size_request(image,-1,82*scale/100);
        g_object_set_data(G_OBJECT(image),"index",GINT_TO_POINTER(i));
        g_signal_connect(image,"draw",G_CALLBACK(wall_sample),row);
        gtk_box_pack_start(GTK_BOX(box),image,FALSE,FALSE,0);
        GtkWidget *caption=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
        GtkWidget *name=gtk_label_new(T(wall_titles[i])),*check=gtk_label_new("✓");
        gtk_label_set_xalign(GTK_LABEL(name),0);
        gtk_label_set_ellipsize(GTK_LABEL(name),PANGO_ELLIPSIZE_END);
        gtk_widget_set_tooltip_text(b,T(wall_titles[i]));
        atk_object_set_name(gtk_widget_get_accessible(b),T(wall_titles[i]));
        gtk_box_pack_start(GTK_BOX(caption),name,TRUE,TRUE,3);
        gtk_box_pack_end(GTK_BOX(caption),check,FALSE,FALSE,3);
        g_object_set_data(G_OBJECT(b),"tick",check);
        gtk_box_pack_start(GTK_BOX(box),caption,FALSE,FALSE,0);
        gtk_box_pack_start(GTK_BOX(row),b,TRUE,TRUE,0);
    }
    wall_heading(page,T("纯色背景"));
    GtkWidget *card=settings_card(page);
    row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    gtk_box_set_homogeneous(GTK_BOX(row),TRUE);
    gtk_box_pack_start(GTK_BOX(card),row,FALSE,FALSE,0);
    for(int i=0;i<8;i++){
        GtkWidget *b=wall_button(p,&buttons,wall_tones[i],NULL);
        gtk_style_context_add_class(gtk_widget_get_style_context(b),"wall-chip");
        GtkWidget *area=gtk_drawing_area_new();
        gtk_widget_set_size_request(area,18,32*scale/100);
        g_signal_connect(area,"draw",G_CALLBACK(wall_chip),b);
        gtk_container_add(GTK_CONTAINER(b),area);
        gtk_widget_set_tooltip_text(b,T(wall_names[i]));
        atk_object_set_name(gtk_widget_get_accessible(b),T(wall_names[i]));
        gtk_box_pack_start(GTK_BOX(row),b,TRUE,TRUE,0);
    }
    row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    gtk_box_pack_start(GTK_BOX(card),row,FALSE,FALSE,0);
    GtkWidget *entry=gtk_entry_new();
    GtkWidget *picker=wall_button(p,&buttons,"color",NULL);
    GtkWidget *sample=gtk_drawing_area_new();
    gtk_widget_set_size_request(sample,26*scale/100,22*scale/100);
    gtk_container_add(GTK_CONTAINER(picker),sample);
    g_signal_connect_object(sample,"draw",G_CALLBACK(wall_custom),entry,0);
    g_signal_connect_object(entry,"changed",G_CALLBACK(gtk_widget_queue_draw),sample,G_CONNECT_SWAPPED);
    gtk_widget_set_tooltip_text(picker,T("自选颜色"));
    atk_object_set_name(gtk_widget_get_accessible(picker),T("自选颜色"));
    gtk_box_pack_start(GTK_BOX(row),gtk_label_new(T("自选颜色")),FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(row),picker,FALSE,FALSE,0);
    gtk_entry_set_max_length(GTK_ENTRY(entry),7);
    gtk_entry_set_width_chars(GTK_ENTRY(entry),8);
    gtk_entry_set_max_width_chars(GTK_ENTRY(entry),10);
    gtk_widget_set_tooltip_text(entry,T("六位十六进制颜色"));
    atk_object_set_name(gtk_widget_get_accessible(entry),T("六位十六进制颜色"));

    g_object_set_data(G_OBJECT(page),"wall-entry",entry);
    GtkWidget *apply=wall_button(p,&buttons,"apply",T("应用纯色"));

    g_signal_connect_object(entry,"changed",G_CALLBACK(wall_validate),apply,0);
    g_object_set_data(G_OBJECT(entry),"mode","apply");
    g_signal_connect(entry,"activate",G_CALLBACK(wallpaper_choice),p);
    gtk_box_pack_end(GTK_BOX(row),apply,FALSE,FALSE,0);
    gtk_box_pack_end(GTK_BOX(row),entry,FALSE,FALSE,0);
    wall_heading(page,T("我的图片"));
    card=settings_card(page);
    GtkWidget *photo=wall_button(p,&buttons,"photo",T("使用本地图片"));
    gtk_widget_set_no_show_all(photo,TRUE);
    gtk_box_pack_start(GTK_BOX(card),photo,FALSE,FALSE,0);
    row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    gtk_box_pack_start(GTK_BOX(card),row,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(row),gtk_label_new(T("图片布局")),FALSE,FALSE,0);
    GtkWidget *layout=settings_combo(gtk_combo_box_text_new());
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(layout),T("填满"));
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(layout),T("适应"));
    g_object_set_data(G_OBJECT(layout),"mode","photo");
    g_object_set_data(G_OBJECT(page),"wall-layout",layout);
    g_signal_connect(layout,"changed",G_CALLBACK(wallpaper_choice),p);
    gtk_box_pack_end(GTK_BOX(row),layout,FALSE,FALSE,0);
    hint=gtk_label_new(T("填满会裁切边缘，适应保留整张图片。"));
    gtk_label_set_line_wrap(GTK_LABEL(hint),TRUE);
    gtk_label_set_xalign(GTK_LABEL(hint),0);
    gtk_box_pack_start(GTK_BOX(card),hint,FALSE,FALSE,0);
    GtkWidget *forget=wall_button(p,&buttons,"forget",T("移除本地壁纸副本"));
    gtk_widget_set_no_show_all(forget,TRUE);
    gtk_box_pack_start(GTK_BOX(card),forget,FALSE,FALSE,0);
    g_object_set_data_full(G_OBJECT(page),"wall-buttons",buttons,(GDestroyNotify)g_slist_free);
    GtkWidget *error=gtk_label_new(T("未能读取壁纸，已保留原背景"));
    gtk_widget_set_no_show_all(error,TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(error),TRUE);
    gtk_box_pack_start(GTK_BOX(page),error,FALSE,FALSE,0);
    g_object_set_data(G_OBJECT(p->stack),"wall-error",error);
    g_autofree char *mode=NULL;
    g_file_get_contents("wallpaper-mode",&mode,NULL,NULL);
    wallpaper_buttons(p,*p->painted_mode?p->painted_mode:mode);
}
