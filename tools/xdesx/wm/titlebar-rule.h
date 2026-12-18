/* The panel and the window manager share the native desktop's private working directory. */
static char *desktopTitlebarPath(const char *klass)
{
    if (!klass || !*klass) return NULL;
    char *key = g_compute_checksum_for_string(G_CHECKSUM_SHA256, klass, -1);
    char *path = g_build_filename("config", "titlebars", key, NULL);
    g_free(key);
    return path;
}
