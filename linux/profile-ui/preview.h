/* ---- Import one profile file -------------------------------------------
 *
 * `xdesx-run profile preview BASENAME` prints the canonical TOML of one file
 * in Phone storage, and `xdesx-run profile apply APP [--replace]` takes that
 * TOML on stdin. Both network-free steps run as GSubprocess with a pipe, so
 * the dialogs stay responsive; every argument is one argv element and no
 * shell is involved. The file is read once: the bytes Apply passes on are the
 * bytes the preview showed and the dependency gate checked. */

#define RESPONSE_RETRY 100

/* What the dialog is doing: reading the file, or writing the bytes it read. */
enum {
    PROFILE_PREVIEW,
    PROFILE_APPLY,
    PROFILE_REPLACE
};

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
    GtkWidget *notes_value;
    GtkWidget *gpu_value;
    GtkWidget *toml_view;
    gchar *id;                 /* the app the file names, once read */
    gchar *filename;           /* basename in Phone storage */
    gchar *name;               /* what the dependency gate calls it */
    GBytes *toml;              /* exactly the bytes the preview printed */
    GCancellable *cancel;
    GSubprocess *subprocess;
    gint mode;
    gboolean loading;
    gboolean applying;
    gboolean gating;           /* the dependency gate owns the next click */
} PreviewFlow;

static void preview_flow_unref(PreviewFlow *flow);
static GtkWidget *make_label(const gchar *text, gfloat xalign);

/* A field is shown either way: control characters become spaces so one line
 * can never break the layout. */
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

/* Command output is read as bytes: the profile is applied with exactly the
 * bytes the preview printed. NULL means the text was not valid UTF-8. */
static gchar *
command_text(GBytes *bytes)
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
command_error_line(GBytes *err, GBytes *out)
{
    GBytes *sources[2] = { err, out };

    for (guint i = 0; i < G_N_ELEMENTS(sources); i++) {
        gchar *text = command_text(sources[i]);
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
    g_free(flow);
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
preview_command_done(GObject *source, GAsyncResult *result, gpointer user_data);

static void
preview_command_start(PreviewFlow *flow)
{
    const gchar *argv[5];
    gint argc = 0;
    GError *error = NULL;
    GSubprocess *subprocess;
    GSubprocessFlags flags = G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                             G_SUBPROCESS_FLAGS_STDERR_PIPE;
    if (flow->mode != PROFILE_PREVIEW)
        flags |= G_SUBPROCESS_FLAGS_STDIN_PIPE;

    if (!g_file_test(RUN_TOOL, G_FILE_TEST_IS_EXECUTABLE)) {
        preview_status(flow, TRUE, "%s",
                       tr("The profile command is not installed (/usr/local/bin/xdesx-run). Run the xdesx Ubuntu session again.",
                          "配置命令未安装（/usr/local/bin/xdesx-run）。请重新启动 Ubuntu 会话。"));
        return;
    }

    argv[argc++] = RUN_TOOL;
    argv[argc++] = "profile";
    if (flow->mode == PROFILE_PREVIEW) {
        /* Resolve one file into the canonical bytes the check will read. */
        argv[argc++] = "preview";
        argv[argc++] = flow->filename;
    } else {
        argv[argc++] = "apply";
        argv[argc++] = flow->id;
        if (flow->mode == PROFILE_REPLACE)
            argv[argc++] = "--replace";
    }
    argv[argc] = NULL;

    subprocess = g_subprocess_newv((const gchar * const *)argv, flags, &error);
    if (!subprocess) {
        preview_status(flow, TRUE, "%s",
                       error ? error->message
                             : tr("The profile command could not start.",
                                  "无法启动配置命令。"));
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

    flow->loading = flow->mode == PROFILE_PREVIEW;
    flow->applying = !flow->loading;
    gtk_spinner_start(GTK_SPINNER(flow->spinner));
    gtk_widget_set_sensitive(flow->apply, FALSE);
    gtk_widget_set_sensitive(flow->retry, FALSE);
    /* An apply is a local write: let it finish instead of half-cancelling. */
    gtk_widget_set_sensitive(flow->cancel_button, flow->loading);
    gtk_dialog_set_default_response(GTK_DIALOG(flow->dialog), GTK_RESPONSE_CANCEL);
    preview_status(flow, FALSE, "%s",
                   flow->loading
                       ? tr("Reading the profile file…", "正在读取配置文件…")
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
    flow->mode = PROFILE_REPLACE;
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

/* One file in Phone storage: `profile preview BASENAME` prints its canonical
 * bytes, and the app it names becomes the apply target. */
static void
preview_show(PreviewFlow *flow, GBytes *out)
{
    gchar *text = command_text(out);
    gchar *id;
    gchar *note;
    gchar *gpu;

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

    note = notes_from_toml(text);
    gpu = gpu_from_toml(text);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(flow->toml_view)),
                             text, -1);
    gtk_label_set_text(GTK_LABEL(flow->notes_value),
                       note && *note ? note
                                     : tr("No note for this profile.",
                                          "此配置没有备注。"));
    gtk_widget_set_tooltip_text(flow->notes_value,
                                note && *note ? note : NULL);
    gtk_label_set_text(GTK_LABEL(flow->gpu_value), gpu ? gpu : "auto");
    g_free(note);
    g_free(gpu);
    g_free(text);

    /* Apply gets these exact bytes, not a re-quote of what is on screen. */
    g_clear_pointer(&flow->toml, g_bytes_unref);
    flow->toml = g_bytes_ref(out);
    gtk_widget_set_sensitive(flow->apply, TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(flow->dialog), GTK_RESPONSE_ACCEPT);
    preview_status(flow, FALSE, "%s",
                   tr("Review the profile, then import it.",
                      "确认配置后导入。"));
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
                               : tr("The profile command failed.",
                                    "配置命令执行失败。"));
        gtk_widget_set_sensitive(flow->apply, flow->toml != NULL);
    } else {
        status = g_subprocess_get_if_exited(G_SUBPROCESS(source))
                     ? g_subprocess_get_exit_status(G_SUBPROCESS(source))
                     : -1;

        if (mode == PROFILE_PREVIEW) {
            if (status == 0) {
                preview_show(flow, out);
            } else {
                gchar *detail = command_error_line(err, out);

                if (detail) {
                    preview_status(flow, TRUE, "%s", detail);
                    g_free(detail);
                } else {
                    preview_status(flow, TRUE,
                                   tr("The profile command failed (status %d).",
                                      "配置命令执行失败（状态 %d）。"), status);
                }
            }
        } else if (status == 0) {
            preview_finish_import(flow);
            g_clear_error(&error);
            g_clear_pointer(&out, g_bytes_unref);
            g_clear_pointer(&err, g_bytes_unref);
            preview_flow_unref(flow);
            return;
        } else if (status == 3 && mode == PROFILE_APPLY) {
            /* A profile is already saved for this app: ask separately and
             * only then repeat the same bytes with --replace. */
            preview_offer_replace(flow);
        } else if (status == 3) {
            preview_status(flow, TRUE, "%s",
                           tr("A profile for this app still exists.",
                              "此应用仍有已保存的配置。"));
            gtk_widget_set_sensitive(flow->apply, TRUE);
        } else {
            gchar *detail = command_error_line(err, out);

            if (detail) {
                preview_status(flow, TRUE, "%s", detail);
                g_free(detail);
            } else {
                preview_status(flow, TRUE,
                               tr("The profile command failed (status %d).",
                                  "配置命令执行失败（状态 %d）。"), status);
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
    flow->mode = PROFILE_APPLY;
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
         * exact bytes with `profile apply`. */
        if (!flow->loading && !flow->applying && !flow->gating && flow->toml)
            preview_check_deps(flow);
        return;
    }

    if (response == RESPONSE_RETRY) {
        if (!flow->loading && !flow->applying) {
            g_clear_pointer(&flow->toml, g_bytes_unref);
            gtk_widget_set_sensitive(flow->apply, FALSE);
            flow->mode = PROFILE_PREVIEW;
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
preview_dialog_open(App *app, const gchar *basename)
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
    flow->filename = g_strdup(basename);
    flow->name = g_strdup(basename);
    flow->mode = PROFILE_PREVIEW;

    flow->dialog = gtk_dialog_new_with_buttons(
        tr("Import profile", "导入配置"), GTK_WINDOW(app->window),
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

    label = make_label(tr("File", "文件"), 0.0f);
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
    flow->id_value = gtk_label_new(tr("Reading the file…",
                                      "正在读取文件…"));
    gtk_label_set_xalign(GTK_LABEL(flow->id_value), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(flow->id_value), TRUE);
    gtk_widget_set_hexpand(flow->id_value, TRUE);
    gtk_grid_attach(GTK_GRID(grid), flow->id_value, 1, 1, 1, 1);

    label = make_label(tr("Notes", "备注"), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), "dim-label");
    gtk_widget_set_valign(label, GTK_ALIGN_START);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 2, 1, 1);
    flow->notes_value = gtk_label_new(tr("Loading…", "正在读取…"));
    gtk_label_set_xalign(GTK_LABEL(flow->notes_value), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(flow->notes_value), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(flow->notes_value), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(flow->notes_value), 62);
    gtk_widget_set_hexpand(flow->notes_value, TRUE);
    gtk_grid_attach(GTK_GRID(grid), flow->notes_value, 1, 2, 1, 1);

    label = make_label(tr("GPU", "GPU"), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), "dim-label");
    gtk_grid_attach(GTK_GRID(grid), label, 0, 3, 1, 1);
    flow->gpu_value = gtk_label_new(tr("Loading…", "正在读取…"));
    gtk_label_set_xalign(GTK_LABEL(flow->gpu_value), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(flow->gpu_value), TRUE);
    gtk_widget_set_hexpand(flow->gpu_value, TRUE);
    gtk_grid_attach(GTK_GRID(grid), flow->gpu_value, 1, 3, 1, 1);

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

/* One file in Phone storage: `profile preview BASENAME` prints the canonical
 * bytes, and the app ID in those bytes becomes the apply target. */
static void
preview_open_local(App *app, const gchar *basename)
{
    preview_dialog_open(app, basename);
}
