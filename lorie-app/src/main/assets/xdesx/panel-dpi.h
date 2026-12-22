static int desktop_cursor_size(int scale) { return (24*scale+50)/100; }

/* Publish live GTK settings and X resource defaults to clients on this display. */
static void publish_desktop_settings(Panel *p,int scale) {
    Display *d=GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    Window root=DefaultRootWindow(d);
    int dpi=(96*scale+50)/100;
    int cursor_size=desktop_cursor_size(scale);
    Atom type;
    int format;
    unsigned long size,remaining;
    unsigned char *raw=NULL;
    if(XGetWindowProperty(d,root,XA_RESOURCE_MANAGER,0,262144,False,XA_STRING,
                          &type,&format,&size,&remaining,&raw)==Success && !remaining) {
        GString *resources=g_string_new(NULL);
        gchar **lines=g_strsplit(raw?(char*)raw:"","\n",-1);
        for(int i=0;lines[i];i++) {
            if (*lines[i] && !g_str_has_prefix(lines[i],"Xft.dpi:") &&
                    !g_str_has_prefix(lines[i],"Xcursor.size:") && !g_str_has_prefix(lines[i],"Xcursor.theme:"))
                g_string_append_printf(resources,"%s\n",lines[i]);
        }
        g_string_append_printf(resources,"Xft.dpi:\t%d\n",dpi);
        g_string_append_printf(resources,"Xcursor.size:\t%d\nXcursor.theme:\tXdesx\n",cursor_size);
        XChangeProperty(d,root,XA_RESOURCE_MANAGER,XA_STRING,8,PropModeReplace,
                        (unsigned char*)resources->str,resources->len);
        g_string_free(resources,TRUE);
        g_strfreev(lines);
    }
    if(raw)XFree(raw);
    /* Ubuntu's application bus mirrors this preference for clients using GSettings. */
    unsigned long dark=p->dark?1:0;
    XChangeProperty(d,root,XInternAtom(d,"_XDESX_PREFER_DARK",False),XA_CARDINAL,32,
                    PropModeReplace,(unsigned char*)&dark,1);
    /* The panel's scale, for display-check.sh: the XSETTINGS packet below is not readable with a shell tool, and this is
     * the number GTK programs are being told to draw at. */
    unsigned long panel_scale=(unsigned long)scale;
    XChangeProperty(d,root,XInternAtom(d,"_XDESX_PANEL_SCALE",False),XA_CARDINAL,32,
                    PropModeReplace,(unsigned char*)&panel_scale,1);
    Atom selection=XInternAtom(d,"_XSETTINGS_S0",False);
    Window owner=XGetSelectionOwner(d,selection);
    if(!p->dpi_owner) {
        p->dpi_owner=XCreateSimpleWindow(d,root,0,0,1,1,0,0,0);
        /* so that "who owns the display's settings" is answerable (display-check.sh), not just an anonymous window */
        long pid=(long)getpid();
        XChangeProperty(d,p->dpi_owner,XInternAtom(d,"_NET_WM_PID",False),XA_CARDINAL,32,
                        PropModeReplace,(unsigned char*)&pid,1);
    }
    /* The panel is this display's settings manager: its scale is the Android screen's, so a settings daemon in the guest
     * that took the selection over would put GTK programs at 1x while the panel kept drawing at its own scale. Take it
     * back, and log it - the panel publishes only when something changed, so this is no fight, and the line is how anyone
     * sees that the guest started one. */
    gboolean took=owner!=p->dpi_owner;
    if(took && owner)
        g_message("xdesx-panel: taking _XSETTINGS_S0 over from window 0x%lx: this display's scale is the panel's",owner);
    /* Little-endian XSETTINGS packet on arm64: serial, then each setting (type, name, serial, value), padded to four
     * bytes. GTK programs of Ubuntu draw at a whole window scale (Gdk/WindowScalingFactor: 2 from 200%, 3 at 300%), their
     * icons and images at that density as on a GNOME HiDPI screen, the fonts at Gdk/UnscaledDPI times it; Chrome and
     * Qt read Xft/DPI. xdesx's own GTK (GDK_SCALE=1, session.sh) sizes itself and reads Xft/DPI. */
    guint32 serial=++p->dpi_serial;
    gint32 window_scale=MAX(1,scale/100), unscaled=dpi*1024/window_scale;
    unsigned char packet[256]={0};
    gsize at=12;
    guint32 count=6;
    memcpy(packet+4,&serial,4);memcpy(packet+8,&count,4);
    #define XS_INT(name,v) do{ guint16 n=strlen(name); gint32 value=(v); packet[at]=0; memcpy(packet+at+2,&n,2); \
        memcpy(packet+at+4,name,n); at+=4+((n+3)&~3u); memcpy(packet+at,&serial,4); memcpy(packet+at+4,&value,4); at+=8; }while(0)
    XS_INT("Xft/DPI",dpi*1024);
    XS_INT("Gdk/WindowScalingFactor",window_scale);
    XS_INT("Gdk/UnscaledDPI",unscaled);
    XS_INT("Gtk/CursorThemeSize",cursor_size);
    #undef XS_INT
    const char *names[]={"Net/ThemeName","Gtk/CursorThemeName"};
    const char *values[]={p->dark?"Adwaita-dark":"Adwaita","Xdesx"};
    for (guint i=0;i<G_N_ELEMENTS(names);++i) {
        guint16 n=strlen(names[i]);
        guint32 len=strlen(values[i]);
        packet[at]=1; /* XSETTINGS string */
        memcpy(packet+at+2,&n,2);memcpy(packet+at+4,names[i],n); at+=4+((n+3)&~3u);
        memcpy(packet+at,&serial,4);memcpy(packet+at+4,&len,4); at+=8;
        memcpy(packet+at,values[i],len); at+=(len+3)&~3u;
    }
    Atom prop=XInternAtom(d,"_XSETTINGS_SETTINGS",False);
    XChangeProperty(d,p->dpi_owner,prop,prop,8,PropModeReplace,packet,at);
    if(took){
        XSetSelectionOwner(d,selection,p->dpi_owner,CurrentTime);
        XEvent message={0};
        message.xclient.type=ClientMessage;
        message.xclient.window=root;
        message.xclient.message_type=XInternAtom(d,"MANAGER",False);
        message.xclient.format=32;
        message.xclient.data.l[1]=selection;
        message.xclient.data.l[2]=p->dpi_owner;
        XSendEvent(d,root,False,StructureNotifyMask,&message);
    }
    XFlush(d);
}
