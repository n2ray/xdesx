static gboolean read_system_palette(Panel *p,const char *wire) {
    if(strlen(wire)!=54 || strspn(wire,"0123456789abcdefABCDEF")!=54 || !strcmp(wire,p->palette))return FALSE;
    g_strlcpy(p->palette,wire,sizeof(p->palette));
    return TRUE;
}

static void style_desktop(Panel *p) {
    const char *rgb=*p->palette?p->palette:p->dark?
        "1213181a1b201e1f25e2e2e9c5c6d044464fb0c6ff2f4578d9e2ff":
        "fffdf8f6f4efedeae3282b30646970d8d5cd235692dce9fa23456d";
    const char *roles[]={"surface","canvas","side","ink","muted","divider","focus_ring","accent","on_selected"};
    GString *colors=g_string_new(NULL);
    for(guint i=0;i<G_N_ELEMENTS(roles);i++)
        g_string_append_printf(colors,"@define-color %s #%.6s; ",roles[i],rgb+6*i);
    const char *settings_colors="@define-color card @surface; @define-color hover mix(@surface,@focus_ring,0.09); @define-color switch_on @focus_ring; "
        "@define-color md_surface @canvas; @define-color md_card @surface; @define-color md_ink @ink; @define-color md_muted @muted; "
        "@define-color md_outline @divider; @define-color md_primary @focus_ring; @define-color md_selected @accent;";
    g_object_set(gtk_settings_get_default(),"gtk-application-prefer-dark-theme",p->dark,NULL);
    char *css=g_strdup_printf("%s %s * {font-family:sans-serif;font-size:%dpx;}"
        "#xdesx-panel,#xdesx-bar,#xdesx-launcher,#xdesx-notifications,#xdesx-volume,#xdesx-settings,menu,popover {background:@surface;color:@ink;}"
        "button,entry,menuitem {color:@ink;} #xdesx-launcher button,#xdesx-notifications button,#xdesx-settings button,popover button,#xdesx-bar button {background:@card;color:@ink;border:0;box-shadow:none;border-radius:6px;padding:4px %dpx;}"
        "#xdesx-volume scale trough {background:@divider;border:0;border-radius:4px;box-shadow:none;min-height:4px;}"
        "#xdesx-volume scale highlight {background:@focus_ring;border:0;border-radius:4px;box-shadow:none;}"
        "#xdesx-volume scale slider {background:@focus_ring;border:1px solid @surface;border-radius:50%%;box-shadow:none;}"
        "#xdesx-volume scale slider:hover,#xdesx-volume scale slider:active {background:@on_selected;}"
        "#xdesx-bar button {background:transparent;padding:0 %dpx;min-height:0;}"
        "#xdesx-bar #xdesx-status-strip button {padding:0 %dpx;min-width:0;}"
        "#xdesx-bar .task {background:@card;} #xdesx-bar .task.active,#xdesx-settings .chosen,#xdesx-launcher button:checked {background:@accent;}"
        "#xdesx-settings button:hover,#xdesx-launcher button:hover,#xdesx-notifications button:hover,#xdesx-bar button:hover,popover button:hover,menuitem:hover {background:@hover;}"
        "#xdesx-settings #settings-nav {background:@surface;} #xdesx-settings #settings-nav row {color:@ink;padding:6px;border-radius:7px;margin:2px 6px;}"
        "#xdesx-settings #settings-nav row:selected {background:@accent;} #xdesx-settings stack {background:@surface;}"
        ".content-card {background:@card;color:@ink;border:1px solid @divider;border-radius:12px;padding:0.9em;} .card-title {font-weight:bold;} #xdesx-settings button,#xdesx-notifications button {background:@surface;border:1px solid @divider;min-height:1.8em;padding:0.28em 0.8em;} #xdesx-settings button.chosen {background:@accent;} .page-title {font-weight:bold;font-size:%dpx;}"
        "#xdesx-settings spinbutton,#xdesx-settings spinbutton entry,#xdesx-settings entry,#xdesx-settings combobox button {background:@surface;color:@ink;border:1px solid @divider;box-shadow:none;caret-color:@ink;}"
        "#xdesx-settings #ssh-key-scroll {background:@card;border:1px solid @divider;border-radius:6px;}"
        "#xdesx-settings #ssh-key-editor,#xdesx-settings #ssh-key-editor text {background:@card;color:@ink;caret-color:@ink;font-family:monospace;}"
        "#xdesx-settings #ssh-key-editor text selection {background:@accent;color:@ink;}"
        "#xdesx-settings spinbutton selection,#xdesx-settings entry selection,menu menuitem:hover,window.completion-popup treeview:selected {background:@accent;color:@ink;}"
        "#xdesx-settings switch {background:@divider;color:@ink;border:1px solid @muted;box-shadow:none;}"
        "#xdesx-settings switch:checked {background:@switch_on;border-color:@switch_on;color:white;}"
        "#xdesx-notifications .notify-group {background:@card;color:@ink;border:1px solid @divider;border-radius:12px;padding:0.45em;}"
        "#xdesx-notifications button.notify-heading,#xdesx-notifications button.notify-body {background:transparent;color:@ink;border:0;box-shadow:none;padding:0.4em;}"
        "#xdesx-notifications button.notify-heading:disabled,#xdesx-notifications button.notify-body:disabled {color:@ink;opacity:1;}"
        "#xdesx-notifications button.notify-body:hover,#xdesx-notifications button.notify-heading:hover {background:@hover;}"
        "#xdesx-notifications button:focus {outline:2px solid @focus_ring;outline-offset:-2px;}"
        "#xdesx-notifications .notify-time {color:@muted;font-size:0.87em;} #xdesx-notifications .notify-dot {color:@focus_ring;font-size:0.72em;}"
        "#xdesx-notifications .notify-avatar {background:@accent;color:@ink;border-radius:7px;min-width:1.7em;min-height:1.7em;}"
        "#xdesx-settings switch slider {background:@card;border:1px solid @muted;box-shadow:none;}"
        "#xdesx-settings switch:checked slider {background:white;border-color:white;}"
        "#xdesx-settings button:disabled,#xdesx-settings spinbutton:disabled,#xdesx-settings spinbutton:disabled entry,#xdesx-settings entry:disabled,#xdesx-settings switch:disabled {color:@muted;background:@card;border-color:@divider;}"
        "#xdesx-settings button:focus,#xdesx-settings entry:focus,#xdesx-settings switch:focus {border-color:@focus_ring;}"
        "#xdesx-settings .dialog-action-area,#xdesx-settings .dialog-action-box {background:@surface;color:@ink;}"
        "window.completion-popup,window.completion-popup treeview,menu menuitem {background:@surface;color:@ink;}"
        /* A long menu's scroll arrows (the UI size list) are their own nodes, white in Adwaita's light colours */
        "menu arrow,.menu arrow {background:@surface;color:@ink;border-color:@surface;}"
        "menu arrow:hover,.menu arrow:hover {background:@hover;} menu arrow:disabled,.menu arrow:disabled {color:alpha(@ink,0.3);}"
        ".guide-heading {font-weight:bold;font-size:1.18em;margin-bottom:0.25em;} .guide-marker {font-weight:bold;color:@ink;background:@accent;border-radius:6px;min-width:1.55em;padding:0.1em;}"
        "#xdesx-settings button.add-device {background:@card;border:1px dashed @divider;border-radius:12px;} #xdesx-settings button.add-device:hover {background:@hover;} .add-symbol {font-size:2em;color:@ink;}"
        "#xdesx-launcher #xdesx-power {color:%s;font-weight:bold;} #xdesx-launcher entry {background:@card;color:@ink;}"
        "#category-content {background:@surface;} #xdesx-launcher #category-tabs button:checked {background:@accent;color:@on_selected;font-weight:600;}"
        "#xdesx-launcher #category-tabs button {background:transparent;border-radius:3px;}"
        "#xdesx-launcher button.app-tile {padding:%dpx;background:transparent;}"
        "#xdesx-launcher button.app-tile:hover,#xdesx-launcher button.app-tile:focus {background:@hover;}"
        "#xdesx-settings {background:@md_surface;color:@md_ink;}"
        "#xdesx-settings #settings-nav {background:@side;} #xdesx-settings stack {background:@canvas;}"
        "#xdesx-settings #settings-nav row {color:@md_muted;border-radius:0.22em;padding:0.55em 0.85em;margin:2px 4px;}"
        "#xdesx-settings #settings-nav row:selected {background:@md_selected;color:@on_selected;font-weight:600;} "
        "#xdesx-settings .content-card {background:@md_card;color:@md_ink;border:1px solid @divider;border-radius:0.32em;padding:1em;}"
        "#xdesx-settings .card-title {font-weight:600;color:@md_ink;}"
        "#xdesx-settings .page-title {font-weight:600;color:@md_ink;}"
        "#xdesx-settings button,#xdesx-settings combobox button {background:@md_card;color:@md_primary;border:1px solid @md_outline;border-radius:0.22em;min-height:1.95em;padding:0.25em 0.85em;}"
        "#xdesx-settings entry {background:@md_surface;color:@md_ink;border:1px solid @md_outline;border-radius:0.22em;}"
        "#xdesx-settings button:hover,#xdesx-settings #settings-nav row:hover {background:mix(@md_card,@md_primary,0.10);}"
        "#xdesx-settings button:active {background:mix(@md_card,@md_primary,0.18);}"
        "#xdesx-settings button.chosen,#xdesx-settings button:checked {background:@md_selected;color:@on_selected;border-color:transparent;font-weight:600;}"
        "#xdesx-settings button:focus,#xdesx-settings entry:focus,#xdesx-settings switch:focus {outline:2px solid @md_primary;outline-offset:-2px;}"
        "#xdesx-settings button:disabled,#xdesx-settings entry:disabled {background:@md_card;color:@md_muted;border-color:@md_outline;opacity:0.60;}"
        "#xdesx-bar .task,#xdesx-launcher button.app-tile {border-radius:0.22em;} #xdesx-bar .task.active {background:@accent;color:@on_selected;font-weight:600;}"
        "#xdesx-bar .task.attention {font-weight:600;box-shadow:inset 0 -0.2em @focus_ring;}"
        "#settings-nav .settings-group {color:@muted;font-size:0.85em;font-weight:600;margin:0.8em 0.9em 0.25em;}"
        "#xdesx-panel {border-bottom:1px solid @divider;}"
        "#xdesx-notifications {border:0;border-radius:0;box-shadow:none;}"
        "#xdesx-launcher {border:0;border-radius:0 0 0.5em 0.5em;box-shadow:none;}"
        "#xdesx-volume,menu,popover {border:1px solid mix(@surface,@ink,0.16);}"
        "#xdesx-volume,popover {border-radius:0.5em;}"
        /* GtkMenu uses a rectangular X window, including nested task menus. */
        "menu {border-radius:0;box-shadow:none;}"
        "dialog#xdesx-settings {border:1px solid @divider;}"
        "#xdesx-launcher entry:focus {border-color:@focus_ring;}"
        "menuitem {padding:0.35em 0.65em;}",colors->str,settings_colors,14*p->scale/100,8*p->scale/100,8*p->scale/100,(5*p->scale+50)/100,22*p->scale/100,p->dark?"#ff827b":"#ba322e",7*p->scale/100);
    gtk_css_provider_load_from_data(p->css,css,-1,NULL);
    g_string_free(colors,TRUE);
    g_free(css);
}
