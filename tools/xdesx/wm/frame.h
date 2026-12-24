/* A narrow root sibling leaves the client pixmap, XID and input coordinates
 * untouched. The other four siblings are input-only resize targets, so they
 * consume neither graphics buffers nor additional SurfaceControl layers. */
#include <X11/extensions/shape.h>
#include <X11/cursorfont.h>
#ifdef __ANDROID__
#include <cairo-xlib.h>
#include <pango/pangocairo.h>
#include "titlebar-rule.h"
#endif

#include "theme.h"

static int panel_scale=100;
static bool dark, has_shape, smooth_frames;
static Cursor resize_cursor[8];

static unsigned long cardinal(Window w, Atom name, unsigned long fallback) {
    unsigned long n;
    unsigned long *v=get(w,name,XA_CARDINAL,&n);
    unsigned long result=n==1 ? v[0] : fallback;
    if (v) XFree(v);
    return result;
}

static void read_style(void) {
    unsigned long scale=cardinal(root,A(_XDESX_PANEL_SCALE),100);
    panel_scale=scale>=50 && scale<=400 ? (int)scale : 100;
    dark=cardinal(root,A(_XDESX_PREFER_DARK),0)!=0;
}

static bool title_enabled(Client *c, const char *klass) {
    if (!klass || !*klass || c->role!=APP || c->no_input) return false;
    unsigned long n;
    Atom *types=get(c->key.xid,A(_NET_WM_WINDOW_TYPE),XA_ATOM,&n);
    Atom type=n ? types[0] : None;
    if (types) XFree(types);
    c->dialog=type==A(_NET_WM_WINDOW_TYPE_DIALOG) || c->parent.xid;
    if (type && type!=A(_NET_WM_WINDOW_TYPE_NORMAL) &&
            type!=A(_NET_WM_WINDOW_TYPE_DIALOG) && type!=A(_NET_WM_WINDOW_TYPE_UTILITY)) return false;
    unsigned long rule=cardinal(c->key.xid,A(_XDESX_TITLEBAR_RULE),2);
#ifdef __ANDROID__
    if (rule==2 && !c->dialog) {
        char *path=desktopTitlebarPath(klass);
        if (path && g_file_test(path,G_FILE_TEST_IS_REGULAR)) rule=1;
        g_free(path);
    }
#endif
    if (rule==1 && !c->dialog) return true;
    if (c->csd) return false;
    Atom motif=A(_MOTIF_WM_HINTS);
    unsigned long *h=get(c->key.xid,motif,motif,&n);
    /* All, or an explicit title. A decorations mask of zero is common for
     * Chromium, GTK header bars and intrinsically frameless utilities. */
    bool title=n<3 || !(h[0]&2) || (h[2]&(1|8));
    if (h) XFree(h);
    return title;
}

static void read_frame(Client *c, bool restore) {
    XClassHint hint={0};
    XGetClassHint(display,c->key.xid,&hint);
    c->settings=hint.res_class && !strcmp(hint.res_class,"XdesxSettings");
    c->mac=hint.res_class && !strncmp(hint.res_class,"xdesx.mac",9);
    c->title=title_enabled(c,hint.res_class) ? (32*panel_scale+50)/100 : 0;
    /* Wine omits the Battle.net main window's minimum. Its Qt content keeps
     * the requested width even if the outer X window is made narrower. */
    c->keep_requested_width=!c->title && !c->dialog && hint.res_class &&
        !strcmp(hint.res_class,"battle.net.exe");
#ifdef __ANDROID__
    /* Reuse the panel's per-class, per-output saved outer rectangle. */
    if (restore && c->role==APP && !c->parent.xid && !c->dialog && !c->skip_switch &&
            hint.res_class && *hint.res_class) {
        char *state=NULL;
        if (g_file_get_contents("run/panel-state",&state,NULL,NULL)) {
            gchar **lines=g_strsplit(state,"\n",6);
            int remember=0;
            if (g_strv_length(lines)>=5 && sscanf(lines[3],"%*d %*d %*d %*d %d",&remember)==1 &&
                    remember && *lines[4] && strspn(lines[4],"0123456789abcdef-")==strlen(lines[4])) {
                char *key=g_compute_checksum_for_string(G_CHECKSUM_SHA256,hint.res_class,-1);
                char *path=g_build_filename("config","layout",lines[4],key,NULL);
                char *record=NULL;
                Rect saved;
                int maximized;
                if (g_file_get_contents(path,&record,NULL,NULL) &&
                        sscanf(record,"%d %d %d %d %d",&saved.x,&saved.y,&saved.w,&saved.h,&maximized)==5 &&
                        saved.w>0 && saved.h>c->title && saved.w<=65535 && saved.h<=65535 &&
                        saved.y>=-65535 && saved.y<=65535 && saved.x>=-65535 && saved.x<=65535) {
                    saved.y+=c->title;
                    saved.h-=c->title;
                    XSizeHints hints=size_hints(c->key.xid);
                    constrain_size(&saved,&hints,false);
                    c->normal=saved;
                    if (maximized) c->layout|=MAX_H|MAX_V;
                }
                g_free(record);
                g_free(path);
                g_free(key);
            }
            g_strfreev(lines);
            g_free(state);
        }
    }
#else
    (void)restore;
#endif
    if (hint.res_name) XFree(hint.res_name);
    if (hint.res_class) XFree(hint.res_class);
}

static void frame_extents(Window w) {
    Client temporary={.key={.xid=w},.role=APP};
    Client *c=find(&desk,w);
    if (!c) {
        c=&temporary;
        read_shadow(c);
        read_frame(c,false);
    }
    const unsigned long extents[4]={0,0,title_height(&desk,c),0};
    put(w,A(_NET_FRAME_EXTENTS),XA_CARDINAL,extents,4);
}

static void drop_frame_icon(Client *c){
    if(c->icon_pixmap)XFreePixmap(display,c->icon_pixmap);
    c->icon_pixmap=None;
    free(c->frame_icon);
    c->frame_icon=NULL;
    c->icon_size=0;
}

static void destroy_frame(Client *c) {
    drop_frame_icon(c);
    for (int i=0;i<5;i++) {
        if (c->frame[i]) XDestroyWindow(display,c->frame[i]);
        c->frame[i]=None;
    }
    c->frame_mapped=c->grips_mapped=false;
    c->frame_width=c->frame_height=0;
}

enum DecorationAction { CLOSE_BUTTON, MAX_BUTTON, MIN_BUTTON, FULL_BUTTON, MENU_BUTTON, NO_BUTTON };
static int button_count(Client *c) {
    int count=c->dialog ? 1 : c->settings ? 3 : 4;
    int room=c->frame_width/c->title;
    return room<count ? room : count;
}

static char *window_title(Window w) {
    Atom type;
    int format;
    unsigned long count,after;
    unsigned char *data=NULL;
    if (XGetWindowProperty(display,w,A(_NET_WM_NAME),0,512,False,A(UTF8_STRING),
            &type,&format,&count,&after,&data)==Success && format==8 && count)
        return (char *)data;
    if (data) XFree(data);
    char *fallback=NULL;
    XFetchName(display,w,&fallback);
    return fallback;
}

static int frame_radius(Client *c) {
    int radius=c->layout ? 0 : (WINDOW_RADIUS*panel_scale+50)/100;
    return radius<c->frame_width/2 ? radius : c->frame_width/2;
}

#include "corner.h"

static void clear_frame_style(Client *c) {
    if (c->frame_style[1]) {
        XDeleteProperty(display,c->key.xid,A(_XDESX_FRAME_STYLE));
        if (c->frame[0]) XDeleteProperty(display,c->frame[0],A(_XDESX_FRAME_STYLE));
        memset(c->frame_style,0,sizeof(c->frame_style));
    }
}

/* One line, centered vertically in its box and shortened to fit. */
static int draw_text(Pixmap to, GC gc, const char *text, Rect box, double size, unsigned long color, bool center) {
    if (!text || box.w<1) return 0;
    int width=0;
#ifdef __ANDROID__
    (void)gc;
    cairo_surface_t *surface=cairo_xlib_surface_create(display,to,DefaultVisual(display,DefaultScreen(display)),
            box.x+box.w,box.y+box.h);
    cairo_t *cr=cairo_create(surface);
    cairo_set_source_rgb(cr,((color>>16)&255)/255.,((color>>8)&255)/255.,(color&255)/255.);
    PangoLayout *layout=pango_cairo_create_layout(cr);
    PangoFontDescription *font=pango_font_description_from_string("Sans Medium");
    pango_font_description_set_absolute_size(font,size*PANGO_SCALE);
    pango_layout_set_font_description(layout,font);
    pango_layout_set_single_paragraph_mode(layout,TRUE);
    pango_layout_set_ellipsize(layout,PANGO_ELLIPSIZE_END);
    pango_layout_set_width(layout,box.w*PANGO_SCALE);
    if (center) pango_layout_set_alignment(layout,PANGO_ALIGN_CENTER);
    char *safe=g_utf8_make_valid(text,-1);
    pango_layout_set_text(layout,safe,-1);
    int height;
    pango_layout_get_pixel_size(layout,&width,&height);
    cairo_move_to(cr,box.x,box.y+(box.h-height)*.5);
    pango_cairo_show_layout(cr,layout);
    g_free(safe);
    pango_font_description_free(font);
    g_object_unref(layout);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
#else
    (void)size;
    (void)center;
    XSetForeground(display,gc,color);
    width=8*(int)strnlen(text,box.w/8);
    XDrawString(display,to,gc,box.x,box.y+box.h/2+4,text,width/8);
#endif
    return width<box.w ? width : box.w;
}

static void fill_round(Pixmap to, GC gc, Rect box, int radius, unsigned long color) {
#ifdef __ANDROID__
    (void)gc;
    cairo_surface_t *surface=cairo_xlib_surface_create(display,to,DefaultVisual(display,DefaultScreen(display)),
            box.x+box.w,box.y+box.h);
    cairo_t *cr=cairo_create(surface);
    cairo_set_source_rgb(cr,((color>>16)&255)/255.,((color>>8)&255)/255.,(color&255)/255.);
    for (int i=0;i<4;i++)
        cairo_arc(cr,i==1 || i==2 ? box.x+radius : box.x+box.w-radius,
                  i>1 ? box.y+radius : box.y+box.h-radius,radius,i*G_PI/2,(i+1)*G_PI/2);
    cairo_fill(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
#else
    (void)radius;
    XSetForeground(display,gc,color);
    XFillRectangle(display,to,gc,box.x,box.y,box.w,box.h);
#endif
}

/* Cache only a title-sized sample, including negative results. Never read unbounded X properties. */
static void frame_icon_load(Client *c,int side) {
    drop_frame_icon(c);
    c->icon_size=side;
    Atom type;
    int fmt;
    unsigned long count,after;
    unsigned char *data=NULL;
    if(XGetWindowProperty(display,c->key.xid,A(_NET_WM_ICON),0,65538,False,XA_CARDINAL,
            &type,&fmt,&count,&after,&data)!=Success)return;
    if(type==XA_CARDINAL && fmt==32 && data){
        const unsigned long *v=(const unsigned long *)data,*best=NULL;
        int size=0;
        while(count>=2){
            unsigned long x=v[0],y=v[1];
            v+=2;count-=2;
            if(!x || !y || x>count/y)break;
            if(x==y && (!best || (size<side ? x>(unsigned)size : x>=(unsigned)side && x<(unsigned)size))){
                best=v;
                size=(int)x;
            }
            v+=x*y;count-=x*y;
        }
        if(best && side>0 && side<=128){
            c->frame_icon=malloc((size_t)side*side*sizeof(uint32_t));
            if(c->frame_icon)for(int y=0;y<side;y++)for(int x=0;x<side;x++)
                c->frame_icon[y*side+x]=(uint32_t)best[((2*y+1)*size/(2*side))*size+(2*x+1)*size/(2*side)];
        }
    }
    if(data)XFree(data);
}

static void frame_icon_draw(Client *c,Pixmap pm,GC gc,int side,int offset,unsigned long bg){
    if(c->icon_size!=side)frame_icon_load(c,side);
    if(!c->frame_icon){
        XDrawRectangle(display,pm,gc,offset,offset,side-1,side-1);
        XDrawLine(display,pm,gc,offset,offset+side/4,offset+side-1,offset+side/4);
        return;
    }
    if(c->icon_pixmap && c->icon_bg==bg){
        XCopyArea(display,c->icon_pixmap,pm,gc,0,0,side,side,offset,offset);
        return;
    }
    int screen=DefaultScreen(display);
    XImage *img=XCreateImage(display,DefaultVisual(display,screen),DefaultDepth(display,screen),
            ZPixmap,0,NULL,side,side,32,0);
    if(!img)return;
    img->data=calloc(side,img->bytes_per_line);
    if(img->data){
        for(int y=0;y<side;y++)for(int x=0;x<side;x++){
            uint32_t argb=c->frame_icon[y*side+x],alpha=argb>>24,rgb=0;
            for(int s=0;s<24;s+=8)
                rgb|=((((argb>>s)&255)*alpha+((bg>>s)&255)*(255-alpha)+127)/255)<<s;
            XPutPixel(img,x,y,rgb);
        }
        if(!c->icon_pixmap)c->icon_pixmap=XCreatePixmap(display,root,side,side,DefaultDepth(display,screen));
        c->icon_bg=bg;
        XPutImage(display,c->icon_pixmap,gc,img,0,0,0,0,side,side);
        XCopyArea(display,c->icon_pixmap,pm,gc,0,0,side,side,offset,offset);
    }
    XDestroyImage(img);
}

static void paint_frame(Client *c) {
    if (!c || !c->frame_mapped || !c->title) return;
    int w=c->frame_width,h=c->title,n=button_count(c);
    int space=w-n*h;
    char *text=window_title(c->key.xid);
    int screen=DefaultScreen(display);
    Pixmap pm=XCreatePixmap(display,root,w,h,DefaultDepth(display,screen));
    GC gc=XCreateGC(display,pm,0,NULL);
    bool active=desk.active==c;
    const WindowTheme *theme=&window_themes[dark];
    unsigned long bg=active?theme->active:theme->inactive;
    unsigned long fg=theme->ink;
    unsigned long line=active?theme->edge:theme->inactive_edge;
    int radius=frame_radius(c), stroke=(panel_scale+50)/100;
    unsigned long style[]={(unsigned long)radius,(unsigned long)stroke,line,1};
    if (c->layout) clear_frame_style(c);
    else if (memcmp(c->frame_style,style,sizeof(c->frame_style))) {
        memcpy(c->frame_style,style,sizeof(c->frame_style));
        put(c->key.xid,A(_XDESX_FRAME_STYLE),XA_CARDINAL,style,3);
        /* The fourth word identifies the title's upper corners. */
        if (smooth_frames) put(c->frame[0],A(_XDESX_FRAME_STYLE),XA_CARDINAL,style,4);
    }
    if (desk.active!=c) fg=theme->muted;
    XSetForeground(display,gc,bg);
    XFillRectangle(display,pm,gc,0,0,w,h);
    XSetForeground(display,gc,line);
    XFillRectangle(display,pm,gc,0,h-stroke,w,stroke);
    if (!smooth_frames && !c->layout) {
        for (int y=0;y<radius+stroke && y<h;++y) {
            int inset=corner_inset(radius,y);
            if (y<stroke) XFillRectangle(display,pm,gc,inset,y,w-2*inset,1);
            else {
                int inner=stroke+corner_inset(radius>stroke?radius-stroke:0,y-stroke);
                XFillRectangle(display,pm,gc,inset,y,inner-inset,1);
                XFillRectangle(display,pm,gc,w-inner,y,inner-inset,1);
            }
        }
        if (h>radius+stroke) {
            XFillRectangle(display,pm,gc,0,radius+stroke,stroke,h-radius-stroke);
            XFillRectangle(display,pm,gc,w-stroke,radius+stroke,stroke,h-radius-stroke);
        }
    }
    XSetForeground(display,gc,fg);
    c->menu_x=0;
    if(space>=3*h && !c->dialog){
        int side=h*5/8;
        frame_icon_draw(c,pm,gc,side,(h-side)/2,bg);
        int width=draw_text(pm,gc,text,(Rect){h,0,space-2*h,h},h*.41,fg,false);
        c->menu_x=h+width+h/2;
        int x=c->menu_x,y=h/2,t=h/8;
        XSetLineAttributes(display,gc,(unsigned)(h+15)/24,LineSolid,CapRound,JoinRound);
        XDrawLine(display,pm,gc,x-t,y-t/2,x,y+t/2);
        XDrawLine(display,pm,gc,x,y+t/2,x+t,y-t/2);
    }else if(space>h)draw_text(pm,gc,text,(Rect){h*.35,0,space-h/2,h},h*.41,fg,false);
    if (text) XFree(text);
    XSetLineAttributes(display,gc,(unsigned)(h+15)/24,LineSolid,CapRound,JoinRound);
    for (int i=0;i<n;++i) {
        int x=w-i*h-h/2,y=h/2,t=h/6;
        if (i==CLOSE_BUTTON) {
            XDrawLine(display,pm,gc,x-t,y-t,x+t,y+t);
            XDrawLine(display,pm,gc,x+t,y-t,x-t,y+t);
        } else if (i==MAX_BUTTON) {
            if (c->fixed) XSetForeground(display,gc,line); /* shown as off */
            if (c->layout) {
                XDrawRectangle(display,pm,gc,x-t,y-t+3,2*t-3,2*t-3);
                XDrawLine(display,pm,gc,x-t+3,y-t,x+t,y-t);
                XDrawLine(display,pm,gc,x+t,y-t,x+t,y+t-3);
            } else XDrawRectangle(display,pm,gc,x-t,y-t,2*t,2*t);
            XSetForeground(display,gc,fg);
        } else if (i==MIN_BUTTON) XDrawLine(display,pm,gc,x-t,y,x+t,y);
        else {
            XDrawLine(display,pm,gc,x-t,y+t,x+t,y-t);
            for (int s=-1;s<=1;s+=2) {
                XDrawLine(display,pm,gc,x+s*t,y-s*t,x+s*t,y);
                XDrawLine(display,pm,gc,x+s*t,y-s*t,x,y-s*t);
            }
        }
    }
    /* Geometry itself is already in the X tree. Only publish the absent
     * semantics, never on a stream of cursor moves or window translations. */
    unsigned long hints[]={c->key.xid,n,c->menu_x,!c->fixed && !c->layout};
    if (memcmp(c->touch_frame,hints,sizeof(hints))) {
        memcpy(c->touch_frame,hints,sizeof(hints));
        put(c->frame[0],A(_XDESX_TOUCH_FRAME),XA_CARDINAL,hints,4);
    }
    XCopyArea(display,pm,c->frame[0],gc,0,0,w,h,0,0);
    XFreeGC(display,gc);
    XFreePixmap(display,pm);
}

/* Let the compositor blend the outermost pixels. Keep binary hit testing
 * for the title; without a compositor the same shape crops its image. */
static void round_title(Client *c) {
    if (!has_shape) return;
    int radius=frame_radius(c);
    XRectangle lines[49];
    for (int y=0;y<radius;y++) {
        int inset=corner_inset(radius,y);
        lines[y]=(XRectangle){inset,y,c->frame_width-2*inset,1};
    }
    lines[radius]=(XRectangle){0,radius,c->frame_width,c->title-radius};
    XShapeCombineRectangles(display,c->frame[0],smooth_frames ? ShapeInput : ShapeBounding,0,0,lines,radius+1,ShapeSet,YSorted);
}

static void stack_frame(Client *c) {
    if (!c->frame_mapped) return;
    XWindowChanges v={.sibling=c->key.xid,.stack_mode=Above};
    for (int i=0;i<5;i++) {
        XConfigureWindow(display,c->frame[i],CWSibling|CWStackMode,&v);
        v.sibling=c->frame[i];
    }
}

static void sync_frame(Client *c, Rect r) {
    int h=title_height(&desk,c);
    if (!c->title) { clear_frame_style(c); destroy_frame(c); return; }
    if (c->iconic || !h) {
        clear_frame_style(c);
        if (c->frame_mapped) for (int i=0;i<5;i++) XUnmapWindow(display,c->frame[i]);
        c->frame_mapped=c->grips_mapped=false;
        return;
    }
    int g=(h+3)/4, title=r.w;
    if (r.w>desk.work.w) { /* keep the buttons of a window wider than the desktop in sight */
        int visible=desk.work.x+desk.work.w-r.x;
        title=visible<1 ? 1 : visible<r.w ? visible : r.w;
    }
    Rect strips[]={{r.x,r.y-h,title,h},{r.x-g,r.y-h,g,r.h+h},
                  {r.x+r.w,r.y-h,g,r.h+h},{r.x-g,r.y+r.h,r.w+2*g,g},
                  {r.x-g,r.y-h-g,r.w+2*g,g}};
    bool resized=c->frame_width!=title || c->frame_height!=h;
    c->frame_width=title;
    c->frame_height=h;
    for (int i=0;i<5;i++) {
        Rect t=strips[i];
        if (!c->frame[i]) {
            XSetWindowAttributes a={.override_redirect=True,.event_mask=ButtonPressMask|ButtonReleaseMask|PointerMotionMask|EnterWindowMask};
            if (!i) a.event_mask|=ExposureMask|PropertyChangeMask;
            c->frame[i]=XCreateWindow(display,root,t.x,t.y,t.w,t.h,0,CopyFromParent,
                i ? InputOnly : InputOutput,CopyFromParent,CWOverrideRedirect|CWEventMask,&a);
            c->hover_dir[i]=-1;
            if (!i) {
                c->touch_frame[0]=0;
                put(c->frame[i],A(_XDESX_FRAME_FOR),XA_WINDOW,&c->key.xid,1);
            } else put(c->frame[i],A(_XDESX_TOUCH_FRAME),XA_WINDOW,c->frame,1);
        } else XMoveResizeWindow(display,c->frame[i],t.x,t.y,t.w,t.h);
        if (!i && !c->frame_mapped) XMapWindow(display,c->frame[i]);
        if (i && c->grips_mapped != !c->layout) {
            if (c->layout) XUnmapWindow(display,c->frame[i]);
            else XMapWindow(display,c->frame[i]);
        }
    }
    bool mapped=!c->frame_mapped;
    c->grips_mapped=!c->layout;
    c->frame_mapped=true;
    if (mapped) stack_frame(c);
    if (mapped || resized || c->touch_frame[3]!=(unsigned long)(!c->fixed && !c->layout)) {
        round_title(c);
        paint_frame(c);
    }
}

static Client *frame_owner(Window w, int *part) {
    if (!w) return NULL;
    EACH(c) if (c->frame_mapped) {
        for (int i=0;i<5;i++) if (c->frame[i]==w) {
            if (part) *part=i;
            return c;
        }
    }
    return NULL;
}
