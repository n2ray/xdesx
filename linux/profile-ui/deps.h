/* ---- Dependency check gate ---------------------------------------------
 *
 * `xdesx-run deps check` reads the canonical profile on stdin and answers
 * with one verdict line followed by a plain-text report:
 *
 *   READY           this device runs the profile as it is
 *   MANUAL          the user must prepare something by hand
 *   PLAN <64 hex>   installing exactly that plan completes the profile
 *
 * Importing stays the user's decision. READY and MANUAL continue at one
 * click (a manual profile warns that the game may fail), a plan offers
 * either "continue without installing" or an explicit install. An install
 * is `deps install HASH` with the same bytes on stdin and runs as a
 * GSubprocess, so apt and the network never block GTK; the check runs again
 * when it finishes. Nothing is ever installed from a click that only wanted
 * to import, and a failed check never installs anything: it reports what
 * happened and still lets the user continue.
 *
 * The gate is included before catalog.h: the GitHub preview and a local
 * profile file both pass through it with the exact bytes they will import. */

#define DEPS_MAX_BYTES (64 * 1024)
#define DEPS_RESPONSE_RETRY 101

enum {
    DEPS_PHASE_LOAD = 1,       /* read the saved profile with `profile show` */
    DEPS_PHASE_CHECK,          /* `deps check`, profile on stdin */
    DEPS_PHASE_INSTALL         /* `deps install HASH`, profile on stdin */
};

enum {
    DEPS_UNKNOWN,
    DEPS_READY,
    DEPS_MANUAL,
    DEPS_PLAN
};

/* The caller's half of the gate: continue the import, or give up on it.
 * user_data is freed exactly once, when the gate is gone. */
typedef struct {
    void (*accept)(gpointer user_data);
    void (*dismiss)(gpointer user_data);
    gpointer user_data;
    GDestroyNotify user_data_free;
} DepsCalls;

typedef struct {
    gint refs;
    GtkWidget *dialog;
    GtkWidget *report;
    GtkWidget *status;
    GtkWidget *spinner;
    GtkWidget *cont;           /* NULL for a check of an already saved profile */
    GtkWidget *install;
    GtkWidget *retry;
    GtkWidget *cancel_button;
    GBytes *toml;              /* exactly the bytes the check reads */
    gchar *label;
    gchar *app_id;             /* set when the bytes come from `profile show` */
    gchar *hash;               /* plan hash, lowercase or uppercase hex */
    DepsCalls calls;
    gint phase;
    gint verdict;
    gboolean running;
    GCancellable *cancel;
    GSubprocess *subprocess;
} DepsGate;

/* Command output is bytes; only valid UTF-8 is shown. */
static gchar *
deps_text(GBytes *bytes)
{
    const gchar *data;
    gsize size;

    if (!bytes)
        return g_strdup("");
    data = g_bytes_get_data(bytes, &size);
    if (!size)
        return g_strdup("");
    if (memchr(data, '\0', size) || !g_utf8_validate(data, (gssize)size, NULL))
        return NULL;
    return g_strndup(data, size);
}

static gchar *
deps_detail(GBytes *err, GBytes *out)
{
    GBytes *sources[2] = { err, out };

    for (guint i = 0; i < G_N_ELEMENTS(sources); i++) {
        gchar *line = deps_text(sources[i]);
        gchar *newline;

        if (!line)
            continue;
        newline = strchr(line, '\n');
        if (newline)
            *newline = '\0';
        for (gchar *p = line; *p; p++)
            if ((guchar)*p < 0x20 || (guchar)*p == 0x7F)
                *p = ' ';
        g_strstrip(line);
        if (*line)
            return line;
        g_free(line);
    }
    return NULL;
}

/* The verdict is the first line; everything after it is the report. A line
 * that is not one of the three forms is unknown, never a reason to install. */
static gint
deps_parse(const gchar *text, gchar **hash, gchar **report)
{
    const gchar *end;
    const gchar *rest;
    gchar *line;
    gint verdict = DEPS_UNKNOWN;

    *hash = NULL;
    if (!text) {
        *report = g_strdup("");
        return DEPS_UNKNOWN;
    }

    end = strchr(text, '\n');
    line = end ? g_strndup(text, end - text) : g_strdup(text);
    rest = end ? end + 1 : "";
    *report = g_strdup(rest);
    g_strstrip(line);

    if (g_str_equal(line, "READY")) {
        verdict = DEPS_READY;
    } else if (g_str_equal(line, "MANUAL")) {
        verdict = DEPS_MANUAL;
    } else if (g_str_has_prefix(line, "PLAN ")) {
        const gchar *hex = line + 5;
        gboolean ok = strlen(hex) == 64;

        for (const gchar *c = hex; ok && *c; c++)
            if (!g_ascii_isxdigit(*c))
                ok = FALSE;
        if (ok) {
            verdict = DEPS_PLAN;
            *hash = g_strdup(hex);
        }
    }
    g_free(line);
    return verdict;
}

static void
deps_set_report(DepsGate *gate, const gchar *text)
{
    if (!gate->report)
        return;
    gtk_text_buffer_set_text(
        gtk_text_view_get_buffer(GTK_TEXT_VIEW(gate->report)), text ? text : "", -1);
}

static void
deps_status(DepsGate *gate, gboolean error, const gchar *format, ...)
{
    va_list args;
    gchar *message;
    GtkStyleContext *context;

    if (!gate->status)
        return;
    va_start(args, format);
    message = g_strdup_vprintf(format, args);
    va_end(args);

    context = gtk_widget_get_style_context(gate->status);
    if (error)
        gtk_style_context_add_class(context, "xdesx-error");
    else
        gtk_style_context_remove_class(context, "xdesx-error");
    gtk_label_set_text(GTK_LABEL(gate->status), message);
    g_free(message);
}

static const gchar *
deps_verdict_text(gint verdict)
{
    switch (verdict) {
    case DEPS_READY:
        return tr("This profile needs nothing else on this device.",
                  "此配置在当前设备上无需额外依赖。");
    case DEPS_MANUAL:
        return tr("Some steps must be done by hand. The game may fail until they are.",
                  "有步骤需要手动完成；在完成前游戏可能无法运行。");
    case DEPS_PLAN:
        return tr("The check printed a plan. Installing it is optional.",
                  "检查给出了一份方案，安装是可选的。");
    default:
        return tr("No details were printed.", "没有输出详情。");
    }
}

static void
deps_apply_verdict(DepsGate *gate, gint verdict, gchar *hash, const gchar *report)
{
    gate->verdict = verdict;
    g_free(gate->hash);
    gate->hash = hash;

    deps_set_report(gate, report && *report ? report : deps_verdict_text(verdict));
    gtk_widget_set_sensitive(gate->retry, TRUE);
    gtk_widget_set_sensitive(gate->install,
                             verdict == DEPS_PLAN && gate->hash != NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(gate->dialog), GTK_RESPONSE_CANCEL);

    if (verdict == DEPS_READY) {
        deps_status(gate, FALSE, "%s",
                    tr("Dependencies are ready.", "依赖已就绪。"));
        if (gate->cont)
            gtk_button_set_label(GTK_BUTTON(gate->cont),
                                 tr("Continue", "继续"));
    } else if (verdict == DEPS_MANUAL) {
        deps_status(gate, TRUE, "%s",
                    tr("Manual steps are needed. The game may fail if you continue now.",
                       "需要手动步骤。现在继续，游戏可能无法运行。"));
        if (gate->cont)
            gtk_button_set_label(GTK_BUTTON(gate->cont),
                                 tr("Continue anyway", "仍然继续"));
    } else if (verdict == DEPS_PLAN) {
        deps_status(gate, FALSE, "%s",
                    tr("You can install the plan, or continue without it.",
                       "可以安装此方案，也可以不安装直接继续。"));
        if (gate->cont)
            gtk_button_set_label(GTK_BUTTON(gate->cont),
                                 tr("Continue without installing",
                                    "不安装，直接继续"));
    }
    if (gate->cont) {
        gtk_widget_set_sensitive(gate->cont, TRUE);
        gtk_dialog_set_default_response(GTK_DIALOG(gate->dialog),
                                        GTK_RESPONSE_ACCEPT);
    }
}

static void
deps_gate_ref(DepsGate *gate)
{
    g_atomic_int_inc(&gate->refs);
}

static void
deps_stop_command(DepsGate *gate)
{
    if (!gate->subprocess)
        return;
    if (gate->cancel)
        g_cancellable_cancel(gate->cancel);
    g_subprocess_force_exit(gate->subprocess);
}

static void
deps_gate_unref(DepsGate *gate)
{
    if (!gate || !g_atomic_int_dec_and_test(&gate->refs))
        return;
    if (gate->calls.user_data_free)
        gate->calls.user_data_free(gate->calls.user_data);
    g_clear_object(&gate->cancel);
    g_clear_object(&gate->subprocess);
    g_clear_pointer(&gate->toml, g_bytes_unref);
    g_free(gate->label);
    g_free(gate->app_id);
    g_free(gate->hash);
    g_free(gate);
}

static void
deps_command_done(GObject *source, GAsyncResult *result, gpointer user_data);

static void
deps_command_start(DepsGate *gate)
{
    const gchar *argv[6];
    gint argc = 0;
    GSubprocessFlags flags = G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                             G_SUBPROCESS_FLAGS_STDERR_PIPE;
    GError *error = NULL;
    GSubprocess *subprocess;

    if (!gate->dialog)
        return;
    if (!g_file_test(RUN_TOOL, G_FILE_TEST_IS_EXECUTABLE)) {
        deps_status(gate, TRUE, "%s",
                    tr("The profile command is not installed (/usr/local/bin/xdesx-run). Run the xdesx Ubuntu session again.",
                       "配置命令未安装（/usr/local/bin/xdesx-run）。请重新启动 Ubuntu 会话。"));
        return;
    }

    argv[argc++] = RUN_TOOL;
    if (gate->phase == DEPS_PHASE_LOAD) {
        argv[argc++] = "profile";
        argv[argc++] = "show";
        argv[argc++] = gate->app_id;
    } else if (gate->phase == DEPS_PHASE_CHECK) {
        argv[argc++] = "deps";
        argv[argc++] = "check";
        flags |= G_SUBPROCESS_FLAGS_STDIN_PIPE;
    } else {
        argv[argc++] = "deps";
        argv[argc++] = "install";
        argv[argc++] = gate->hash;
        flags |= G_SUBPROCESS_FLAGS_STDIN_PIPE;
    }
    argv[argc] = NULL;

    subprocess = g_subprocess_newv((const gchar * const *)argv, flags, &error);
    if (!subprocess) {
        deps_status(gate, TRUE, "%s",
                    error ? error->message
                          : tr("The dependency command could not start.",
                               "无法启动依赖命令。"));
        if (error)
            g_error_free(error);
        gtk_widget_set_sensitive(gate->retry, TRUE);
        if (gate->cont)
            gtk_widget_set_sensitive(gate->cont, TRUE);
        return;
    }

    g_clear_object(&gate->cancel);
    gate->cancel = g_cancellable_new();
    g_clear_object(&gate->subprocess);
    gate->subprocess = g_object_ref(subprocess);

    gate->running = TRUE;
    gtk_spinner_start(GTK_SPINNER(gate->spinner));
    gtk_widget_set_sensitive(gate->install, FALSE);
    gtk_widget_set_sensitive(gate->retry, FALSE);
    if (gate->cont)
        gtk_widget_set_sensitive(gate->cont, FALSE);
    /* An install writes to the system: let apt finish instead of cancelling. */
    gtk_widget_set_sensitive(gate->cancel_button,
                             gate->phase != DEPS_PHASE_INSTALL);
    gtk_dialog_set_default_response(GTK_DIALOG(gate->dialog), GTK_RESPONSE_CANCEL);

    if (gate->phase == DEPS_PHASE_LOAD)
        deps_status(gate, FALSE, "%s",
                    tr("Reading the saved profile…", "正在读取已保存的配置…"));
    else if (gate->phase == DEPS_PHASE_CHECK)
        deps_status(gate, FALSE, "%s",
                    tr("Checking dependencies…", "正在检查依赖…"));
    else
        deps_status(gate, FALSE, "%s",
                    tr("Installing dependencies… This can take a few minutes.",
                       "正在安装依赖…可能需要几分钟。"));

    deps_gate_ref(gate);
    g_subprocess_communicate_async(subprocess,
                                   gate->phase == DEPS_PHASE_LOAD ? NULL
                                                                  : gate->toml,
                                   gate->cancel, deps_command_done, gate);
    g_object_unref(subprocess);
}

/* A check that ran but failed to answer: report it, install nothing, and
 * still let the user import (that is no worse than importing blindly). */
static void
deps_check_failed(DepsGate *gate, const gchar *reason, gint status,
                  GBytes *err, GBytes *out)
{
    gchar *detail = deps_detail(err, out);
    gchar *report = deps_text(out);

    if (detail && *detail)
        deps_status(gate, TRUE, "%s: %s", reason, detail);
    else if (status >= 0)
        deps_status(gate, TRUE, "%s (status %d)", reason, status);
    else
        deps_status(gate, TRUE, "%s", reason);

    deps_set_report(gate, report && *report
                               ? report
                               : tr("The dependency check printed no report.",
                                    "依赖检查没有输出报告。"));
    gtk_widget_set_sensitive(gate->retry, TRUE);
    gtk_widget_set_sensitive(gate->install, FALSE);
    if (gate->cont) {
        gtk_button_set_label(GTK_BUTTON(gate->cont),
                             tr("Continue anyway", "仍然继续"));
        gtk_widget_set_sensitive(gate->cont, TRUE);
    }
    g_free(detail);
    g_free(report);
}

static void
deps_command_done(GObject *source, GAsyncResult *result, gpointer user_data)
{
    DepsGate *gate = user_data;
    GError *error = NULL;
    GBytes *out = NULL;
    GBytes *err = NULL;
    gboolean finished;
    gint status = -1;
    gint phase = gate->phase;

    gate->phase = 0;
    gate->running = FALSE;
    finished = g_subprocess_communicate_finish(G_SUBPROCESS(source), result,
                                               &out, &err, &error);
    g_clear_object(&gate->subprocess);

    if (!gate->dialog) {
        g_clear_error(&error);
        g_clear_pointer(&out, g_bytes_unref);
        g_clear_pointer(&err, g_bytes_unref);
        deps_gate_unref(gate);
        return;
    }

    gtk_spinner_stop(GTK_SPINNER(gate->spinner));
    gtk_widget_set_sensitive(gate->cancel_button, TRUE);

    if (!finished) {
        if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            deps_status(gate, FALSE, "%s",
                        tr("The check was cancelled.", "已取消检查。"));
        else
            deps_status(gate, TRUE, "%s",
                        error && error->message
                            ? error->message
                            : tr("The dependency command failed.",
                                 "依赖命令执行失败。"));
        gtk_widget_set_sensitive(gate->retry, TRUE);
        if (gate->cont)
            gtk_widget_set_sensitive(gate->cont, TRUE);
    } else {
        status = g_subprocess_get_if_exited(G_SUBPROCESS(source))
                     ? g_subprocess_get_exit_status(G_SUBPROCESS(source))
                     : -1;

        if (phase == DEPS_PHASE_INSTALL) {
            if (status == 0) {
                /* The plan may only be part of it: ask the check again. */
                deps_status(gate, FALSE, "%s",
                            tr("Installed. Checking the profile again…",
                               "已安装。正在重新检查配置…"));
                gate->phase = DEPS_PHASE_CHECK;
                deps_command_start(gate);
            } else {
                gchar *detail = deps_detail(err, out);

                deps_status(gate, TRUE, "%s",
                            detail && *detail
                                ? detail
                                : tr("Installing the dependencies failed.",
                                     "依赖安装失败。"));
                deps_set_report(gate, deps_text(out));
                gtk_widget_set_sensitive(gate->install, TRUE);
                gtk_widget_set_sensitive(gate->retry, TRUE);
                if (gate->cont)
                    gtk_widget_set_sensitive(gate->cont, TRUE);
                g_free(detail);
            }
        } else if (phase == DEPS_PHASE_LOAD) {
            gchar *text = deps_text(out);

            if (!text)
                deps_check_failed(gate,
                                  tr("The profile text is not UTF-8.",
                                     "配置文本不是 UTF-8。"),
                                  status, err, out);
            else if (g_bytes_get_size(out) > DEPS_MAX_BYTES)
                deps_check_failed(gate,
                                  tr("The saved profile is too large to check.",
                                     "已保存的配置过大，无法检查。"),
                                  status, err, out);
            else if (status != 0)
                deps_check_failed(gate,
                                  tr("The saved profile could not be read.",
                                     "无法读取已保存的配置。"),
                                  status, err, out);
            else {
                g_clear_pointer(&gate->toml, g_bytes_unref);
                gate->toml = g_bytes_ref(out);
                gate->phase = DEPS_PHASE_CHECK;
                deps_command_start(gate);
            }
            g_free(text);
        } else if (status != 0) {
            deps_check_failed(gate,
                              tr("The dependency check failed.",
                                 "依赖检查失败。"),
                              status, err, out);
        } else {
            gchar *text = deps_text(out);

            if (!text) {
                deps_check_failed(gate,
                                  tr("The dependency check printed text that is not UTF-8.",
                                     "依赖检查输出了非 UTF-8 的文本。"),
                                  status, err, out);
            } else {
                gchar *hash = NULL;
                gchar *report = NULL;
                gint verdict = deps_parse(text, &hash, &report);

                if (verdict == DEPS_UNKNOWN) {
                    deps_status(gate, TRUE, "%s",
                                tr("The dependency check printed no usable verdict.",
                                   "依赖检查没有给出可用结论。"));
                    deps_set_report(gate, report && *report
                                               ? report
                                               : text);
                    gtk_widget_set_sensitive(gate->retry, TRUE);
                    if (gate->cont) {
                        gtk_button_set_label(GTK_BUTTON(gate->cont),
                                             tr("Continue anyway", "仍然继续"));
                        gtk_widget_set_sensitive(gate->cont, TRUE);
                    }
                } else {
                    deps_apply_verdict(gate, verdict, hash, report);
                    hash = NULL;   /* owned by the gate now */
                }
                g_free(hash);
                g_free(report);
                g_free(text);
            }
        }
    }

    g_clear_error(&error);
    g_clear_pointer(&out, g_bytes_unref);
    g_clear_pointer(&err, g_bytes_unref);
    /* A restarted command holds its own reference, so releasing ours is the
     * same step in both cases. */
    deps_gate_unref(gate);
}

static void
deps_retry(DepsGate *gate)
{
    if (gate->running || !gate->dialog)
        return;

    gate->verdict = DEPS_UNKNOWN;
    g_clear_pointer(&gate->hash, g_free);
    deps_set_report(gate, "");
    gtk_widget_set_sensitive(gate->install, FALSE);
    if (gate->cont) {
        gtk_button_set_label(GTK_BUTTON(gate->cont), tr("Continue", "继续"));
        gtk_widget_set_sensitive(gate->cont, FALSE);
    }
    /* A saved profile is read again so a fresh Save is picked up. */
    gate->phase = gate->app_id ? DEPS_PHASE_LOAD : DEPS_PHASE_CHECK;
    deps_command_start(gate);
}

static void
deps_confirm_install(DepsGate *gate)
{
    GtkWidget *dialog;
    gchar *primary;
    gboolean confirmed;

    if (gate->running || !gate->dialog || gate->verdict != DEPS_PLAN ||
        !gate->hash)
        return;

    primary = g_strdup_printf(
        tr("Install the dependencies the check reported for %s?",
           "为 %s 安装检查报告中列出的依赖？"),
        gate->label);
    dialog = gtk_message_dialog_new(
        GTK_WINDOW(gate->dialog),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", primary);
    gtk_window_set_title(GTK_WINDOW(dialog),
                         tr("Install dependencies", "安装依赖"));
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(dialog), "%s",
        tr("Only the exact plan printed above is installed. This changes the Ubuntu session and may need your password.",
           "只会安装上方报告中的这一方案。这会修改 Ubuntu 会话，可能需要输入密码。"));
    gtk_dialog_add_button(GTK_DIALOG(dialog),
                          tr("_Cancel", "_取消"), GTK_RESPONSE_CANCEL);
    gtk_dialog_add_button(GTK_DIALOG(dialog),
                          tr("_Install", "_安装"), GTK_RESPONSE_ACCEPT);
    /* Installing packages is never the default action. */
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    gtk_widget_show_all(dialog);
    confirmed = gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT;
    gtk_widget_destroy(dialog);
    g_free(primary);

    if (!confirmed || !gate->dialog)
        return;
    gate->phase = DEPS_PHASE_INSTALL;
    deps_command_start(gate);
}

static gboolean
on_deps_delete(GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
    DepsGate *gate = user_data;

    (void)widget;
    (void)event;
    if (!gate->running || gate->phase != DEPS_PHASE_INSTALL)
        return FALSE;
    deps_status(gate, FALSE, "%s",
                tr("Wait for the install to finish.",
                   "请等待安装完成。"));
    return TRUE;
}

static void
on_deps_response(GtkDialog *dialog, gint response, gpointer user_data)
{
    DepsGate *gate = user_data;
    GtkWidget *widget = gate->dialog;

    (void)dialog;
    if (!widget)
        return;

    if (response == GTK_RESPONSE_ACCEPT) {
        if (gate->running || !gate->cont || !gate->calls.accept ||
            !gtk_widget_get_sensitive(gate->cont))
            return;
        gate->dialog = NULL;
        deps_stop_command(gate);
        gtk_widget_destroy(widget);
        gate->calls.accept(gate->calls.user_data);
        deps_gate_unref(gate);
        return;
    }

    if (response == DEPS_RESPONSE_RETRY) {
        deps_retry(gate);
        return;
    }

    if (response == GTK_RESPONSE_APPLY) {
        deps_confirm_install(gate);
        return;
    }

    if (gate->running && gate->phase == DEPS_PHASE_INSTALL)
        return;    /* the delete guard refused this as well */

    gate->dialog = NULL;
    deps_stop_command(gate);
    gtk_widget_destroy(widget);
    if (gate->calls.dismiss)
        gate->calls.dismiss(gate->calls.user_data);
    deps_gate_unref(gate);
}

static void
on_deps_destroy(GtkWidget *widget, gpointer user_data)
{
    DepsGate *gate = user_data;

    if (gate->dialog != widget)
        return;    /* the response handler already let go of the dialog */
    gate->dialog = NULL;
    deps_stop_command(gate);
    if (gate->calls.dismiss)
        gate->calls.dismiss(gate->calls.user_data);
    deps_gate_unref(gate);
}

/* toml NULL means "read the saved profile for app_id first". */
static void
deps_gate_open_inner(GtkWindow *parent, GBytes *toml, const gchar *app_id,
                     const gchar *label, const DepsCalls *calls)
{
    DepsGate *gate = g_new0(DepsGate, 1);
    GtkWidget *content;
    GtkWidget *box;
    GtkWidget *intro;
    GtkWidget *scroll;
    GtkWidget *status_box;
    gchar *intro_text;

    gate->refs = 1;
    gate->label = g_strdup(label && *label ? label : "");
    gate->app_id = app_id ? g_strdup(app_id) : NULL;
    gate->toml = toml ? g_bytes_ref(toml) : NULL;
    if (calls)
        gate->calls = *calls;
    gate->verdict = DEPS_UNKNOWN;

    gate->dialog = gtk_dialog_new_with_buttons(
        app_id ? tr("Dependencies", "依赖")
               : tr("Check dependencies", "检查依赖"),
        parent, GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        tr("_Close", "_关闭"), GTK_RESPONSE_CANCEL,
        tr("_Retry", "_重试"), DEPS_RESPONSE_RETRY,
        NULL);
    gtk_window_set_default_size(GTK_WINDOW(gate->dialog), 560, 400);
    gate->retry = gtk_dialog_get_widget_for_response(GTK_DIALOG(gate->dialog),
                                                     DEPS_RESPONSE_RETRY);
    gate->cancel_button = gtk_dialog_get_widget_for_response(
        GTK_DIALOG(gate->dialog), GTK_RESPONSE_CANCEL);
    gate->install = gtk_dialog_add_button(GTK_DIALOG(gate->dialog),
                                          tr("Install dependencies", "安装依赖"),
                                          GTK_RESPONSE_APPLY);
    if (gate->calls.accept)
        gate->cont = gtk_dialog_add_button(GTK_DIALOG(gate->dialog),
                                           tr("Continue", "继续"),
                                           GTK_RESPONSE_ACCEPT);
    gtk_widget_set_sensitive(gate->install, FALSE);
    gtk_widget_set_sensitive(gate->retry, FALSE);
    if (gate->cont)
        gtk_widget_set_sensitive(gate->cont, FALSE);
    gtk_dialog_set_default_response(GTK_DIALOG(gate->dialog),
                                    GTK_RESPONSE_CANCEL);

    content = gtk_dialog_get_content_area(GTK_DIALOG(gate->dialog));
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_margin_top(box, 14);
    gtk_widget_set_margin_bottom(box, 10);
    gtk_container_add(GTK_CONTAINER(content), box);

    intro_text = g_strdup_printf(
        app_id ? tr("Check what the saved profile for %s needs on this device.",
                    "检查 %s 已保存的配置在当前设备需要什么。")
               : tr("Before importing %s, check what its profile needs on this device.",
                    "导入 %s 前，先检查其配置在当前设备需要什么。"),
        gate->label);
    intro = gtk_label_new(intro_text);
    gtk_label_set_xalign(GTK_LABEL(intro), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(intro), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(intro),
                                "dim-label");
    gtk_box_pack_start(GTK_BOX(box), intro, FALSE, FALSE, 0);
    g_free(intro_text);

    scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(scroll, -1, 180);
    gate->report = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(gate->report), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(gate->report), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(gate->report), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(gate->report),
                                GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(gate->report), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(gate->report), 8);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(gate->report), 6);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(gate->report), 6);
    gtk_container_add(GTK_CONTAINER(scroll), gate->report);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);

    status_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gate->spinner = gtk_spinner_new();
    gtk_widget_set_valign(gate->spinner, GTK_ALIGN_START);
    gate->status = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(gate->status), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(gate->status), TRUE);
    gtk_label_set_selectable(GTK_LABEL(gate->status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(gate->status), 68);
    gtk_widget_set_hexpand(gate->status, TRUE);
    gtk_box_pack_start(GTK_BOX(status_box), gate->spinner, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status_box), gate->status, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), status_box, FALSE, FALSE, 0);

    g_signal_connect(gate->dialog, "response",
                     G_CALLBACK(on_deps_response), gate);
    g_signal_connect(gate->dialog, "destroy",
                     G_CALLBACK(on_deps_destroy), gate);
    g_signal_connect(gate->dialog, "delete-event",
                     G_CALLBACK(on_deps_delete), gate);

    gtk_widget_show_all(gate->dialog);

    gate->phase = app_id ? DEPS_PHASE_LOAD : DEPS_PHASE_CHECK;
    deps_command_start(gate);
}

static void
deps_gate_open(GtkWindow *parent, GBytes *toml, const gchar *label,
               const DepsCalls *calls)
{
    deps_gate_open_inner(parent, toml, NULL, label, calls);
}

/* Recheck a profile that is already saved, without importing anything. */
static void
deps_gate_open_saved(GtkWindow *parent, const gchar *id)
{
    deps_gate_open_inner(parent, NULL, id, id, NULL);
}
