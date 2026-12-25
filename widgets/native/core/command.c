#include "widget.h"
#include <gio/gio.h>

typedef struct {
    GMainLoop *loop;
    char *text;
} Output;

static void finished(GObject *source, GAsyncResult *result, gpointer data) {
    Output *output = data;
    GSubprocess *child = G_SUBPROCESS(source);
    if (!g_subprocess_communicate_utf8_finish(child, result, &output->text, NULL, NULL) ||
        !g_subprocess_get_successful(child))
        g_clear_pointer(&output->text, g_free);
    g_main_loop_quit(output->loop);
}

static gboolean timeout(gpointer data) {
    g_cancellable_cancel(data);
    return G_SOURCE_REMOVE;
}

char *command(const char *directory, const char *const argv[]) {
    g_autoptr(GSubprocessLauncher) launcher =
        g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    if (directory) g_subprocess_launcher_set_cwd(launcher, directory);
    g_autoptr(GSubprocess) child = g_subprocess_launcher_spawnv(launcher, argv, NULL);
    if (!child) return NULL;
    g_autoptr(GMainContext) context = g_main_context_new();
    g_autoptr(GMainLoop) loop = g_main_loop_new(context, FALSE);
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_autoptr(GSource) timer = g_timeout_source_new_seconds(10);
    Output output = {.loop = loop};
    g_main_context_push_thread_default(context);
    g_source_set_callback(timer, timeout, cancel, NULL);
    g_source_attach(timer, context);
    g_subprocess_communicate_utf8_async(child, NULL, cancel, finished, &output);
    g_main_loop_run(loop);
    g_source_destroy(timer);
    if (g_cancellable_is_cancelled(cancel)) g_subprocess_force_exit(child);
    g_main_context_pop_thread_default(context);
    return output.text;
}
