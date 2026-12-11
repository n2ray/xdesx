/*
 * Managed app profiles: pick the Vulkan driver for one Steam game or one
 * installed desktop app, save it, and move it through Phone storage.
 *
 * This is the GTK3 front end for `xdesx-run profile ...` in the Ubuntu image
 * (the image has no python3-gi). Commands are argv arrays passed straight to
 * GSubprocess: an app ID or a file name never goes through a shell.
 *
 * Build inside the image:
 *   cc -O2 -Wall -Wextra linux/profile-ui/main.c \
 *      $(pkg-config --cflags --libs gtk+-3.0) -o xdesx-profiles
 */

#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>

#define RUN_TOOL "/usr/local/bin/xdesx-run"
#define EXPORT_DIR "/mnt/phone/Download"

typedef enum {
    OP_SHOW,
    OP_SAVE,
    OP_EXPORT,
    OP_IMPORT,
    OP_RESET
} Op;

typedef struct {
    GtkWidget *window;
    GtkWidget *combo;          /* GtkComboBoxText with an entry */
    GtkWidget *entry;
    GtkWidget *gpu_combo;
    GtkWidget *notes_entry;    /* read-only note of the loaded profile */
    GtkWidget *toml_view;
    GtkWidget *status;
    GtkWidget *spinner;
    GtkWidget *reload;
    GtkWidget *load;
    GtkWidget *save;
    GtkWidget *export_button;
    GtkWidget *import_button;
    GtkWidget *catalog_button;
    GtkWidget *deps_button;
    GtkWidget *reset_button;
    GHashTable *row_ids;       /* list row text -> profile ID */
    gboolean busy;
    gboolean building;
} App;

typedef struct {
    App *app;
    Op op;
    gchar *id;
    gchar *gpu;
    gchar *filename;           /* basename for export and import */
} Job;

/* The desktop's language, without gettext: the image installs no locale data
 * for this program. Both strings are kept next to each other at the call. */
static gboolean
use_chinese(void)
{
    const gchar *value = g_getenv("LC_ALL");
    if (!value || !*value)
        value = g_getenv("LC_MESSAGES");
    if (!value || !*value)
        value = g_getenv("LANG");
    return value && g_str_has_prefix(value, "zh");
}

static const gchar *
tr(const gchar *english, const gchar *chinese)
{
    return use_chinese() ? chinese : english;
}

static void
set_status(App *app, gboolean error, const gchar *format, ...)
{
    va_list args;
    gchar *message;
    GtkStyleContext *context;

    va_start(args, format);
    message = g_strdup_vprintf(format, args);
    va_end(args);

    context = gtk_widget_get_style_context(app->status);
    if (error)
        gtk_style_context_add_class(context, "xdesx-error");
    else
        gtk_style_context_remove_class(context, "xdesx-error");
    gtk_label_set_text(GTK_LABEL(app->status), message);
    gtk_widget_set_tooltip_text(app->status, message);
    g_free(message);
}

static void
set_busy(App *app, gboolean busy)
{
    GtkWidget *widgets[] = {
        app->combo, app->reload, app->load, app->gpu_combo, app->save,
        app->export_button, app->import_button, app->catalog_button,
        app->deps_button, app->reset_button
    };

    app->busy = busy;
    if (busy)
        gtk_spinner_start(GTK_SPINNER(app->spinner));
    else
        gtk_spinner_stop(GTK_SPINNER(app->spinner));
    for (guint i = 0; i < G_N_ELEMENTS(widgets); i++)
        gtk_widget_set_sensitive(widgets[i], !busy);
}

static gboolean
valid_id(const gchar *id)
{
    const gchar *p;

    if (!id || !*id)
        return FALSE;
    if (g_str_has_prefix(id, "steam:")) {
        p = id + strlen("steam:");
        if (!*p)
            return FALSE;
        for (; *p; p++)
            if (!g_ascii_isdigit((guchar)*p))
                return FALSE;
        return p - id <= 32;   /* App IDs are small; refuse an absurd value */
    }
    if (g_str_has_prefix(id, "desktop:")) {
        p = id + strlen("desktop:");
        if (!*p || !g_ascii_isalnum((guchar)*p))
            return FALSE;
        /* Desktop file IDs come from file names: spaces are legal, a path
         * separator is not. The string is one argv element, never a shell. */
        for (; *p; p++) {
            if ((guchar)*p < 0x20 || *p == '/' || *p == '\\')
                return FALSE;
        }
        return TRUE;
    }
    return FALSE;
}

/* The entry may hold either an ID the user typed or a list row such as
 * "desktop:foo.desktop — Foo"; the latter is mapped back to its ID. */
static gchar *
entry_id(App *app)
{
    gchar *text = g_strdup(gtk_entry_get_text(GTK_ENTRY(app->entry)));
    const gchar *mapped;

    g_strstrip(text);
    mapped = app->row_ids ? g_hash_table_lookup(app->row_ids, text) : NULL;
    if (mapped) {
        g_free(text);
        return g_strdup(mapped);
    }
    return text;
}

static gboolean
valid_filename(const gchar *name)
{
    const gchar *p;

    if (!name || !*name || name[0] == '-')
        return FALSE;
    if (g_str_equal(name, ".") || g_str_equal(name, ".."))
        return FALSE;
    if (strchr(name, '/') || strchr(name, '\\'))
        return FALSE;
    for (p = name; *p; p++)
        if ((guchar)*p < 0x20)
            return FALSE;
    return TRUE;
}

static gchar *
gpu_from_toml(const gchar *toml)
{
    gchar **lines;
    gchar *result = NULL;

    if (!toml)
        return NULL;
    lines = g_strsplit(toml, "\n", -1);
    for (guint i = 0; lines[i]; i++) {
        gchar *line = g_strstrip(lines[i]);
        gchar *equals;
        gchar *value;

        if (!g_str_has_prefix(line, "gpu") ||
            !(line[3] == '=' || g_ascii_isspace((guchar)line[3])))
            continue;
        equals = strchr(line, '=');
        if (!equals)
            continue;
        value = g_strstrip(equals + 1);
        if (*value == '"') {
            gchar *end;
            value++;
            end = strchr(value, '"');
            if (end)
                *end = '\0';
        }
        if (g_str_equal(value, "auto") || g_str_equal(value, "qualcomm") ||
            g_str_equal(value, "turnip")) {
            result = g_strdup(value);
            break;
        }
    }
    g_strfreev(lines);
    return result;
}

/* Decode one TOML basic string (the quoted form the profile tool writes:
 * backslashes and double quotes escaped with a backslash). The note is
 * always a single line, so escaped control characters become spaces instead
 * of putting a line break into the one-line Notes row. */
static gchar *
decode_toml_string(const gchar *value)
{
    GString *decoded;

    if (!value || *value != '"')
        return NULL;
    decoded = g_string_new(NULL);
    for (value++; *value; value++) {
        gunichar code = 0;
        guint digits;

        if (*value == '"')
            return g_string_free(decoded, FALSE);
        if (*value != '\\') {
            g_string_append_c(decoded,
                              (guchar)*value < 0x20 || *value == 0x7F
                                  ? ' ' : *value);
            continue;
        }
        value++;
        switch (*value) {
        case '"':
            g_string_append_c(decoded, '"');
            break;
        case '\\':
            g_string_append_c(decoded, '\\');
            break;
        case 'b':
        case 'f':
        case 'n':
        case 'r':
        case 't':
            g_string_append_c(decoded, ' ');
            break;
        case 'u':
        case 'U':
            digits = *value == 'u' ? 4 : 8;
            for (guint i = 0; i < digits; i++) {
                gint hex = g_ascii_xdigit_value(value[1 + i]);
                if (hex < 0)
                    goto failed;
                code = (code << 4) | (guint)hex;
            }
            if (code == 0 || !g_unichar_validate(code) ||
                g_unichar_iscntrl(code))
                goto failed;
            value += digits;
            g_string_append_unichar(decoded, code);
            break;
        case '\0':
        default:
            goto failed;   /* not an escape the profile writer produces */
        }
    }
failed:
    g_string_free(decoded, TRUE);
    return NULL;
}

/* The resolved TOML from `profile show` holds the note as a top-level key
 * before the first table. An absent key is an empty note, so the caller can
 * clear the row instead of leaving the previous profile's note behind. */
static gchar *
notes_from_toml(const gchar *toml)
{
    gchar **lines;
    gchar *result = NULL;

    if (!toml)
        return NULL;
    lines = g_strsplit(toml, "\n", -1);
    for (guint i = 0; lines[i]; i++) {
        gchar *line = g_strstrip(lines[i]);
        gchar *equals;

        if (*line == '[')
            break;   /* top-level keys end where the tables start */
        if (!g_str_has_prefix(line, "notes") ||
            !(line[5] == '=' || g_ascii_isspace((guchar)line[5])))
            continue;
        equals = strchr(line, '=');
        if (!equals)
            continue;
        result = decode_toml_string(g_strstrip(equals + 1));
        if (result)
            break;
    }
    g_strfreev(lines);
    return result;
}

/* The app ID a profile file declares. Like the note it is a top-level key,
 * so the tables below do not count. */
static gchar *
app_from_toml(const gchar *toml)
{
    gchar **lines;
    gchar *result = NULL;

    if (!toml)
        return NULL;
    lines = g_strsplit(toml, "\n", -1);
    for (guint i = 0; lines[i]; i++) {
        gchar *line = g_strstrip(lines[i]);
        gchar *equals;
        gchar *value;

        if (*line == '[')
            break;   /* top-level keys end where the tables start */
        if (!g_str_has_prefix(line, "app") ||
            !(line[3] == '=' || g_ascii_isspace((guchar)line[3])))
            continue;
        equals = strchr(line, '=');
        if (!equals)
            continue;
        value = decode_toml_string(g_strstrip(equals + 1));
        if (value && valid_id(value))
            result = value;
        else
            g_free(value);
        if (result)
            break;
    }
    g_strfreev(lines);
    return result;
}

static gboolean
path_in_export_dir(const gchar *path)
{
    gchar *dir = g_path_get_dirname(path);
    gchar *want_canonical;
    gchar *dir_canonical;
    gboolean same = g_str_equal(dir, EXPORT_DIR);

    if (!same) {
        want_canonical = g_canonicalize_filename(EXPORT_DIR, NULL);
        dir_canonical = g_canonicalize_filename(dir, NULL);
        same = g_str_equal(want_canonical, dir_canonical);
        g_free(want_canonical);
        g_free(dir_canonical);
    }
    g_free(dir);
    return same;
}

static gchar *
first_line(const gchar *text)
{
    gchar *copy;
    gchar *newline;

    if (!text)
        return NULL;
    copy = g_strdup(text);
    g_strstrip(copy);
    if (!*copy) {
        g_free(copy);
        return NULL;
    }
    newline = strchr(copy, '\n');
    if (newline)
        *newline = '\0';
    g_strchomp(copy);
    return copy;
}

static void
job_free(Job *job)
{
    if (!job)
        return;
    g_free(job->id);
    g_free(job->gpu);
    g_free(job->filename);
    g_free(job);
}

static void
request_show(App *app, const gchar *id);

static void
handle_success(App *app, Job *job, const gchar *out)
{
    switch (job->op) {
    case OP_SHOW: {
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->toml_view));
        gchar *shown = g_strdup(out ? out : "");
        gchar *gpu;

        g_strstrip(shown);
        if (*shown)
            gtk_text_buffer_set_text(buffer, shown, -1);
        else
            gtk_text_buffer_set_text(buffer, tr("No profile data.",
                                                "没有配置数据。"), -1);
        g_free(shown);

        gpu = gpu_from_toml(out);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->gpu_combo),
                                    gpu ? gpu : "auto");
        g_free(gpu);

        {
            /* The show output already carries the note: read it from there so
             * one async call covers the GPU and the Notes row. An empty note
             * clears the row rather than leaving the previous one behind. */
            gchar *note = notes_from_toml(out);

            if (note && *note)
                gtk_entry_set_text(GTK_ENTRY(app->notes_entry), note);
            else
                gtk_entry_set_text(GTK_ENTRY(app->notes_entry), "");
            gtk_widget_set_tooltip_text(app->notes_entry,
                note && *note
                    ? note
                    : tr("No note is saved for this profile.",
                         "此配置没有备注。"));
            g_free(note);
        }

        {
            gchar *message = g_strdup_printf(
                tr("Loaded the profile for %s.", "已读取 %s 的配置。"), job->id);
            set_status(app, FALSE, "%s", message);
            g_free(message);
        }
        break;
    }
    case OP_SAVE: {
        gchar *message = g_strdup_printf(
            tr("Saved. New sessions use %s.", "已保存。新会话将使用 %s。"),
            job->gpu);
        set_status(app, FALSE, "%s", message);
        g_free(message);
        request_show(app, job->id);
        break;
    }
    case OP_EXPORT: {
        gchar *full = g_build_filename(EXPORT_DIR, job->filename, NULL);
        gchar *message = g_strdup_printf(
            tr("Exported to %s.", "已导出到 %s。"), full);
        set_status(app, FALSE, "%s", message);
        g_free(message);
        g_free(full);
        break;
    }
    case OP_IMPORT: {
        gchar *message = g_strdup_printf(
            tr("Imported %s.", "已导入 %s。"), job->filename);
        set_status(app, FALSE, "%s", message);
        g_free(message);
        g_autofree gchar *imported = g_strdup(out ? out : "");
        g_strstrip(imported);
        if (*imported) {
            gtk_entry_set_text(GTK_ENTRY(app->entry), imported);
            request_show(app, imported);
        }
        break;
    }
    case OP_RESET: {
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->toml_view));
        gchar *message;

        gtk_text_buffer_set_text(buffer, "", -1);
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->gpu_combo), "auto");
        gtk_entry_set_text(GTK_ENTRY(app->notes_entry), "");
        message = g_strdup_printf(tr("Reset the profile for %s.",
                                     "已重置 %s 的配置。"), job->id);
        set_status(app, FALSE, "%s", message);
        g_free(message);
        request_show(app, job->id);
        break;
    }
    }
}

static void
job_done_cb(GObject *source, GAsyncResult *result, gpointer user_data)
{
    Job *job = user_data;
    App *app = job->app;
    GError *error = NULL;
    gchar *out = NULL;
    gchar *err_out = NULL;
    gboolean finished;
    gint status;
    gboolean signalled;

    finished = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result,
                                                    &out, &err_out, &error);
    set_busy(app, FALSE);

    if (!finished) {
        set_status(app, TRUE, "%s",
                   error ? error->message
                         : tr("The profile command failed.",
                              "配置命令执行失败。"));
        if (error)
            g_error_free(error);
        g_free(out);
        g_free(err_out);
        job_free(job);
        return;
    }

    status = g_subprocess_get_if_exited(G_SUBPROCESS(source))
                 ? g_subprocess_get_exit_status(G_SUBPROCESS(source))
                 : -1;
    signalled = g_subprocess_get_if_signaled(G_SUBPROCESS(source));

    if (status == 0) {
        handle_success(app, job, out);
    } else {
        gchar *detail = first_line(err_out && *err_out ? err_out : out);

        if (detail) {
            gchar *lower = g_ascii_strdown(detail, -1);
            gboolean storage_op = job->op == OP_EXPORT || job->op == OP_IMPORT;
            gboolean storage_error =
                storage_op &&
                (strstr(lower, "permission denied") ||
                 strstr(lower, "read-only") ||
                 strstr(lower, "not permitted") ||
                 strstr(lower, "no such file") ||
                 strstr(lower, "cannot open") ||
                 strstr(lower, "unable to open"));

            if (storage_error) {
                gchar *message = g_strdup_printf(
                    tr("Phone storage error: %s. Allow storage access for xdesx, then try again.",
                       "手机存储错误：%s。请允许 xdesx 访问存储后重试。"),
                    detail);
                set_status(app, TRUE, "%s", message);
                g_free(message);
            } else {
                set_status(app, TRUE, "%s", detail);
            }
            g_free(lower);
            g_free(detail);
        } else if (signalled) {
            set_status(app, TRUE, "%s",
                       tr("The profile command was stopped.",
                          "配置命令被中止。"));
        } else {
            gchar *message = g_strdup_printf(
                tr("The profile command failed (status %d).",
                   "配置命令执行失败（状态 %d）。"),
                status);
            set_status(app, TRUE, "%s", message);
            g_free(message);
        }
    }

    g_free(out);
    g_free(err_out);
    job_free(job);
}

static void
job_start(App *app, Job *job)
{
    const gchar *argv[7];
    gint argc = 0;
    GError *error = NULL;
    GSubprocess *subprocess;
    GSubprocessFlags flags;

    if (app->busy) {
        job_free(job);
        return;
    }
    if (!g_file_test(RUN_TOOL, G_FILE_TEST_IS_EXECUTABLE)) {
        set_status(app, TRUE, "%s",
                   tr("The profile command is not installed (/usr/local/bin/xdesx-run). Run the xdesx Ubuntu session again.",
                      "配置命令未安装（/usr/local/bin/xdesx-run）。请重新启动 Ubuntu 会话。"));
        job_free(job);
        return;
    }

    argv[argc++] = RUN_TOOL;
    argv[argc++] = "profile";
    switch (job->op) {
    case OP_SHOW:
        argv[argc++] = "show";
        argv[argc++] = job->id;
        break;
    case OP_SAVE:
        argv[argc++] = "set";
        argv[argc++] = job->id;
        argv[argc++] = job->gpu;
        break;
    case OP_EXPORT:
        argv[argc++] = "export";
        argv[argc++] = job->id;
        argv[argc++] = job->filename;   /* the CLI takes a basename here */
        break;
    case OP_IMPORT:
        argv[argc++] = "import";
        argv[argc++] = job->filename;   /* likewise: basename in Download */
        argv[argc++] = "--replace";
        break;
    case OP_RESET:
        argv[argc++] = "reset";
        argv[argc++] = job->id;
        break;
    }
    argv[argc] = NULL;

    flags = G_SUBPROCESS_FLAGS_STDOUT_PIPE |
            G_SUBPROCESS_FLAGS_STDERR_PIPE |
            G_SUBPROCESS_FLAGS_STDIN_PIPE;
    subprocess = g_subprocess_newv((const gchar * const *)argv, flags, &error);
    if (!subprocess) {
        set_status(app, TRUE, "%s",
                   error ? error->message
                         : tr("The profile command could not start.",
                              "无法启动配置命令。"));
        if (error)
            g_error_free(error);
        job_free(job);
        return;
    }

    set_busy(app, TRUE);
    g_subprocess_communicate_utf8_async(subprocess, NULL, NULL, job_done_cb, job);
    g_object_unref(subprocess);
}

static void
request_show(App *app, const gchar *id)
{
    Job *job;

    if (!valid_id(id)) {
        set_status(app, TRUE, "%s",
                   tr("Enter steam:<AppID> or desktop:<ID>.",
                      "请输入 steam:<AppID> 或 desktop:<ID>。"));
        return;
    }
    job = g_new0(Job, 1);
    job->app = app;
    job->op = OP_SHOW;
    job->id = g_strdup(id);
    job_start(app, job);
}

static gboolean
show_selection_idle(gpointer user_data)
{
    App *app = user_data;
    gchar *id;

    if (app->busy || app->building ||
        gtk_combo_box_get_active(GTK_COMBO_BOX(app->combo)) < 0)
        return G_SOURCE_REMOVE;
    id = entry_id(app);
    if (valid_id(id))
        request_show(app, id);
    g_free(id);
    return G_SOURCE_REMOVE;
}

static void
on_combo_active(GObject *object, GParamSpec *pspec, gpointer user_data)
{
    App *app = user_data;

    (void)object;
    (void)pspec;
    if (app->building)
        return;
    /* The entry text is set as part of the selection; read it from the loop. */
    g_idle_add(show_selection_idle, app);
}

static void
on_show_clicked(GtkWidget *widget, gpointer user_data)
{
    App *app = user_data;
    gchar *id;

    (void)widget;
    if (app->busy)
        return;
    id = entry_id(app);
    if (!valid_id(id)) {
        set_status(app, TRUE, "%s",
                   tr("Enter steam:<AppID> or desktop:<ID>.",
                      "请输入 steam:<AppID> 或 desktop:<ID>。"));
    } else {
        request_show(app, id);
    }
    g_free(id);
}

static gint
compare_rows(gconstpointer left, gconstpointer right)
{
    const gchar *a = *(const gchar * const *)left;
    const gchar *b = *(const gchar * const *)right;

    return g_utf8_collate(a, b);
}

static void
append_steam_library(App *app, GPtrArray *rows, const gchar *path)
{
    g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
    if (!dir)
        return;
    g_autoptr(GRegex) pattern = g_regex_new("(?m)^\\s*\"name\"\\s+\"([^\"\\r\\n]+)\"", 0, 0, NULL);
    const gchar *file;
    while ((file = g_dir_read_name(dir))) {
        if (!g_str_has_prefix(file, "appmanifest_") || !g_str_has_suffix(file, ".acf"))
            continue;
        g_autofree gchar *number = g_strndup(file + 12, strlen(file) - 16);
        g_autofree gchar *id = g_strconcat("steam:", number, NULL);
        if (!valid_id(id))
            continue;
        g_autofree gchar *manifest = g_build_filename(path, file, NULL);
        g_autofree gchar *content = NULL;
        g_autoptr(GMatchInfo) match = NULL;
        if (g_file_get_contents(manifest, &content, NULL, NULL) &&
            g_utf8_validate(content, -1, NULL) && g_regex_match(pattern, content, 0, &match)) {
            g_autofree gchar *name = g_match_info_fetch(match, 1);
            gchar *row = g_strdup_printf("%s — %s", id, name);
            if (g_hash_table_contains(app->row_ids, row)) {
                g_free(row);
                continue;
            }
            g_hash_table_insert(app->row_ids, g_strdup(row), g_strdup(id));
            g_ptr_array_add(rows, row);
        }
    }
}

static void
append_steam_games(App *app, GPtrArray *rows)
{
    g_autofree gchar *primary = g_build_filename(g_get_user_data_dir(), "Steam", "steamapps", NULL);
    append_steam_library(app, rows, primary);
    g_autofree gchar *vdf = g_build_filename(primary, "libraryfolders.vdf", NULL);
    g_autofree gchar *contents = NULL;
    if (!g_file_get_contents(vdf, &contents, NULL, NULL))
        return;
    g_autoptr(GRegex) paths = g_regex_new("(?m)^[ \\t]*\"path\"[ \\t]+\"((?:\\\\.|[^\"\\\\\\r\\n])+)\"", 0, 0, NULL);
    g_autoptr(GMatchInfo) matches = NULL;
    g_regex_match(paths, contents, 0, &matches);
    while (g_match_info_matches(matches)) {
        g_autofree gchar *escaped = g_match_info_fetch(matches, 1);
        g_autofree gchar *path = g_strcompress(escaped);
        if (g_path_is_absolute(path)) {
            g_autofree gchar *dir = g_build_filename(path, "steamapps", NULL);
            if (!g_str_equal(dir, primary))
                append_steam_library(app, rows, dir);
        }
        g_match_info_next(matches, NULL);
    }
}

static void
reload_desktop_entries(App *app)
{
    const gchar *typed = gtk_entry_get_text(GTK_ENTRY(app->entry));
    gchar *keep = g_strdup(typed ? typed : "");
    GList *infos;
    GPtrArray *rows;
    GHashTable *seen;

    app->building = TRUE;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(app->combo));
    g_hash_table_remove_all(app->row_ids);

    infos = g_app_info_get_all();
    rows = g_ptr_array_new_with_free_func(g_free);
    seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (GList *item = infos; item; item = item->next) {
        GAppInfo *info = G_APP_INFO(item->data);
        const gchar *id = g_app_info_get_id(info);
        const gchar *name;
        gchar *clean;
        gchar *row;

        if (!id || !*id || g_str_equal(id, "xdesx-profiles.desktop"))
            continue;
        if (g_hash_table_contains(seen, id))
            continue;
        g_hash_table_add(seen, g_strdup(id));

        name = g_app_info_get_display_name(info);
        if (!name || !*name)
            name = g_app_info_get_name(info);
        if (!name || !*name)
            name = id;
        clean = g_strdup(name);
        for (gchar *p = clean; *p; p++)
            if (*p == '\n' || *p == '\r')
                *p = ' ';
        row = g_strdup_printf("desktop:%s — %s", id, clean);
        g_free(clean);
        g_hash_table_insert(app->row_ids, g_strdup(row), g_strdup(id));
        g_ptr_array_add(rows, row);
    }
    g_hash_table_destroy(seen);
    g_list_free_full(infos, g_object_unref);

    append_steam_games(app, rows);
    g_ptr_array_sort(rows, compare_rows);
    for (guint i = 0; i < rows->len; i++)
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->combo),
                                       g_ptr_array_index(rows, i));
    g_ptr_array_free(rows, TRUE);

    /* Keep whatever the user had typed or picked. */
    gtk_combo_box_set_active(GTK_COMBO_BOX(app->combo), -1);
    gtk_entry_set_text(GTK_ENTRY(app->entry), keep);
    g_free(keep);
    app->building = FALSE;
}

static void
on_reload_clicked(GtkWidget *widget, gpointer user_data)
{
    App *app = user_data;

    (void)widget;
    if (app->busy)
        return;
    reload_desktop_entries(app);
    set_status(app, FALSE, "%s",
               tr("Desktop app list refreshed.", "已刷新桌面应用列表。"));
}

/* The dependency gate is shared by the GitHub preview and a local profile
 * file, so both headers come in here: everything above makes the dialogs,
 * and catalog.h uses the gate the same way it uses the profile command. */
#include "deps.h"
#include "catalog.h"

/* Recheck the profile that is already saved for this app; nothing is
 * imported, so the gate offers no Continue. */
static void
on_check_deps_clicked(GtkWidget *widget, gpointer user_data)
{
    App *app = user_data;
    gchar *id;

    (void)widget;
    if (app->busy)
        return;
    id = entry_id(app);
    if (!valid_id(id)) {
        set_status(app, TRUE, "%s",
                   tr("Choose an app or enter steam:<AppID> first.",
                      "请先选择应用或输入 steam:<AppID>。"));
    } else {
        deps_gate_open_saved(GTK_WINDOW(app->window), id);
    }
    g_free(id);
}

static void
on_save_clicked(GtkWidget *widget, gpointer user_data)
{
    App *app = user_data;
    gchar *id;
    const gchar *gpu;
    Job *job;

    (void)widget;
    if (app->busy)
        return;
    id = entry_id(app);
    if (!valid_id(id)) {
        set_status(app, TRUE, "%s",
                   tr("Choose an app or enter steam:<AppID> first.",
                      "请先选择应用或输入 steam:<AppID>。"));
        g_free(id);
        return;
    }
    gpu = gtk_combo_box_get_active_id(GTK_COMBO_BOX(app->gpu_combo));
    if (!gpu) {
        set_status(app, TRUE, "%s",
                   tr("Choose a GPU first.", "请先选择 GPU。"));
        g_free(id);
        return;
    }

    job = g_new0(Job, 1);
    job->app = app;
    job->op = OP_SAVE;
    job->id = id;
    job->gpu = g_strdup(gpu);
    set_status(app, FALSE, "%s", tr("Saving…", "正在保存…"));
    job_start(app, job);
}

static gchar *
suggest_export_name(const gchar *id)
{
    gchar *safe = g_strdup(id);
    gchar *name = NULL;

    for (gchar *p = safe; *p; p++)
        if (*p == ':' || *p == '/' || g_ascii_isspace((guchar)*p))
            *p = '-';

    /* Do not offer an existing export as the default: a plain Save then
     * writes a new file instead of replacing an older backup. */
    for (guint n = 1; n < 1000; n++) {
        gchar *candidate = n == 1
            ? g_strdup_printf("xdesx-%s.toml", safe)
            : g_strdup_printf("xdesx-%s-%u.toml", safe, n);
        gchar *full = g_build_filename(EXPORT_DIR, candidate, NULL);
        gboolean exists = g_file_test(full, G_FILE_TEST_EXISTS);

        g_free(full);
        if (!exists) {
            name = candidate;
            break;
        }
        g_free(candidate);
    }
    if (!name)
        name = g_strdup_printf("xdesx-%s-%u.toml", safe, g_random_int());
    g_free(safe);
    return name;
}

static gboolean
storage_ready(App *app, gboolean write)
{
    if (!g_file_test(EXPORT_DIR, G_FILE_TEST_IS_DIR)) {
        set_status(app, TRUE, "%s",
                   tr("Phone storage is not available. Allow xdesx to access storage in Android settings, then try again.",
                      "手机存储不可用。请在 Android 设置中允许 xdesx 访问存储后重试。"));
        return FALSE;
    }
    if (access(EXPORT_DIR, write ? (R_OK | W_OK | X_OK) : (R_OK | X_OK)) != 0) {
        set_status(app, TRUE, "%s",
                   tr("xdesx is not allowed to use Phone storage. Allow storage access in Android settings, then try again.",
                      "xdesx 无权使用手机存储。请在 Android 设置中允许存储访问后重试。"));
        return FALSE;
    }
    return TRUE;
}

static void
on_export_clicked(GtkWidget *widget, gpointer user_data)
{
    App *app = user_data;
    gchar *id;
    gchar *suggested;
    GtkWidget *dialog;
    GtkFileChooser *chooser;
    gint response;
    gchar *path = NULL;
    gchar *base;
    Job *job;

    (void)widget;
    if (app->busy)
        return;
    id = entry_id(app);
    if (!valid_id(id)) {
        set_status(app, TRUE, "%s",
                   tr("Choose an app or enter steam:<AppID> first.",
                      "请先选择应用或输入 steam:<AppID>。"));
        g_free(id);
        return;
    }
    if (!storage_ready(app, TRUE)) {
        g_free(id);
        return;
    }

    suggested = suggest_export_name(id);
    dialog = gtk_file_chooser_dialog_new(
        tr("Export profile", "导出配置"), GTK_WINDOW(app->window),
        GTK_FILE_CHOOSER_ACTION_SAVE,
        tr("_Cancel", "_取消"), GTK_RESPONSE_CANCEL,
        tr("_Export", "_导出"), GTK_RESPONSE_ACCEPT,
        NULL);
    chooser = GTK_FILE_CHOOSER(dialog);
    gtk_file_chooser_set_local_only(chooser, TRUE);
    gtk_file_chooser_set_current_folder(chooser, EXPORT_DIR);
    gtk_file_chooser_set_current_name(chooser, suggested);
    /* GTK asks before replacing a file the user picked by name. */
    gtk_file_chooser_set_do_overwrite_confirmation(chooser, TRUE);
    gtk_widget_show_all(dialog);
    response = gtk_dialog_run(GTK_DIALOG(dialog));
    if (response == GTK_RESPONSE_ACCEPT)
        path = gtk_file_chooser_get_filename(chooser);
    gtk_widget_destroy(dialog);
    g_free(suggested);
    g_free(id);

    if (!path)
        return;
    if (!path_in_export_dir(path)) {
        set_status(app, TRUE, "%s",
                   tr("Choose a file directly in Phone storage/Download, not a subfolder.",
                      "请选择“手机存储/Download”中的文件（不要选子文件夹）。"));
        g_free(path);
        return;
    }
    base = g_path_get_basename(path);
    g_free(path);
    if (!valid_filename(base)) {
        set_status(app, TRUE, "%s",
                   tr("That file name cannot be used.",
                      "无法使用该文件名。"));
        g_free(base);
        return;
    }

    job = g_new0(Job, 1);
    job->app = app;
    job->op = OP_EXPORT;
    job->id = entry_id(app);
    job->filename = base;
    set_status(app, FALSE, "%s", tr("Exporting…", "正在导出…"));
    job_start(app, job);
}

static void
on_import_clicked(GtkWidget *widget, gpointer user_data)
{
    App *app = user_data;
    GtkWidget *dialog;
    GtkFileChooser *chooser;
    GtkFileFilter *filter;
    gint response;
    gchar *path = NULL;
    gchar *base;

    (void)widget;
    if (app->busy)
        return;
    if (!storage_ready(app, FALSE))
        return;

    dialog = gtk_file_chooser_dialog_new(
        tr("Import profile", "导入配置"), GTK_WINDOW(app->window),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        tr("_Cancel", "_取消"), GTK_RESPONSE_CANCEL,
        tr("_Open", "_打开"), GTK_RESPONSE_ACCEPT,
        NULL);
    chooser = GTK_FILE_CHOOSER(dialog);
    gtk_file_chooser_set_local_only(chooser, TRUE);
    gtk_file_chooser_set_current_folder(chooser, EXPORT_DIR);
    filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, tr("Profile files (*.toml)",
                                        "配置文件 (*.toml)"));
    gtk_file_filter_add_pattern(filter, "*.toml");
    gtk_file_chooser_add_filter(chooser, filter);
    gtk_file_chooser_set_filter(chooser, filter);
    /* The chooser owns the filter. */
    gtk_widget_show_all(dialog);
    response = gtk_dialog_run(GTK_DIALOG(dialog));
    if (response == GTK_RESPONSE_ACCEPT)
        path = gtk_file_chooser_get_filename(chooser);
    gtk_widget_destroy(dialog);

    if (!path)
        return;
    if (!path_in_export_dir(path)) {
        set_status(app, TRUE, "%s",
                   tr("Choose a file directly in Phone storage/Download, not a subfolder.",
                      "请选择“手机存储/Download”中的文件（不要选子文件夹）。"));
        g_free(path);
        return;
    }
    {
        /* The file is only read once, and never more than one bounded
         * profile: the preview prints canonical bytes for the check. */
        GStatBuf info;

        if (g_stat(path, &info) == 0 && info.st_size > DEPS_MAX_BYTES) {
            set_status(app, TRUE, "%s",
                       tr("That profile file is too large to import.",
                          "该配置文件过大，无法导入。"));
            g_free(path);
            return;
        }
    }
    base = g_path_get_basename(path);
    g_free(path);
    if (!valid_filename(base)) {
        set_status(app, TRUE, "%s",
                   tr("That file name cannot be used.",
                      "无法使用该文件名。"));
        g_free(base);
        return;
    }

    /* Read the file through the profile command, show what it resolved to,
     * and let the preview's Import (after the dependency gate) apply those
     * exact bytes. The Download file is never read a second time. */
    set_status(app, FALSE, "%s", tr("Reading the profile file…",
                                    "正在读取配置文件…"));
    catalog_preview_open_local(app, base);
    g_free(base);
}

static void
on_reset_clicked(GtkWidget *widget, gpointer user_data)
{
    App *app = user_data;
    gchar *id;
    gchar *primary;
    gboolean confirmed;
    GtkWidget *confirm;
    GtkWidget *reset;
    Job *job;

    (void)widget;
    if (app->busy)
        return;
    id = entry_id(app);
    if (!valid_id(id)) {
        set_status(app, TRUE, "%s",
                   tr("Choose an app or enter steam:<AppID> first.",
                      "请先选择应用或输入 steam:<AppID>。"));
        g_free(id);
        return;
    }

    primary = g_strdup_printf(tr("Reset the profile for %s?",
                                 "重置 %s 的配置？"), id);
    confirm = gtk_message_dialog_new(
        GTK_WINDOW(app->window),
        GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
        GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", primary);
    gtk_window_set_title(GTK_WINDOW(confirm), tr("Reset profile", "重置配置"));
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(confirm), "%s",
        tr("Its saved settings will be deleted. This cannot be undone.",
           "已保存的设置将被删除，且无法撤销。"));
    gtk_dialog_add_button(GTK_DIALOG(confirm),
                          tr("_Cancel", "_取消"), GTK_RESPONSE_CANCEL);
    reset = gtk_dialog_add_button(GTK_DIALOG(confirm),
                                  tr("_Reset", "_重置"), GTK_RESPONSE_ACCEPT);
    gtk_style_context_add_class(gtk_widget_get_style_context(reset),
                                "destructive-action");
    gtk_dialog_set_default_response(GTK_DIALOG(confirm), GTK_RESPONSE_CANCEL);
    confirmed = gtk_dialog_run(GTK_DIALOG(confirm)) == GTK_RESPONSE_ACCEPT;
    gtk_widget_destroy(confirm);
    g_free(primary);

    if (!confirmed) {
        g_free(id);
        return;
    }

    job = g_new0(Job, 1);
    job->app = app;
    job->op = OP_RESET;
    job->id = id;
    set_status(app, FALSE, "%s", tr("Resetting…", "正在重置…"));
    job_start(app, job);
}

static GtkWidget *
make_label(const gchar *text, gfloat xalign)
{
    GtkWidget *label = gtk_label_new(text);

    gtk_label_set_xalign(GTK_LABEL(label), xalign);
    return label;
}

static gboolean
on_delete_event(GtkWidget *widget, GdkEvent *event, gpointer user_data)
{
    App *app = user_data;

    (void)widget;
    (void)event;
    if (!app->busy)
        return FALSE;
    set_status(app, TRUE, "%s",
               tr("Wait for the current profile command to finish.",
                  "请等待当前配置命令完成。"));
    return TRUE;
}

static void
build_window(App *app, GtkApplication *application)
{
    GtkWidget *box;
    GtkWidget *grid;
    GtkWidget *label;
    GtkWidget *hint;
    GtkWidget *scroll;
    GtkWidget *actions;
    GtkWidget *status_box;
    GtkCssProvider *css;

    app->window = gtk_application_window_new(application);
    gtk_window_set_title(GTK_WINDOW(app->window),
                         tr("Compatibility Profiles", "应用兼容性配置"));
    gtk_window_set_default_size(GTK_WINDOW(app->window), 780, 640);
    gtk_window_set_icon_name(GTK_WINDOW(app->window), "preferences-system");

    css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        ".xdesx-error { color: #c01c28; }", -1, NULL);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(box, 18);
    gtk_widget_set_margin_end(box, 18);
    gtk_widget_set_margin_top(box, 16);
    gtk_widget_set_margin_bottom(box, 14);

    grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);

    label = make_label(tr("Application profile", "应用配置"), 0.0f);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 1, 1);

    app->combo = gtk_combo_box_text_new_with_entry();
    gtk_widget_set_hexpand(app->combo, TRUE);
    app->entry = gtk_bin_get_child(GTK_BIN(app->combo));
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->entry),
                                   tr("steam:AppID or desktop:ID",
                                      "steam:AppID 或 desktop:ID"));
    gtk_widget_set_tooltip_text(app->combo,
        tr("Installed desktop apps are listed by their desktop ID. Type a Steam AppID as steam:<number>.",
           "已安装的桌面应用按 desktop ID 列出。Steam 游戏请输入 steam:<数字>。"));
    gtk_grid_attach(GTK_GRID(grid), app->combo, 1, 0, 1, 1);

    app->reload = gtk_button_new_with_label(tr("Refresh", "刷新"));
    gtk_widget_set_tooltip_text(app->reload,
        tr("Reload the installed desktop apps.",
           "重新读取已安装的桌面应用。"));
    gtk_grid_attach(GTK_GRID(grid), app->reload, 2, 0, 1, 1);

    app->load = gtk_button_new_with_label(tr("Load", "读取"));
    gtk_widget_set_tooltip_text(app->load,
        tr("Show the resolved TOML for this profile.",
           "显示此配置解析后的 TOML。"));
    gtk_grid_attach(GTK_GRID(grid), app->load, 3, 0, 1, 1);

    hint = make_label(
        tr("Steam games use steam:<AppID>. Desktop apps are listed by their installed desktop ID.",
           "Steam 游戏使用 steam:<AppID>，桌面应用按已安装的 desktop ID 列出。"),
        0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(hint), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(hint), "dim-label");
    gtk_grid_attach(GTK_GRID(grid), hint, 0, 1, 4, 1);

    label = make_label(tr("GPU", "GPU"), 0.0f);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 2, 1, 1);

    app->gpu_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->gpu_combo), "auto",
                              tr("Automatic", "自动"));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->gpu_combo), "qualcomm",
                              "Qualcomm");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app->gpu_combo), "turnip",
                              "Turnip");
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(app->gpu_combo), "auto");
    gtk_widget_set_tooltip_text(app->gpu_combo,
        tr("Automatic keeps the desktop default. Qualcomm needs a vendor-enabled session; Turnip needs Freedreno and KGSL.",
           "“自动”沿用桌面默认。Qualcomm 需要启用厂商驱动的会话；Turnip 需要 Freedreno 和 KGSL。"));
    gtk_grid_attach(GTK_GRID(grid), app->gpu_combo, 1, 2, 1, 1);

    app->save = gtk_button_new_with_label(tr("Save", "保存"));
    gtk_widget_set_tooltip_text(app->save,
        tr("Save this GPU choice for the profile.",
           "为此配置保存所选的 GPU。"));
    gtk_grid_attach(GTK_GRID(grid), app->save, 2, 2, 2, 1);

    label = make_label(tr("Notes", "备注"), 0.0f);
    gtk_grid_attach(GTK_GRID(grid), label, 0, 3, 1, 1);

    /* Read-only: a note belongs to the profile file (written by the command
     * line or an imported profile). Selectable so it can be copied out; the
     * tooltip carries the whole text when the row is too narrow. */
    app->notes_entry = gtk_entry_new();
    gtk_widget_set_hexpand(app->notes_entry, TRUE);
    gtk_editable_set_editable(GTK_EDITABLE(app->notes_entry), FALSE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->notes_entry),
                                   tr("No note is saved for this profile.",
                                      "此配置没有备注。"));
    gtk_widget_set_tooltip_text(app->notes_entry,
        tr("The note saved in this profile, shown for reference.",
           "此配置中保存的备注，仅作显示。"));
    gtk_grid_attach(GTK_GRID(grid), app->notes_entry, 1, 3, 3, 1);

    label = make_label(tr("Resolved profile (TOML)", "解析后的配置（TOML）"), 0.0f);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), "heading");
    gtk_grid_attach(GTK_GRID(grid), label, 0, 4, 4, 1);

    gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);

    scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(scroll, -1, 250);
    app->toml_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(app->toml_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(app->toml_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(app->toml_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app->toml_view),
                                GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(app->toml_view), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(app->toml_view), 8);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(app->toml_view), 6);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(app->toml_view), 6);
    gtk_container_add(GTK_CONTAINER(scroll), app->toml_view);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);

    actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app->export_button = gtk_button_new_with_label(tr("Export…", "导出…"));
    gtk_widget_set_tooltip_text(app->export_button,
        tr("Save this profile to Phone storage/Download.",
           "将此配置保存到“手机存储/Download”。"));
    app->import_button = gtk_button_new_with_label(tr("Import…", "导入…"));
    gtk_widget_set_tooltip_text(app->import_button,
        tr("Load a profile file from Phone storage/Download and replace it.",
           "从“手机存储/Download”读取配置文件并替换现有配置。"));
    app->catalog_button = gtk_button_new_with_label(
        tr("Import from GitHub…", "从 GitHub 导入…"));
    gtk_widget_set_tooltip_text(app->catalog_button,
        tr("Choose a profile published for an installed app and import it.",
           "为已安装应用选择一个已发布的配置并导入。"));
    app->deps_button = gtk_button_new_with_label(
        tr("Check dependencies…", "检查依赖…"));
    gtk_widget_set_tooltip_text(app->deps_button,
        tr("Check what the saved profile for this app needs on this device.",
           "检查此应用已保存的配置在当前设备需要什么。"));
    app->reset_button = gtk_button_new_with_label(tr("Reset…", "重置…"));
    gtk_widget_set_tooltip_text(app->reset_button,
        tr("Delete this profile's saved settings.",
           "删除此配置已保存的设置。"));
    gtk_style_context_add_class(gtk_widget_get_style_context(app->reset_button),
                                "destructive-action");
    gtk_box_pack_start(GTK_BOX(actions), app->export_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(actions), app->import_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(actions), app->catalog_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(actions), app->deps_button, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(actions), app->reset_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), actions, FALSE, FALSE, 0);

    status_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    app->spinner = gtk_spinner_new();
    gtk_widget_set_valign(app->spinner, GTK_ALIGN_START);
    app->status = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(app->status), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(app->status), TRUE);
    gtk_label_set_selectable(GTK_LABEL(app->status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(app->status), 90);
    gtk_widget_set_hexpand(app->status, TRUE);
    gtk_box_pack_start(GTK_BOX(status_box), app->spinner, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(status_box), app->status, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), status_box, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(app->window), box);

    app->row_ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    reload_desktop_entries(app);

    g_signal_connect(app->combo, "notify::active",
                     G_CALLBACK(on_combo_active), app);
    g_signal_connect(app->entry, "activate",
                     G_CALLBACK(on_show_clicked), app);
    g_signal_connect(app->load, "clicked",
                     G_CALLBACK(on_show_clicked), app);
    g_signal_connect(app->reload, "clicked",
                     G_CALLBACK(on_reload_clicked), app);
    g_signal_connect(app->save, "clicked",
                     G_CALLBACK(on_save_clicked), app);
    g_signal_connect(app->export_button, "clicked",
                     G_CALLBACK(on_export_clicked), app);
    g_signal_connect(app->import_button, "clicked",
                     G_CALLBACK(on_import_clicked), app);
    g_signal_connect(app->catalog_button, "clicked",
                     G_CALLBACK(on_catalog_clicked), app);
    g_signal_connect(app->deps_button, "clicked",
                     G_CALLBACK(on_check_deps_clicked), app);
    g_signal_connect(app->reset_button, "clicked",
                     G_CALLBACK(on_reset_clicked), app);
    g_signal_connect(app->window, "delete-event",
                     G_CALLBACK(on_delete_event), app);

    if (g_file_test(RUN_TOOL, G_FILE_TEST_IS_EXECUTABLE))
        set_status(app, FALSE, "%s",
                   tr("Select an app or type a Steam AppID.",
                      "选择应用或输入 Steam AppID。"));
    else
        set_status(app, TRUE, "%s",
                   tr("The profile command is not installed (/usr/local/bin/xdesx-run). Run the xdesx Ubuntu session again.",
                      "配置命令未安装（/usr/local/bin/xdesx-run）。请重新启动 Ubuntu 会话。"));

    gtk_widget_show_all(app->window);
}

static void
on_activate(GtkApplication *application, gpointer user_data)
{
    App *app = user_data;

    if (app->window) {
        gtk_window_present(GTK_WINDOW(app->window));
        return;
    }
    build_window(app, application);
}

static gint
on_command_line(GApplication *application, GApplicationCommandLine *command, gpointer data)
{
    App *app = data;
    gint argc = 0;
    g_auto(GStrv) args = g_application_command_line_get_arguments(command, &argc);
    if (argc > 2 || (argc == 2 && !valid_id(args[1])))
        return 2;
    g_application_activate(application);
    if (argc == 2 && !app->busy) {
        gtk_entry_set_text(GTK_ENTRY(app->entry), args[1]);
        request_show(app, args[1]);
    }
    return 0;
}

int
main(int argc, char **argv)
{
    App app = { 0 };
    GtkApplication *application;
    gint status;

    application = gtk_application_new("io.github.n2ray.xdesx.Profiles",
                                      G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(application, "command-line", G_CALLBACK(on_command_line), &app);
    g_signal_connect(application, "activate", G_CALLBACK(on_activate), &app);
    status = g_application_run(G_APPLICATION(application), argc, argv);
    g_clear_pointer(&app.row_ids, g_hash_table_unref);
    g_object_unref(application);
    return status;
}
