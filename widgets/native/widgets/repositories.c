#include "desktop.h"
#include <git2.h>

static gboolean full_scan = TRUE;
static gint64 rescan;
static GHashTable *changes, *batch;

static void init(void) {
    if (git_libgit2_init() < 0) g_error("Cannot initialize libgit2");
    changes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
}

void repository_changed(const char *name) {
    if (!name) full_scan = TRUE;
    else if (!full_scan) g_hash_table_add(changes, g_strdup(name));
}

static void hide(void) { full_scan = TRUE; }

static gboolean prepare(gint64 now) {
    g_clear_pointer(&batch, g_hash_table_unref);
    if (full_scan || now >= rescan) {
        rescan = now + 900;
        g_hash_table_remove_all(changes);
    } else {
        if (!g_hash_table_size(changes)) return FALSE;
        batch = changes;
        changes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    }
    full_scan = !monitoring_repositories();
    return TRUE;
}

static int unpushed(git_repository *repo, git_reference *head, size_t *ahead) {
    git_reference *remote = NULL;
    if (git_reference_is_branch(head) && !git_branch_upstream(&remote, head)) {
        size_t behind;
        int rc = git_graph_ahead_behind(ahead, &behind, repo, git_reference_target(head), git_reference_target(remote));
        git_reference_free(remote);
        return rc;
    }
    git_revwalk *walk = NULL;
    git_oid id;
    int rc = git_revwalk_new(&walk, repo);
    if (!rc) rc = git_revwalk_push_head(walk);
    if (!rc) rc = git_revwalk_hide_glob(walk, "refs/remotes/*");
    if (!rc)
        while (!(rc = git_revwalk_next(&id, walk)))
            ++*ahead;
    git_revwalk_free(walk);
    return rc == GIT_ITEROVER ? 0 : rc;
}

static int count_new_files(git_diff *diff, gboolean unborn, size_t *added, size_t *removed) {
    for (size_t i = 0; i < git_diff_num_deltas(diff); i++) {
        const git_diff_delta *delta = git_diff_get_delta(diff, i);
        if (!unborn && delta->status != GIT_DELTA_UNTRACKED) continue;
        git_patch *patch = NULL;
        if (git_patch_from_diff(&patch, diff, i)) return -1;
        if (!patch) continue;
        size_t plus, minus;
        int rc = git_patch_line_stats(NULL, &plus, &minus, patch);
        git_patch_free(patch);
        if (rc) return rc;
        *added += plus;
        *removed += minus;
    }
    return 0;
}

static int count_tracked(const char *path, size_t *added, size_t *removed) {
    g_autofree char *stats =
        command(path, (const char *[]){"git", "--no-optional-locks", "-c", "core.quotePath=true", "diff", "--numstat",
                                       "--no-ext-diff", "--no-textconv", "HEAD", "--", NULL});
    if (!stats) return -1;
    for (char *p = stats; p && *p;) {
        if (g_ascii_isdigit(*p)) {
            char *end;
            *added += g_ascii_strtoull(p, &end, 10);
            if (*end != '\t') return -1;
            *removed += g_ascii_strtoull(end + 1, NULL, 10);
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
    return 0;
}

static void scan(GPtrArray *rows, const char *path, const char *name) {
    git_repository *repo = NULL;
    git_reference *head = NULL;
    git_tree *tree = NULL;
    git_diff *diff = NULL, *workdir = NULL;
    git_diff_options options;
    size_t ahead = 0, added = 0, removed = 0, files = 0;
    int rc = git_repository_open_ext(&repo, path, GIT_REPOSITORY_OPEN_NO_SEARCH, NULL);
    if (!rc) {
        rc = git_repository_head(&head, repo);
        if (rc == GIT_EUNBORNBRANCH) rc = 0;
        else if (!rc) {
            rc = unpushed(repo, head, &ahead);
            if (!rc) rc = git_reference_peel((git_object **)&tree, head, GIT_OBJECT_TREE);
        }
    }
    if (!rc) {
        git_diff_options_init(&options, GIT_DIFF_OPTIONS_VERSION);
        options.flags = GIT_DIFF_INCLUDE_UNTRACKED | GIT_DIFF_RECURSE_UNTRACKED_DIRS | GIT_DIFF_SHOW_UNTRACKED_CONTENT;
        rc = git_diff_tree_to_index(&diff, repo, tree, NULL, &options);
        if (!rc) rc = git_diff_index_to_workdir(&workdir, repo, NULL, &options);
        if (!rc) rc = git_diff_merge(diff, workdir);
    }
    if (!rc && git_diff_num_deltas(diff)) {
        git_diff_find_options find;
        git_diff_find_options_init(&find, GIT_DIFF_FIND_OPTIONS_VERSION);
        find.flags = GIT_DIFF_FIND_RENAMES;
        rc = git_diff_find_similar(diff, &find);
        size_t tracked = git_diff_num_deltas(diff) - git_diff_num_deltas_of_type(diff, GIT_DELTA_UNTRACKED);
        files = tracked + git_diff_num_deltas_of_type(workdir, GIT_DELTA_UNTRACKED);
        if (!rc) rc = count_new_files(head ? workdir : diff, !head, &added, &removed);
        if (!rc && head && tracked) rc = count_tracked(path, &added, &removed);
    }
    if (rc) row(rows, name, "unavailable");
    else if (files || ahead) {
        char value[64] = "";
        if (added || removed) g_snprintf(value, sizeof value, "+%zu", added);
        else if (files) g_snprintf(value, sizeof value, "%zu file%s", files, files == 1 ? "" : "s");
        Row *r = row(rows, name, value);
        if (removed) r->removed = g_strdup_printf(" −%zu", removed);
        if (ahead) r->suffix = g_strdup_printf(files ? " ↑%zu" : "%zu unpushed", ahead);
    }
    git_diff_free(diff);
    git_diff_free(workdir);
    git_tree_free(tree);
    git_reference_free(head);
    git_repository_free(repo);
}

static void visit(Request *request, const char *path, const char *name) {
    if (!batch || g_hash_table_contains(batch, name)) {
        scan(request->rows, path, name);
        return;
    }
    GPtrArray *previous = request->widget->rows;
    for (guint i = 1; previous && i < previous->len; i++) {
        Row *old = previous->pdata[i];
        if (strcmp(old->label, name)) continue;
        Row *r = row(request->rows, name, old->value);
        r->removed = g_strdup(old->removed);
        r->suffix = g_strdup(old->suffix);
        break;
    }
}

static void repositories(Request *request) {
    const char *excluded = g_getenv("EXCLUDED_REPO");
    g_autoptr(GDir) dir = g_dir_open(code_dir, 0, NULL);
    row(request->rows, "Git changes ↻", NULL);
    if (dir) {
        g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
        const char *name;
        while ((name = g_dir_read_name(dir))) {
            if (*name == '.' || !g_strcmp0(name, excluded)) continue;
            g_autofree char *git = g_build_filename(code_dir, name, ".git", NULL);
            if (g_file_test(git, G_FILE_TEST_EXISTS)) g_ptr_array_add(names, g_strdup(name));
        }
        g_ptr_array_sort_values(names, (GCompareFunc)g_strcmp0);
        for (guint i = 0; i < names->len && current(request); i++) {
            g_autofree char *path = g_build_filename(code_dir, names->pdata[i], NULL);
            visit(request, path, names->pdata[i]);
        }
    } else row(request->rows, "Code", "unavailable");
    if (*chezmoi_dir && current(request)) visit(request, chezmoi_dir, "chezmoi");
    if (request->rows->len == 1) g_ptr_array_set_size(request->rows, 0);
}

static void refresh(int value);
static void draw(Canvas *c, GPtrArray *rows);

static gboolean finish(Request *request) {
    (void)request;
    return TRUE;
}

Widget repositories_widget = {.id = "repositories",
                              .ac = 30,
                              .battery = 120,
                              .init = init,
                              .hide = hide,
                              .prepare = prepare,
                              .collect = repositories,
                              .finish = finish,
                              .render = draw};

gboolean repositories_enabled(void) { return repositories_widget.enabled; }

static void refresh(int value) {
    (void)value;
    full_scan = TRUE;
    refresh_widget(&repositories_widget, 0);
}

static void draw(Canvas *c, GPtrArray *rows) {
    heading(c, ((Row *)rows->pdata[0])->label, repositories_widget.pending ? NULL : refresh);
    draw_rows(c, rows, 1);
}
