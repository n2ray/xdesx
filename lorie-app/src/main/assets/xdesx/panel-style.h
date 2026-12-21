#include "panel-theme.h"

static gboolean read_system_palette(Panel *p,const char *wire) {
    if(strlen(wire)!=6*G_N_ELEMENTS(panel_roles) || strspn(wire,"0123456789abcdefABCDEF")!=6*G_N_ELEMENTS(panel_roles) || !strcmp(wire,p->palette))return FALSE;
    g_strlcpy(p->palette,wire,sizeof(p->palette));
    return TRUE;
}

static char *desktop_css(const Panel *p) {
    const char *rgb=*p->palette?p->palette:panel_defaults[!!p->dark];
    GString *colors=g_string_new(NULL);
    for(guint i=0;i<G_N_ELEMENTS(panel_roles);i++)
        g_string_append_printf(colors,"@define-color %s #%.6s; ",panel_roles[i],rgb+6*i);
    const char *settings_colors="@define-color card @surface; @define-color hover mix(@surface,@focus_ring,0.09); @define-color switch_on @focus_ring; "
        "@define-color md_surface @canvas; @define-color md_card @surface; @define-color md_ink @ink; @define-color md_muted @muted; "
        "@define-color md_outline @divider; @define-color md_primary @focus_ring; @define-color md_selected @accent;";
    char *css=g_strdup_printf("%s %s * {font-family:sans-serif;font-size:%dpx;}"
        "#xdesx-panel,#xdesx-bar,#xdesx-launcher,#xdesx-notifications,#xdesx-volume,#xdesx-settings,menu,popover {background:@surface;color:@ink;}"
        "button,entry,menuitem {color:@ink;} #xdesx-launcher button,#xdesx-notifications button,#xdesx-settings button,popover button,#xdesx-bar button {background:@card;color:@ink;border:0;box-shadow:none;border-radius:5px;padding:4px %dpx;}"
        "#xdesx-volume scale trough {background:@divider;border:0;border-radius:4px;box-shadow:none;min-height:4px;}"
        "#xdesx-volume scale highlight {background:@focus_ring;border:0;border-radius:4px;box-shadow:none;}"
        "#xdesx-volume scale slider {background:@focus_ring;border:1px solid @surface;border-radius:50%%;box-shadow:none;}"
        "#xdesx-volume scale slider:hover,#xdesx-volume scale slider:active {background:@on_selected;}"
        "#xdesx-bar button {background:transparent;padding:0 %dpx;min-height:0;}"
        "#xdesx-bar #xdesx-status-strip button {padding:0 %dpx;min-width:0;}"
        "#xdesx-bar .task {background:transparent;} #xdesx-bar .task.active,#xdesx-settings .chosen,#xdesx-launcher button:checked {background:@accent;}"
        "#xdesx-settings button:hover,#xdesx-launcher button:hover,#xdesx-notifications button:hover,#xdesx-bar button:hover,popover button:hover,menuitem:hover {background:@hover;}"
        "#xdesx-settings #settings-nav {background:@surface;} #xdesx-settings #settings-nav row {color:@ink;padding:6px;border-radius:5px;margin:2px 6px;}"
        "#xdesx-settings #settings-nav row:selected {background:@accent;} #xdesx-settings stack {background:@surface;}"
        ".content-card {background:@card;color:@ink;border:1px solid @divider;border-radius:6px;padding:0.9em;} .card-title {font-weight:bold;} #xdesx-settings button,#xdesx-notifications button {background:@surface;border:1px solid @divider;min-height:1.8em;padding:0.28em 0.8em;} #xdesx-settings button.chosen {background:@accent;} .page-title {font-weight:bold;font-size:%dpx;}"
        "#xdesx-settings spinbutton,#xdesx-settings spinbutton entry,#xdesx-settings entry,#xdesx-settings combobox button {background:@surface;color:@ink;border:1px solid @divider;box-shadow:none;caret-color:@ink;}"
        "#xdesx-settings #ssh-key-scroll {background:@card;border:1px solid @divider;border-radius:6px;}"
        "#xdesx-settings #ssh-key-editor,#xdesx-settings #ssh-key-editor text {background:@card;color:@ink;caret-color:@ink;font-family:monospace;}"
        "#xdesx-settings #ssh-key-editor text selection {background:@accent;color:@ink;}"
        "#xdesx-settings spinbutton selection,#xdesx-settings entry selection,menu menuitem:hover,window.completion-popup treeview:selected {background:@accent;color:@ink;}"
        "#xdesx-settings switch {background:@divider;color:@ink;border:1px solid @muted;box-shadow:none;}"
        "#xdesx-settings switch:checked {background:@switch_on;border-color:@switch_on;color:white;}"
        "#xdesx-notifications .notify-group {background:@card;color:@ink;border:1px solid @divider;border-radius:6px;padding:0.45em;}"
        "#xdesx-notifications button.notify-heading,#xdesx-notifications button.notify-body {background:transparent;color:@ink;border:0;box-shadow:none;padding:0.4em;}"
        "#xdesx-notifications button.notify-heading:disabled,#xdesx-notifications button.notify-body:disabled {color:@ink;opacity:1;}"
        "#xdesx-notifications button.notify-body:hover,#xdesx-notifications button.notify-heading:hover {background:@hover;}"
        "#xdesx-notifications button:focus {outline:2px solid @focus_ring;outline-offset:-2px;}"
        "#xdesx-notifications .notify-time {color:@muted;font-size:0.87em;} #xdesx-notifications .notify-dot {color:@focus_ring;font-size:0.72em;}"
        "#xdesx-notifications .notify-avatar {background:@accent;color:@ink;border-radius:5px;min-width:1.7em;min-height:1.7em;}"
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
        "#xdesx-settings button.add-device {background:@card;border:1px dashed @divider;border-radius:6px;} #xdesx-settings button.add-device:hover {background:@hover;} .add-symbol {font-size:2em;color:@ink;}"
        "#xdesx-launcher #xdesx-power {color:%s;font-weight:bold;} #xdesx-launcher entry {background:@card;color:@ink;}"
        "#category-content {background:@side;} #xdesx-launcher #category-tabs button:checked {background:@accent;color:@on_selected;font-weight:600;}"
        "#xdesx-launcher #category-tabs button {background:transparent;border-radius:3px;}"
        "#xdesx-launcher button.app-tile {padding:%dpx;background:transparent;}"
        "#xdesx-launcher button.app-tile:hover,#xdesx-launcher button.app-tile:focus {background:@hover;}"
        "#xdesx-settings {background:@md_surface;color:@md_ink;}"
        "#xdesx-settings #settings-nav {background:@side;} #xdesx-settings stack {background:@canvas;}"
        "#xdesx-settings .widget-card {background:@md_card;border:1px solid @md_outline;border-radius:0.3em;padding:1em;}"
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
        "#xdesx-panel,#xdesx-bar,#xdesx-launcher,#xdesx-notifications,#xdesx-volume {background:@side;}"
        "#xdesx-panel {border-bottom:1px solid @divider;}"
        "#xdesx-bar .task.active {box-shadow:inset 0 -2px @focus_ring;}"
        "#xdesx-bar #task-count,#xdesx-bar #task-dot {background:@ink;color:@surface;border-radius:50%%;padding:0;font-size:0.72em;font-weight:600;}"
        "#xdesx-bar #task-dot {font-size:1px;}"
        "#xdesx-launcher entry {background:@canvas;color:@ink;border:1px solid @divider;border-radius:5px;box-shadow:none;}"
        "#xdesx-launcher #category-tabs button {padding:0.38em 0.6em;border-radius:5px;}"
        "#xdesx-settings #settings-nav row:selected {box-shadow:inset 3px 0 @focus_ring;}"
        /* A heavier checked label moves the button and its attached GtkMenu on first open. */
        "#xdesx-settings combobox button:checked {font-weight:normal;}"
        "#xdesx-settings #linux-tabs button {background:transparent;color:@ink;border:0;border-bottom:2px solid transparent;border-radius:0;padding:0.35em 0.62em;font-weight:normal;}"
        "#xdesx-settings #linux-tabs button:checked {color:@md_primary;border-bottom-color:@md_primary;font-weight:normal;}"
        "#xdesx-settings button.primary {background:@md_primary;color:@md_card;border-color:transparent;font-weight:600;}"
        "#xdesx-settings button.primary:hover {background:mix(@md_primary,@ink,0.12);}"
        "#xdesx-settings button.primary:disabled {background:@md_outline;color:@muted;}"
        "#xdesx-settings button.wall-card {padding:5px;font-size:0.94em;background:@md_card;}"
        "#xdesx-settings button.wall-chip {padding:2px;min-width:0;min-height:0;}"
        "#xdesx-settings button.wall-card.chosen,#xdesx-settings button.wall-chip.chosen {border-color:@md_primary;color:@md_primary;background:@md_card;}"
        "#xdesx-settings button.destructive {color:@md_ink;}"
        "menu,menuitem {transition:none;}"
        "#xdesx-settings combobox arrow {margin:0 0.35em 0 0.65em;}"
        "#xdesx-bar button,#xdesx-launcher button,#xdesx-settings button,#xdesx-notifications button {transition:none;}"
        "#xdesx-controls,#xdesx-notifications {background:@canvas;color:@ink;border:1px solid @divider;border-radius:0.5em;box-shadow:none;}"
        "#xdesx-controls button {background:@card;color:@ink;border:1px solid @divider;border-radius:5px;padding:0.45em 0.75em;transition:none;}"
        "#xdesx-controls button:checked,#xdesx-controls button.chosen {background:@md_selected;border-color:@md_selected;color:@on_selected;}"
        "#xdesx-controls button.quick-tile {padding:0.75em 0.6em;} .tile-state {font-size:0.86em;}"
        "#xdesx-controls .charge-level {font-size:2.4em;font-weight:600;}"
        "#xdesx-controls #month-grid button {background:transparent;color:@ink;border:0;padding:0.25em;min-width:1.75em;min-height:1.7em;}"
        "#xdesx-controls #month-grid button:hover {background:@hover;}"
        "#xdesx-controls #month-grid button.chosen {background:@focus_ring;color:@surface;}"
        "#xdesx-launcher #view-options {background:@canvas;border-radius:4px;padding:2px;}"
        "#xdesx-launcher #view-options button {padding:0.28em 0.5em;} #xdesx-launcher #view-options button:checked {background:@card;color:@on_selected;}"
        "#xdesx-launcher #launcher-footer {border-top:1px solid @divider;padding-top:0.5em;} #xdesx-launcher #launcher-footer button {background:transparent;}"
        "#xdesx-launcher #launcher-footer button:hover {background:@hover;}"
        "#xdesx-controls switch,#xdesx-notifications switch {background:@divider;color:@ink;border:1px solid @muted;box-shadow:none;}"
        "#xdesx-controls switch slider,#xdesx-notifications switch slider {background:@card;border:1px solid @muted;box-shadow:none;}"
        "#xdesx-controls button:hover {background:@hover;}"
        "#xdesx-controls scale trough,#xdesx-settings scale trough {background:@divider;min-height:4px;box-shadow:none;}"
        "#xdesx-controls scale highlight,#xdesx-settings scale highlight {background:@focus_ring;}"
        "#xdesx-controls switch:checked,#xdesx-notifications switch:checked {background:@focus_ring;}"
        "#xdesx-settings button.device-action {background:transparent;border:0;padding:0.35em 0.48em;} #xdesx-settings button.device-action:hover {background:@hover;}"
        "#xdesx-settings .device-host {color:@muted;font-size:0.9em;}"
        "#xdesx-settings .content-card {padding:0.78em 1em;border-radius:6px;}"
        "#xdesx-settings #settings-nav row {min-height:1.75em;}"
        "#xdesx-notifications .notify-group {background:@surface;border:1px solid @divider;padding:0.7em;}"
        "#xdesx-launcher {border:1px solid @divider;border-radius:0.5em;box-shadow:none;}"
        "#xdesx-volume,menu,popover {border:1px solid mix(@surface,@ink,0.16);}"
        "#xdesx-volume,popover {border-radius:0.5em;}"
        /* GtkMenu uses a rectangular X window, including nested task menus. */
        "menu {border-radius:0;box-shadow:none;}"
        "dialog#xdesx-settings {border:1px solid @divider;}"
        "#xdesx-launcher entry:focus {border-color:@focus_ring;}"
        "menuitem {padding:0.35em 0.65em;}",colors->str,settings_colors,PANEL_BODY_SIZE*p->scale/100,8*p->scale/100,8*p->scale/100,(5*p->scale+50)/100,22*p->scale/100,panel_quit[!!p->dark],7*p->scale/100);
    g_string_free(colors,TRUE);
    return css;
}

static void apply_desktop_style(Panel *p,gboolean compact) {
    g_object_set(gtk_settings_get_default(),"gtk-application-prefer-dark-theme",p->dark,NULL);
    char *css=desktop_css(p);
    if(compact){
        char *base=css;
        css=g_strconcat(base,
            "menuitem {padding:0.18em 0.55em;} #xdesx-settings #settings-nav row {min-height:1.45em;padding:0.28em 0.7em;}"
            "#xdesx-settings .content-card,#xdesx-settings .widget-card {padding:0.55em 0.75em;}"
            "#xdesx-launcher button.app-tile {padding:0.15em 0.3em;} #xdesx-notifications .notify-group {padding:0.35em;}",NULL);
        g_free(base);
    }
    gtk_css_provider_load_from_data(p->css,css,-1,NULL);
    g_free(css);
}
