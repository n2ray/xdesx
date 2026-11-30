/* Scrolling over a closed GTK combo belongs to the settings page. */
static gboolean settings_combo_scroll(GtkWidget *combo,GdkEventScroll *event,gpointer unused) {
    gboolean open=FALSE;
    g_object_get(combo,"popup-shown",&open,NULL);
    if(open)return GDK_EVENT_PROPAGATE;
    GtkWidget *page=gtk_widget_get_ancestor(combo,GTK_TYPE_SCROLLED_WINDOW);
    if(page)gtk_widget_event(page,(GdkEvent*)event);
    return GDK_EVENT_STOP;
}

static GtkWidget *settings_combo(GtkWidget *combo) {
    g_signal_connect(combo,"scroll-event",G_CALLBACK(settings_combo_scroll),NULL);
    return combo;
}
