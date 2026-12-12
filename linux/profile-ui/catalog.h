/* ---- Import from GitHub ------------------------------------------------
 *
 * `xdesx-run catalog ...` publishes ready-made profiles. `list` prints one
 * UTF-8 TSV row per profile: app id, file name, display name, tested setup.
 * `preview APPID FILE` prints the canonical TOML and `apply APPID` takes
 * that TOML on stdin. Both network steps run as GSubprocess with a pipe, so
 * the dialogs stay responsive; every argument is one argv element and no
 * shell is involved. The catalog is filtered to the apps installed here, so
 * the installed list is reloaded before it is read. */

#define RESPONSE_RETRY 100

enum {
    CATALOG_PREVIEW,
    CATALOG_APPLY,
    CATALOG_REPLACE
};

/* Where a preview gets its bytes: the published catalog, or one file in
 * Phone storage that `profile preview BASENAME` resolves. */
enum {
    PROFILE_SOURCE_CATALOG,
    PROFILE_SOURCE_LOCAL
};

typedef struct {
    gchar *id;
    gchar *filename;
    gchar *name;
    gchar *tested;
} CatalogEntry;

typedef struct {
    gint refs;
    App *app;
    GtkWidget *dialog;
    GtkWidget *view;
    GtkListStore *store;
    GtkWidget *ok;
    GtkWidget *retry;
    GtkWidget *cancel_button;
    GtkWidget *status;
    GtkWidget *spinner;
    GHashTable *installed;     /* app IDs found in app->row_ids */
    GPtrArray *entries;
    GCancellable *cancel;
    GSubprocess *subprocess;
    gboolean loading;
    gboolean empty_catalog;    /* the catalog listed no rows at all, not merely none that are installed */
} ListFlow;

typedef struct {
    gint refs;
    App *app;
    GtkWidget *dialog;
    GtkWidget *spinner;
    GtkWidget *status;
    GtkWidget *apply;
    GtkWidget *retry;
    GtkWidget *cancel_button;
    GtkWidget *name_value;
    GtkWidget *id_value;
    GtkWidget *tested_value;
    GtkWidget *notes_value;
    GtkWidget *gpu_value;
    GtkWidget *toml_view;
    gchar *id;
    gchar *filename;
    gchar *name;
    gchar *tested;
    GBytes *toml;              /* exactly the bytes the preview printed */
    GCancellable *cancel;
    GSubprocess *subprocess;
    gint mode;
    gint source;
    gboolean loading;
    gboolean applying;
    gboolean gating;           /* the dependency gate owns the next click */
} PreviewFlow;

static void preview_flow_unref(PreviewFlow *flow);
static void list_flow_unref(ListFlow *flow);
static GtkWidget *make_label(const gchar *text, gfloat xalign);

/* The catalog prints plain text, but a field is shown either way: control
 * characters become spaces so one row can never break the layout. */
static gchar *
sanitize_field(const gchar *raw)
{
    gchar *clean = g_utf8_make_valid(raw ? raw : "", -1);

    for (gchar *p = clean; *p; p++)
        if ((guchar)*p < 0x20 || (guchar)*p == 0x7F)
            *p = ' ';
    g_strstrip(clean);
    return clean;
}

static void
catalog_entry_free(gpointer data)
{
    CatalogEntry *entry = data;

    if (!entry)
        return;
    g_free(entry->id);
    g_free(entry->filename);
    g_free(entry->name);
    g_free(entry->tested);
    g_free(entry);
}

static gboolean
valid_catalog_file(const gchar *name)
{
    const gchar *separator = strrchr(name, '@');
    if (!separator || strlen(separator + 1) != 64)
        return FALSE;
    for (const gchar *c = separator + 1; *c; c++)
        if (!g_ascii_isxdigit(*c))
            return FALSE;
    g_autofree gchar *file = g_strndup(name, separator - name);
    return valid_filename(file) && g_str_has_suffix(file, ".toml");
}

static gint
compare_catalog_entries(gconstpointer left, gconstpointer right)
{
    const CatalogEntry *a = *(CatalogEntry * const *)left;
    const CatalogEntry *b = *(CatalogEntry * const *)right;

    return g_utf8_collate(a->name, b->name);
}

/* A catalog answer with no rows at all: the repository publishes none. A row that is filtered out below (an app that
 * is not installed here) is a different state and is reported as such. */
static gboolean
catalog_without_rows(const gchar *text)
{
    for (const gchar *p = text; *p; p++)
        if (!g_ascii_isspace(*p))
            return FALSE;
    return TRUE;
}

/* One row is id, file name, display name and tested setup, tab separated.
 * Anything else (a short line, a bad ID, an unknown file name, an app that
 * is not installed here, a repeated ID) is skipped instead of shown. */
static GPtrArray *
parse_catalog_entries(const gchar *text, GHashTable *installed)
{
    GPtrArray *entries = g_ptr_array_new_with_free_func(catalog_entry_free);
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    gchar **lines = g_strsplit(text ? text : "", "\n", -1);

    for (guint i = 0; lines[i]; i++) {
        gchar *line = lines[i];
        gchar **fields;
        CatalogEntry *entry;

        g_strchomp(line);
        if (!*line)
            continue;
        fields = g_strsplit(line, "\t", -1);
        if (g_strv_length(fields) != 4) {
            g_strfreev(fields);
            continue;
        }
        entry = g_new0(CatalogEntry, 1);
        entry->id = sanitize_field(fields[0]);
        entry->filename = sanitize_field(fields[1]);
        entry->name = sanitize_field(fields[2]);
        entry->tested = sanitize_field(fields[3]);
        g_strfreev(fields);

        if (!valid_id(entry->id) || !valid_catalog_file(entry->filename) ||
            !g_hash_table_contains(installed, entry->id) ||
            g_hash_table_contains(seen, entry->filename)) {
            catalog_entry_free(entry);
            continue;
        }
        g_hash_table_add(seen, g_strdup(entry->filename));
        if (!*entry->name) {
            g_free(entry->name);
            entry->name = g_strdup(entry->id);
        }
        g_ptr_array_add(entries, entry);
    }
    g_strfreev(lines);
    g_hash_table_destroy(seen);
    g_ptr_array_sort(entries, compare_catalog_entries);
    return entries;
}

/* A copy of the IDs currently listed: the catalog is filtered against what
 * is installed before the dialog opens. */
static GHashTable *
installed_ids(App *app)
{
    GHashTable *set = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GHashTableIter iter;
    gpointer value;

    if (!app->row_ids)
        return set;
    g_hash_table_iter_init(&iter, app->row_ids);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        g_hash_table_add(set, g_strdup(value));
    return set;
}

/* Command output is read as bytes: the profile is applied with exactly the
 * bytes the preview printed. NULL means the text was not valid UTF-8. */
static gchar *
catalog_text(GBytes *bytes)
{
    const gchar *data;
    gsize size;

    if (!bytes)
        return g_strdup("");
    data = g_bytes_get_data(bytes, &size);
    if (size == 0)
        return g_strdup("");
    if (memchr(data, '\0', size) || !g_utf8_validate(data, (gssize)size, NULL))
        return NULL;
    return g_strndup(data, size);
}

static gchar *
catalog_error_line(GBytes *err, GBytes *out)
{
    GBytes *sources[2] = { err, out };

    for (guint i = 0; i < G_N_ELEMENTS(sources); i++) {
        gchar *text = catalog_text(sources[i]);
        gchar *line;
        gchar *clean;

        if (!text)
            continue;
        line = first_line(text);
        g_free(text);
        if (!line)
            continue;
        clean = sanitize_field(line);
        g_free(line);
        if (*clean)
            return clean;
        g_free(clean);
    }
    return NULL;
}

static void
list_flow_ref(ListFlow *flow)
{
    g_atomic_int_inc(&flow->refs);
}

static void
list_flow_unref(ListFlow *flow)
{
    if (!flow || !g_atomic_int_dec_and_test(&flow->refs))
        return;
    g_clear_object(&flow->cancel);
    g_clear_object(&flow->subprocess);
    g_clear_pointer(&flow->installed, g_hash_table_unref);
    g_clear_pointer(&flow->entries, g_ptr_array_unref);
    g_free(flow);
}

static void
preview_flow_ref(PreviewFlow *flow)
{
    g_atomic_int_inc(&flow->refs);
}

static void
preview_flow_unref(PreviewFlow *flow)
{
    if (!flow || !g_atomic_int_dec_and_test(&flow->refs))
        return;
    g_clear_object(&flow->cancel);
    g_clear_object(&flow->subprocess);
    g_clear_pointer(&flow->toml, g_bytes_unref);
    g_free(flow->id);
    g_free(flow->filename);
    g_free(flow->name);
    g_free(flow->tested);
    g_free(flow);
}

static void
list_status(ListFlow *flow, gboolean error, const gchar *format, ...)
{
    va_list args;
    gchar *message;
    GtkStyleContext *context;

    if (!flow->dialog)
        return;
    va_start(args, format);
    message = g_strdup_vprintf(format, args);
    va_end(args);

    context = gtk_widget_get_style_context(flow->status);
    if (error)
        gtk_style_context_add_class(context, "xdesx-error");
    else
        gtk_style_context_remove_class(context, "xdesx-error");
    gtk_label_set_text(GTK_LABEL(flow->status), message);
    g_free(message);
}

static void
preview_status(PreviewFlow *flow, gboolean error, const gchar *format, ...)
{
    va_list args;
    gchar *message;
    GtkStyleContext *context;

    if (!flow->dialog)
        return;
    va_start(args, format);
    message = g_strdup_vprintf(format, args);
    va_end(args);

    context = gtk_widget_get_style_context(flow->status);
    if (error)
        gtk_style_context_add_class(context, "xdesx-error");
    else
        gtk_style_context_remove_class(context, "xdesx-error");
    gtk_label_set_text(GTK_LABEL(flow->status), message);
    g_free(message);
}

static void
list_show_entries(ListFlow *flow)
{
    GtkTreeIter iter;
    GtkTreeSelection *selection;

    gtk_list_store_clear(flow->store);
    for (guint i = 0; i < flow->entries->len; i++) {
        CatalogEntry *entry = g_ptr_array_index(flow->entries, i);

        gtk_list_store_append(flow->store, &iter);
        gtk_list_store_set(flow->store, &iter,
                           0, entry->name,
                           1, entry->id,
                           2, *entry->tested ? entry->tested
                                             : tr("Not tested", "未测试"),
                           3, entry->filename,
                           -1);
    }

    if (flow->entries->len == 0) {
        if (g_hash_table_size(flow->installed) == 0)
            list_status(flow, FALSE, "%s",
                        tr("No installed desktop apps were found, so there is nothing to match.",
                           "没有找到已安装的桌面应用，无法匹配配置。"));
        else if (flow->empty_catalog)
            list_status(flow, FALSE, "%s",
                        tr("The catalog publishes no profiles yet.",
                           "配置库还没有发布配置。"));
        else
            list_status(flow, FALSE, "%s",
                        tr("The catalog lists no profile for the apps installed here.",
                           "目录中没有适用于此处已安装应用的配置。"));
        return;
    }

    selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(flow->view));
    if (gtk_tree_model_get_iter_first(GTK_TREE_MODEL(flow->store), &iter))
        gtk_tree_selection_select_iter(selection, &iter);
    gtk_widget_set_sensitive(flow->ok, TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(flow->dialog), GTK_RESPONSE_ACCEPT);
    list_status(flow, FALSE,
                tr("%u profiles are available for the apps installed here.",
                   "有 %u 个配置适用于此处已安装的应用。"),
                flow->entries->len);
}

static void
list_command_done(GObject *source, GAsyncResult *result, gpointer user_data)
{
    ListFlow *flow = user_data;
    GError *error = NULL;
    GBytes *out = NULL;
    GBytes *err = NULL;
    gboolean finished;
    gint status = -1;

    finished = g_subprocess_communicate_finish(G_SUBPROCESS(source), result,
                                               &out, &err, &error);
    g_clear_object(&flow->subprocess);
    flow->loading = FALSE;

    if (!flow->dialog) {
        g_clear_error(&error);
        g_clear_pointer(&out, g_bytes_unref);
        g_clear_pointer(&err, g_bytes_unref);
        list_flow_unref(flow);
        return;
    }

    gtk_spinner_stop(GTK_SPINNER(flow->spinner));
    gtk_widget_set_sensitive(flow->retry, TRUE);

    if (!finished) {
        if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            list_status(flow, FALSE, "%s",
                        tr("Loading was cancelled.", "已取消读取。"));
        else
            list_status(flow, TRUE, "%s",
                        error && error->message
                            ? error->message
                            : tr("The catalog command failed.",
                                 "目录命令执行失败。"));
    } else {
        status = g_subprocess_get_if_exited(G_SUBPROCESS(source))
                     ? g_subprocess_get_exit_status(G_SUBPROCESS(source))
                     : -1;
        if (status == 0) {
            gchar *text = catalog_text(out);

            if (!text) {
                list_status(flow, TRUE, "%s",
                            tr("The catalog returned text that is not UTF-8.",
                               "目录返回了非 UTF-8 的文本。"));
            } else {
                g_clear_pointer(&flow->entries, g_ptr_array_unref);
                flow->empty_catalog = catalog_without_rows(text);
                flow->entries = parse_catalog_entries(text, flow->installed);
                list_show_entries(flow);
                g_free(text);
            }
        } else {
            gchar *detail = catalog_error_line(err, out);

            if (detail) {
                list_status(flow, TRUE, "%s", detail);
                g_free(detail);
            } else {
                list_status(flow, TRUE,
                            tr("The catalog command failed (status %d).",
                               "目录命令执行失败（状态 %d）。"), status);
            }
        }
    }

    g_clear_error(&error);
    g_clear_pointer(&out, g_bytes_unref);
    g_clear_pointer(&err, g_bytes_unref);
    list_flow_unref(flow);
}

static void
list_command_start(ListFlow *flow)
{
    const gchar *argv[] = { RUN_TOOL, "catalog", "list", NULL };
    GError *error = NULL;
    GSubprocess *subprocess;

    if (!g_file_test(RUN_TOOL, G_FILE_TEST_IS_EXECUTABLE)) {
        list_status(flow, TRUE, "%s",
                    tr("The profile command is not installed (/usr/local/bin/xdesx-run). Run the xdesx Ubuntu session again.",
                       "配置命令未安装（/usr/local/bin/xdesx-run）。请重新启动 Ubuntu 会话。"));
        return;
    }

    subprocess = g_subprocess_newv((const gchar * const *)argv,
                                   G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                   G_SUBPROCESS_FLAGS_STDERR_PIPE,
                                   &error);
    if (!subprocess) {
        list_status(flow, TRUE, "%s",
                    error ? error->message
                          : tr("The catalog command could not start.",
                               "无法启动目录命令。"));
        if (error)
            g_error_free(error);
        return;
    }

    g_clear_object(&flow->cancel);
    flow->cancel = g_cancellable_new();
    g_clear_object(&flow->subprocess);
    flow->subprocess = g_object_ref(subprocess);
    g_clear_pointer(&flow->entries, g_ptr_array_unref);
    gtk_list_store_clear(flow->store);

    flow->loading = TRUE;
    gtk_widget_set_sensitive(flow->ok, FALSE);
    gtk_widget_set_sensitive(flow->retry, FALSE);
    gtk_widget_set_sensitive(flow->cancel_button, TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(flow->dialog), GTK_RESPONSE_CANCEL);
    gtk_spinner_start(GTK_SPINNER(flow->spinner));
    list_status(flow, FALSE, "%s",
                tr("Loading profiles from GitHub…", "正在从 GitHub 读取配置…"));

    list_flow_ref(flow);
    g_subprocess_communicate_async(subprocess, NULL, flow->cancel,
                                   list_command_done, flow);
    g_object_unref(subprocess);
}

static void
on_list_row_activated(GtkTreeView *view, GtkTreePath *path,
                      GtkTreeViewColumn *column, gpointer user_data)
{
    ListFlow *flow = user_data;

    (void)path;
    (void)column;
    if (!flow->dialog || flow->loading)
        return;
    if (gtk_tree_selection_get_selected(gtk_tree_view_get_selection(view),
                                        NULL, NULL))
        gtk_dialog_response(GTK_DIALOG(flow->dialog), GTK_RESPONSE_ACCEPT);
}

static void
on_list_selection_changed(GtkTreeSelection *selection, gpointer user_data)
{
    ListFlow *flow = user_data;
    gboolean selected;

    if (!flow->dialog)
        return;
    selected = gtk_tree_selection_get_selected(selection, NULL, NULL);
    gtk_widget_set_sensitive(flow->ok, selected && !flow->loading);
}

static void
list_stop_command(ListFlow *flow)
{
    if (!flow->subprocess)
        return;
    if (flow->cancel)
        g_cancellable_cancel(flow->cancel);
    g_subprocess_force_exit(flow->subprocess);
}

static void
on_list_destroy(GtkWidget *widget, gpointer user_data)
{
    ListFlow *flow = user_data;

    if (flow->dialog != widget)
        return;    /* the response handler already let go of the dialog */
    flow->dialog = NULL;
    list_stop_command(flow);
    list_flow_unref(flow);
}

static void
catalog_preview_open(App *app, const gchar *id, const gchar *filename,
                     const gchar *name, const gchar *tested);
static void
preview_dialog_open(App *app, gint source, const gchar *id,
                    const gchar *filename, const gchar *name,
                    const gchar *tested);

static void
on_list_response(GtkDialog *dialog, gint response, gpointer user_data)
{
    ListFlow *flow = user_data;
    GtkWidget *widget = flow->dialog;

    (void)dialog;
    if (!widget)
        return;

    if (response == GTK_RESPONSE_ACCEPT) {
        GtkTreeIter iter;
        gchar *id = NULL;
        gchar *filename = NULL;
        gchar *name = NULL;
        gchar *tested = NULL;

        if (flow->loading)
            return;
        if (!gtk_tree_selection_get_selected(
                gtk_tree_view_get_selection(GTK_TREE_VIEW(flow->view)),
                NULL, &iter))
            return;
        gtk_tree_model_get(GTK_TREE_MODEL(flow->store), &iter,
                           0, &name, 1, &id, 2, &tested, 3, &filename, -1);
        flow->dialog = NULL;
        gtk_widget_destroy(widget);
        if (id && filename)
            catalog_preview_open(flow->app, id, filename,
                                 name ? name : id, tested ? tested : "");
        g_free(id);
        g_free(filename);
        g_free(name);
        g_free(tested);
        list_flow_unref(flow);
        return;
    }

    if (response == RESPONSE_RETRY) {
        if (!flow->loading)
            list_command_start(flow);
        return;
    }

    flow->dialog = NULL;
    list_stop_command(flow);
    gtk_widget_destroy(widget);
    list_flow_unref(flow);
}

static void
list_dialog_show(App *app, GHashTable *installed)
{
    ListFlow *flow = g_new0(ListFlow, 1);
    GtkWidget *content;
    GtkWidget *box;
    GtkWidget *intro;
    GtkWidget *scroll;
    GtkWidget *tree;
    GtkWidget *status_box;
    GtkTreeViewColumn *column;
    GtkCellRenderer *renderer;
    GtkTreeSelection *selection;

    flow->refs = 1;
    flow->app = app;
    flow->installed = installed;

    flow->dialog = gtk_dialog_new_with_buttons(
        tr("Import from GitHub", "从 GitHub 导入"), GTK_WINDOW(app->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        tr("_Cancel", "_取消"), GTK_RESPONSE_CANCEL,
        tr("_Retry", "_重试"), RESPONSE_RETRY,
        tr("_Preview", "_预览"), GTK_RESPONSE_ACCEPT,
        NULL);
    gtk_window_set_default_size(GTK_WINDOW(flow->dialog), 660, 420);
    flow->ok = gtk_dialog_get_widget_for_response(GTK_DIALOG(flow->dialog),
                                                  GTK_RESPONSE_ACCEPT);
    flow->retry = gtk_dialog_get_widget_for_response(GTK_DIALOG(flow->dialog),
                                                     RESPONSE_RETRY);
    flow->cancel_button = gtk_dialog_get_widget_for_response(
        GTK_DIALOG(flow->dialog), GTK_RESPONSE_CANCEL);
    gtk_widget_set_sensitive(flow->ok, FALSE);
    gtk_widget_set_sensitive(flow->retry, FALSE);
    gtk_dialog_set_default_response(GTK_DIALOG(flow->dialog), GTK_RESPONSE_CANCEL);

    content = gtk_dialog_get_content_area(GTK_DIALOG(flow->dialog));
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 14);
    gtk_widget_set_margin_end(box, 14);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 8);
    gtk_container_add(GTK_CONTAINER(content), box);

    intro = gtk_label_new(
        tr("Profiles published for the apps installed here. Choose one to see its note and GPU before importing.",
           "为此处已安装应用发布的配置。选择一个，导入前查看备注和 GPU。"));
    gtk_label_set_xalign(GTK_LABEL(intro), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(intro), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(intro), "dim-label");
    gtk_box_pack_start(GTK_BOX(box), intro, FALSE, FALSE, 0);

    flow->store = gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING,
                                     G_TYPE_STRING, G_TYPE_STRING);
    tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(flow->store));
    g_object_unref(flow->store);
    flow->view = tree;
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(tree), TRUE);

    renderer = gtk_cell_renderer_text_new();
    column = gtk_tree_view_column_new_with_attributes(
        tr("Application", "应用"), renderer, "text", 0, NULL);
    gtk_tree_view_column_set_expand(column, TRUE);
    gtk_tree_view_column_set_resizable(column, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), column);

    renderer = gtk_cell_renderer_text_new();
    g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    column = gtk_tree_view_column_new_with_attributes(
        tr("ID", "ID"), renderer, "text", 1, NULL);
    gtk_tree_view_column_set_resizable(column, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), column);

    renderer = gtk_cell_renderer_text_new();
    g_object_set(renderer, "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    column = gtk_tree_view_column_new_with_attributes(
        tr("Tested setup", "测试环境"), renderer, "text", 2, NULL);
    gtk_tree_view_column_set_resizable(column, TRUE);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), column);

    selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
    gtk_tree_selection_set_mode(selection, GTK_SELECTION_SINGLE);
    g_signal_connect(selection, "changed",
                     G_CALLBACK(on_list_selection_changed), flow);
    g_signal_connect(tree, "row-activated",
                     G_CALLBACK(on_list_row_activated), flow);

    scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), tree);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);

    status_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    flow->spinner = gtk_spinner_new();
    gtk_widget_set_valign(flow->spinner, GTK_ALIGN_START);
    flow->status = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(flow->status), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(flow->status), TRUE);
    gtk_label_set_selectable(GTK_LABEL(flow->status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(flow->status), 78);
    gtk_widget_set_hexpand(flow->status, TRUE);
    gtk_box_pack_start(GTK_BOX(status_box), flow->spinner, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status_box), flow->status, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), status_box, FALSE, FALSE, 0);


    g_signal_connect(flow->dialog, "response",
                     G_CALLBACK(on_list_response), flow);
    g_signal_connect(flow->dialog, "destroy",
                     G_CALLBACK(on_list_destroy), flow);

    gtk_widget_show_all(flow->dialog);

    if (g_hash_table_size(installed) == 0) {
        list_status(flow, FALSE, "%s",
                    tr("No installed desktop apps were found, so there is nothing to match.",
                       "没有找到已安装的桌面应用，无法匹配配置。"));
        return;
    }
    list_command_start(flow);
}

static void
preview_command_done(GObject *source, GAsyncResult *result, gpointer user_data);

static void
preview_command_start(PreviewFlow *flow)
{
    const gchar *argv[7];
    gint argc = 0;
    GError *error = NULL;
    GSubprocess *subprocess;
    GSubprocessFlags flags = G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                             G_SUBPROCESS_FLAGS_STDERR_PIPE;
    if (flow->mode != CATALOG_PREVIEW)
        flags |= G_SUBPROCESS_FLAGS_STDIN_PIPE;

    if (!g_file_test(RUN_TOOL, G_FILE_TEST_IS_EXECUTABLE)) {
        preview_status(flow, TRUE, "%s",
                       tr("The profile command is not installed (/usr/local/bin/xdesx-run). Run the xdesx Ubuntu session again.",
                          "配置命令未安装（/usr/local/bin/xdesx-run）。请重新启动 Ubuntu 会话。"));
        return;
    }

    argv[argc++] = RUN_TOOL;
    if (flow->mode == CATALOG_PREVIEW && flow->source == PROFILE_SOURCE_LOCAL) {
        /* Resolve one file into the canonical bytes the check will read. */
        argv[argc++] = "profile";
        argv[argc++] = "preview";
        argv[argc++] = flow->filename;
    } else {
        argv[argc++] = "catalog";
        if (flow->mode == CATALOG_PREVIEW) {
            argv[argc++] = "preview";
            argv[argc++] = flow->id;
            argv[argc++] = flow->filename;
        } else {
            argv[argc++] = "apply";
            argv[argc++] = flow->id;
            if (flow->mode == CATALOG_REPLACE)
                argv[argc++] = "--replace";
        }
    }
    argv[argc] = NULL;

    subprocess = g_subprocess_newv((const gchar * const *)argv, flags, &error);
    if (!subprocess) {
        preview_status(flow, TRUE, "%s",
                       error ? error->message
                             : tr("The catalog command could not start.",
                                  "无法启动目录命令。"));
        if (error)
            g_error_free(error);
        gtk_widget_set_sensitive(flow->apply, flow->toml != NULL);
        gtk_widget_set_sensitive(flow->retry, TRUE);
        return;
    }

    g_clear_object(&flow->cancel);
    flow->cancel = g_cancellable_new();
    g_clear_object(&flow->subprocess);
    flow->subprocess = g_object_ref(subprocess);

    flow->loading = flow->mode == CATALOG_PREVIEW;
    flow->applying = !flow->loading;
    gtk_spinner_start(GTK_SPINNER(flow->spinner));
    gtk_widget_set_sensitive(flow->apply, FALSE);
    gtk_widget_set_sensitive(flow->retry, FALSE);
    /* An apply is a local write: let it finish instead of half-cancelling. */
    gtk_widget_set_sensitive(flow->cancel_button, flow->loading);
    gtk_dialog_set_default_response(GTK_DIALOG(flow->dialog), GTK_RESPONSE_CANCEL);
    preview_status(flow, FALSE, "%s",
                   flow->loading
                       ? (flow->source == PROFILE_SOURCE_LOCAL
                              ? tr("Reading the profile file…",
                                   "正在读取配置文件…")
                              : tr("Loading the profile…", "正在读取配置…"))
                       : tr("Importing…", "正在导入…"));

    preview_flow_ref(flow);
    g_subprocess_communicate_async(subprocess,
                                   flow->loading ? NULL : flow->toml,
                                   flow->cancel, preview_command_done, flow);
    g_object_unref(subprocess);
}

static void
preview_offer_replace(PreviewFlow *flow)
{
    GtkWidget *dialog;
    GtkWidget *replace;
    gchar *primary;
    gboolean confirmed;

    primary = g_strdup_printf(
        tr("%s already has a profile. Replace it?",
           "%s 已有配置。要替换吗？"),
        flow->id);
    dialog = gtk_message_dialog_new(
        GTK_WINDOW(flow->dialog),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", primary);
    gtk_window_set_title(GTK_WINDOW(dialog),
                         tr("Replace profile", "替换配置"));
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(dialog), "%s",
        tr("The imported profile replaces the one saved for this app.",
           "导入的配置将替换此应用已保存的配置。"));
    gtk_dialog_add_button(GTK_DIALOG(dialog),
                          tr("_Cancel", "_取消"), GTK_RESPONSE_CANCEL);
    replace = gtk_dialog_add_button(GTK_DIALOG(dialog),
                                    tr("_Replace", "_替换"), GTK_RESPONSE_ACCEPT);
    gtk_style_context_add_class(gtk_widget_get_style_context(replace),
                                "destructive-action");
    /* Overwriting somebody's saved settings is not the default action. */
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    gtk_widget_show_all(dialog);
    confirmed = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT;
    gtk_widget_destroy(dialog);
    g_free(primary);

    if (!flow->dialog)
        return;
    if (!confirmed) {
        gtk_widget_set_sensitive(flow->apply, TRUE);
        preview_status(flow, FALSE, "%s",
                       tr("The existing profile was kept.",
                          "已保留现有配置。"));
        return;
    }
    flow->mode = CATALOG_REPLACE;
    preview_command_start(flow);
}

static void
preview_stop_command(PreviewFlow *flow)
{
    if (!flow->subprocess)
        return;
    if (flow->cancel)
        g_cancellable_cancel(flow->cancel);
    g_subprocess_force_exit(flow->subprocess);
}

static void
preview_finish_import(PreviewFlow *flow)
{
    GtkWidget *widget = flow->dialog;
    gchar *id = g_strdup(flow->id);
    gchar *message = g_strdup_printf(
        tr("Imported the profile for %s.", "已导入 %s 的配置。"), id);

    flow->dialog = NULL;
    gtk_widget_destroy(widget);
    gtk_entry_set_text(GTK_ENTRY(flow->app->entry), id);
    set_status(flow->app, FALSE, "%s", message);
    request_show(flow->app, id);
    preview_flow_unref(flow);  /* release the destroyed dialog’s reference */
    g_free(message);
    g_free(id);
}

static void
preview_show_text(PreviewFlow *flow, GBytes *out)
{
    gchar *text = catalog_text(out);

    if (!text || !*text) {
        preview_status(flow, TRUE, "%s",
                       text ? tr("The catalog returned an empty profile.",
                                  "目录返回了空配置。")
                             : tr("The catalog returned text that is not UTF-8.",
                                  "目录返回了非 UTF-8 的文本。"));
        g_free(text);
        return;
    }

    {
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(flow->toml_view));
        gchar *note = notes_from_toml(text);
        gchar *gpu = gpu_from_toml(text);

        gtk_text_buffer_set_text(buffer, text, -1);
        gtk_label_set_text(GTK_LABEL(flow->notes_value),
                           note && *note ? note
                                         : tr("No note for this profile.",
                                              "此配置没有备注。"));
        gtk_widget_set_tooltip_text(flow->notes_value,
                                    note && *note ? note : NULL);
        gtk_label_set_text(GTK_LABEL(flow->gpu_value), gpu ? gpu : "auto");
        g_free(note);
        g_free(gpu);
    }

    /* Apply gets these exact bytes, not a re-quote of what is on screen. */
    g_clear_pointer(&flow->toml, g_bytes_unref);
    flow->toml = g_bytes_ref(out);
    gtk_widget_set_sensitive(flow->apply, TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(flow->dialog), GTK_RESPONSE_ACCEPT);
    preview_status(flow, FALSE, "%s",
                   tr("Review the profile, then import it.",
                      "确认配置后导入。"));
    g_free(text);
}

/* A local file resolves to canonical bytes; the app it names becomes the
 * apply target, so the preview fills the ID row from the file itself. */
static void
preview_show_local(PreviewFlow *flow, GBytes *out)
{
    gchar *text = catalog_text(out);
    gchar *id;

    if (!text) {
        preview_status(flow, TRUE, "%s",
                       tr("The profile file is not UTF-8 text.",
                          "配置文件不是 UTF-8 文本。"));
        return;
    }
    if (g_bytes_get_size(out) > DEPS_MAX_BYTES) {
        preview_status(flow, TRUE, "%s",
                       tr("That profile file is too large to import.",
                          "该配置文件过大，无法导入。"));
        g_free(text);
        return;
    }
    id = app_from_toml(text);
    if (!valid_id(id)) {
        preview_status(flow, TRUE, "%s",
                       tr("The file names no app (expected app = \"steam:…\" or \"desktop:…\").",
                          "文件中没有应用（应为 app = \"steam:…\" 或 \"desktop:…\"）。"));
        g_free(id);
        g_free(text);
        return;
    }
    g_free(flow->id);
    flow->id = id;
    gtk_label_set_text(GTK_LABEL(flow->id_value), flow->id);
    g_free(text);
    preview_show_text(flow, out);
}

static void
preview_command_done(GObject *source, GAsyncResult *result, gpointer user_data)
{
    PreviewFlow *flow = user_data;
    GError *error = NULL;
    GBytes *out = NULL;
    GBytes *err = NULL;
    gboolean finished;
    gint status = -1;
    gint mode = flow->mode;

    finished = g_subprocess_communicate_finish(G_SUBPROCESS(source), result,
                                               &out, &err, &error);
    g_clear_object(&flow->subprocess);
    flow->loading = FALSE;
    flow->applying = FALSE;

    if (!flow->dialog) {
        g_clear_error(&error);
        g_clear_pointer(&out, g_bytes_unref);
        g_clear_pointer(&err, g_bytes_unref);
        preview_flow_unref(flow);
        return;
    }

    gtk_spinner_stop(GTK_SPINNER(flow->spinner));
    gtk_widget_set_sensitive(flow->retry, TRUE);
    gtk_widget_set_sensitive(flow->cancel_button, TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(flow->dialog), GTK_RESPONSE_CANCEL);

    if (!finished) {
        if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            preview_status(flow, FALSE, "%s",
                           tr("Loading was cancelled.", "已取消读取。"));
        else
            preview_status(flow, TRUE, "%s",
                           error && error->message
                               ? error->message
                               : tr("The catalog command failed.",
                                    "目录命令执行失败。"));
        gtk_widget_set_sensitive(flow->apply, flow->toml != NULL);
    } else {
        status = g_subprocess_get_if_exited(G_SUBPROCESS(source))
                     ? g_subprocess_get_exit_status(G_SUBPROCESS(source))
                     : -1;

        if (mode == CATALOG_PREVIEW) {
            if (status == 0 && flow->source == PROFILE_SOURCE_LOCAL)
                preview_show_local(flow, out);
            else if (status == 0)
                preview_show_text(flow, out);
            else {
                gchar *detail = catalog_error_line(err, out);

                if (detail) {
                    preview_status(flow, TRUE, "%s", detail);
                    g_free(detail);
                } else {
                    preview_status(flow, TRUE,
                                   tr("The catalog command failed (status %d).",
                                      "目录命令执行失败（状态 %d）。"), status);
                }
            }
        } else if (status == 0) {
            preview_finish_import(flow);
            g_clear_error(&error);
            g_clear_pointer(&out, g_bytes_unref);
            g_clear_pointer(&err, g_bytes_unref);
            preview_flow_unref(flow);
            return;
        } else if (status == 3 && mode == CATALOG_APPLY) {
            /* A profile is already saved for this app: ask separately and
             * only then repeat the same bytes with --replace. */
            preview_offer_replace(flow);
        } else if (status == 3) {
            preview_status(flow, TRUE, "%s",
                           tr("A profile for this app still exists.",
                              "此应用仍有已保存的配置。"));
            gtk_widget_set_sensitive(flow->apply, TRUE);
        } else {
            gchar *detail = catalog_error_line(err, out);

            if (detail) {
                preview_status(flow, TRUE, "%s", detail);
                g_free(detail);
            } else {
                preview_status(flow, TRUE,
                               tr("The catalog command failed (status %d).",
                                  "目录命令执行失败（状态 %d）。"), status);
            }
            gtk_widget_set_sensitive(flow->apply, TRUE);
        }
    }

    g_clear_error(&error);
    g_clear_pointer(&out, g_bytes_unref);
    g_clear_pointer(&err, g_bytes_unref);
    preview_flow_unref(flow);
}

/* Continue means: apply exactly the bytes the gate checked. */
static void
preview_deps_accept(gpointer user_data)
{
    PreviewFlow *flow = user_data;

    flow->gating = FALSE;
    if (!flow->dialog)
        return;
    flow->mode = CATALOG_APPLY;
    preview_command_start(flow);
}

static void
preview_deps_dismiss(gpointer user_data)
{
    PreviewFlow *flow = user_data;

    flow->gating = FALSE;
    if (!flow->dialog || !flow->toml)
        return;
    gtk_widget_set_sensitive(flow->apply, TRUE);
    gtk_widget_set_sensitive(flow->retry, TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(flow->dialog),
                                    GTK_RESPONSE_ACCEPT);
    preview_status(flow, FALSE, "%s",
                   tr("Review the profile, then import it.",
                      "确认配置后导入。"));
}

static void
preview_deps_release(gpointer data)
{
    preview_flow_unref(data);
}

static void
preview_check_deps(PreviewFlow *flow)
{
    DepsCalls calls = {
        preview_deps_accept, preview_deps_dismiss, flow, preview_deps_release
    };

    flow->gating = TRUE;
    preview_flow_ref(flow);   /* the gate owns this reference */
    gtk_widget_set_sensitive(flow->apply, FALSE);
    gtk_widget_set_sensitive(flow->retry, FALSE);
    preview_status(flow, FALSE, "%s",
                   tr("Checking dependencies…", "正在检查依赖…"));
    deps_gate_open(GTK_WINDOW(flow->dialog), flow->toml,
                   flow->name && *flow->name ? flow->name : flow->id,
                   &calls);
}

static gboolean
on_preview_delete(GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
    PreviewFlow *flow = user_data;

    (void)widget;
    (void)event;
    if (!flow->applying)
        return FALSE;
    preview_status(flow, FALSE, "%s",
                   tr("Wait for the import to finish.",
                      "请等待导入完成。"));
    return TRUE;
}

static void
on_preview_destroy(GtkWidget *widget, gpointer user_data)
{
    PreviewFlow *flow = user_data;

    if (flow->dialog != widget)
        return;
    flow->dialog = NULL;
    preview_stop_command(flow);
    preview_flow_unref(flow);
}

static void
on_preview_response(GtkDialog *dialog, gint response, gpointer user_data)
{
    PreviewFlow *flow = user_data;
    GtkWidget *widget = flow->dialog;

    (void)dialog;
    if (!widget)
        return;

    if (response == GTK_RESPONSE_ACCEPT) {
        /* Import now runs the dependency gate; its Continue applies these
         * exact bytes with `catalog apply`. */
        if (!flow->loading && !flow->applying && !flow->gating && flow->toml)
            preview_check_deps(flow);
        return;
    }

    if (response == RESPONSE_RETRY) {
        if (!flow->loading && !flow->applying) {
            g_clear_pointer(&flow->toml, g_bytes_unref);
            gtk_widget_set_sensitive(flow->apply, FALSE);
            flow->mode = CATALOG_PREVIEW;
            preview_command_start(flow);
        }
        return;
    }

    if (flow->applying)
        return;    /* handled by the delete-event guard as well */

    flow->dialog = NULL;
    preview_stop_command(flow);
    gtk_widget_destroy(widget);
    preview_flow_unref(flow);
}

static void
preview_dialog_open(App *app, gint source, const gchar *id,
                    const gchar *filename, const gchar *name,
                    const gchar *tested)
{
    PreviewFlow *flow = g_new0(PreviewFlow, 1);
    GtkWidget *content;
    GtkWidget *box;
    GtkWidget *grid;
    GtkWidget *label;
    GtkWidget *scroll;
    GtkWidget *status_box;

    flow->refs = 1;
    flow->app = app;
    flow->source = source;
    flow->id = g_strdup(id);
    flow->filename = g_strdup(filename);
    flow->name = g_strdup(name);
    flow->tested = g_strdup(tested);
    flow->mode = CATALOG_PREVIEW;

    flow->dialog = gtk_dialog_new_with_buttons(
        source == PROFILE_SOURCE_LOCAL
            ? tr("Import profile", "导入配置")
            : tr("Import from GitHub", "从 GitHub 导入"),
        GTK_WINDOW(app->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        tr("_Cancel", "_取消"), GTK_RESPONSE_CANCEL,
        tr("_Retry", "_重试"), RESPONSE_RETRY,
        tr("_Import", "_导入"), GTK_RESPONSE_ACCEPT,
        NULL);
    gtk_window_set_default_size(GTK_WINDOW(flow->dialog), 620, 560);
    flow->apply = gtk_dialog_get_widget_for_response(GTK_DIALOG(flow->dialog),
                                                     GTK_RESPONSE_ACCEPT);
    flow->retry = gtk_dialog_get_widget_for_response(GTK_DIALOG(flow->dialog),
                                                     RESPONSE_RETRY);
    flow->cancel_button = gtk_dialog_get_widget_for_response(
        GTK_DIALOG(flow->dialog), GTK_RESPONSE_CANCEL);
    gtk_widget_set_sensitive(flow->apply, FALSE);
    gtk_widget_set_sensitive(flow->retry, FALSE);
    gtk_dialog_set_default_response(GTK_DIALOG(flow->dialog), GTK_RESPONSE_CANCEL);

    content = gtk_dialog_get_content_area(GTK_DIALOG(flow->dialog));
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 10);
    gtk_container_add(GTK_CONTAINER(content), box);

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 14);
    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);

    label = make_label(tr("Application", "应用"), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), "dim-label");
    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 1, 1);
    flow->name_value = gtk_label_new(flow->name);
    gtk_label_set_xalign(GTK_LABEL(flow->name_value), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(flow->name_value), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(flow->name_value), TRUE);
    gtk_widget_set_hexpand(flow->name_value, TRUE);
    gtk_grid_attach(GTK_GRID(grid), flow->name_value, 1, 0, 1, 1);

    label = make_label(tr("ID", "ID"), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), "dim-label");
    gtk_grid_attach(GTK_GRID(grid), label, 0, 1, 1, 1);
    flow->id_value = gtk_label_new(flow->id ? flow->id
                                            : tr("Reading the file…",
                                                 "正在读取文件…"));
    gtk_label_set_xalign(GTK_LABEL(flow->id_value), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(flow->id_value), TRUE);
    gtk_widget_set_hexpand(flow->id_value, TRUE);
    gtk_grid_attach(GTK_GRID(grid), flow->id_value, 1, 1, 1, 1);

    label = make_label(tr("Tested setup", "测试环境"), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), "dim-label");
    gtk_grid_attach(GTK_GRID(grid), label, 0, 2, 1, 1);
    flow->tested_value = gtk_label_new(*flow->tested ? flow->tested
                                                     : tr("Not tested", "未测试"));
    gtk_label_set_xalign(GTK_LABEL(flow->tested_value), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(flow->tested_value), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(flow->tested_value), TRUE);
    gtk_widget_set_hexpand(flow->tested_value, TRUE);
    gtk_grid_attach(GTK_GRID(grid), flow->tested_value, 1, 2, 1, 1);

    label = make_label(tr("Notes", "备注"), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), "dim-label");
    gtk_widget_set_valign(label, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 3, 1, 1);
    flow->notes_value = gtk_label_new(tr("Loading…", "正在读取…"));
    gtk_label_set_xalign(GTK_LABEL(flow->notes_value), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(flow->notes_value), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(flow->notes_value), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(flow->notes_value), 62);
    gtk_widget_set_hexpand(flow->notes_value, TRUE);
    gtk_grid_attach(GTK_GRID(grid), flow->notes_value, 1, 3, 1, 1);

    label = make_label(tr("GPU", "GPU"), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), "dim-label");
    gtk_grid_attach(GTK_GRID(grid), label, 0, 4, 1, 1);
    flow->gpu_value = gtk_label_new(tr("Loading…", "正在读取…"));
    gtk_label_set_xalign(GTK_LABEL(flow->gpu_value), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(flow->gpu_value), TRUE);
    gtk_widget_set_hexpand(flow->gpu_value, TRUE);
    gtk_grid_attach(GTK_GRID(grid), flow->gpu_value, 1, 4, 1, 1);

    label = make_label(tr("Profile (TOML)", "配置（TOML）"), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), "heading");
    gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 0);

    scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(scroll, -1, 170);
    flow->toml_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(flow->toml_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(flow->toml_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(flow->toml_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(flow->toml_view),
                                GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(flow->toml_view), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(flow->toml_view), 8);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(flow->toml_view), 6);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(flow->toml_view), 6);
    gtk_container_add(GTK_CONTAINER(scroll), flow->toml_view);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);

    status_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    flow->spinner = gtk_spinner_new();
    gtk_widget_set_valign(flow->spinner, GTK_ALIGN_START);
    flow->status = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(flow->status), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(flow->status), TRUE);
    gtk_label_set_selectable(GTK_LABEL(flow->status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(flow->status), 74);
    gtk_widget_set_hexpand(flow->status, TRUE);
    gtk_box_pack_start(GTK_BOX(status_box), flow->spinner, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status_box), flow->status, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), status_box, FALSE, FALSE, 0);

    g_signal_connect(flow->dialog, "response",
                     G_CALLBACK(on_preview_response), flow);
    g_signal_connect(flow->dialog, "destroy",
                     G_CALLBACK(on_preview_destroy), flow);
    g_signal_connect(flow->dialog, "delete-event",
                     G_CALLBACK(on_preview_delete), flow);

    gtk_widget_show_all(flow->dialog);
    preview_command_start(flow);
}

static void
catalog_preview_open(App *app, const gchar *id, const gchar *filename,
                     const gchar *name, const gchar *tested)
{
    preview_dialog_open(app, PROFILE_SOURCE_CATALOG, id, filename, name, tested);
}

/* One file in Phone storage: `profile preview BASENAME` prints the canonical
 * bytes, and the app ID in those bytes becomes the apply target. */
static void
catalog_preview_open_local(App *app, const gchar *basename)
{
    preview_dialog_open(app, PROFILE_SOURCE_LOCAL, NULL, basename, basename, "");
}

static void
on_catalog_clicked(GtkWidget *widget, gpointer user_data)
{
    App *app = user_data;
    GHashTable *installed;

    (void)widget;
    if (app->busy)
        return;

    /* The catalog is filtered against the installed list, so read that list
     * again before asking the network for anything. */
    reload_desktop_entries(app);
    installed = installed_ids(app);
    list_dialog_show(app, installed);
}

