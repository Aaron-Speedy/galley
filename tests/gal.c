// gal: a command-line look at galley's results.
//
//     gal tree   page.html        the document tree (html5lib format)
//     gal style  page.html        each element's non-initial computed values
//     gal layout page.html        the box tree (once layout exists)
//
// -t N uses N threads; -w W -h H sets the viewport (800x600).
#ifndef GALLEY_NO_IMPL
#define GALLEY_IMPLEMENTATION
#endif
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void diag(void *ctx, gal_diag const *d)
{
    (void)ctx;
    if (getenv("GAL_DIAG")) fprintf(stderr, "diag %d: %.*s (%.*s)\n", d->code, (int)d->msg.len, d->msg.data, (int)d->src.len, d->src.data);
}

int main(int argc, char **argv)
{
    int threads = 0;
    float w = 800, h = 600;
    char const *cmd = 0, *path = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-t") && i + 1 < argc) threads = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-w") && i + 1 < argc) w = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "-h") && i + 1 < argc) h = (float)atof(argv[++i]);
        else if (!cmd) cmd = argv[i];
        else path = argv[i];
    }
    if (!cmd || !path) { fprintf(stderr, "usage: gal tree|style|layout [-t N] page.html\n"); return 2; }
    gal_arena a = gal_newarena(1 << 20);
    gal_host host = {0};
    host.diag = diag;
    host.fetch = gal_hostfetch;
    gal_ctx *cx = gal_new(&a, &host);
    if (threads > 1) gal_hostthreads(cx, threads);
    gal_str src = gal_readfile(&a, path);
    if (!src.data) { fprintf(stderr, "gal: cannot read %s\n", path); return 1; }
    gal_doc *d = gal_parse(cx, &a, src);
    d->url.data = path;
    d->url.len = (ptrdiff_t)strlen(path);
    static char buf[1 << 22];
    if (!strcmp(cmd, "tree")) {
        ptrdiff_t n = gal_dump_tree(d, buf, sizeof buf);
        fwrite(buf, 1, n < (ptrdiff_t)sizeof buf ? n : (ptrdiff_t)sizeof buf, stdout);
        return 0;
    }
    gal_media m = gal_screen(w, h);
    if (!gal_style(d, &m)) { fprintf(stderr, "gal: style failed\n"); return 1; }
    if (!strcmp(cmd, "style")) {
        for (int e = 0; e < d->nelems; e++) {
            int node = d->elems[e];
            gal_str name = gal_atom_name(d, d->nodes[node].name);
            printf("<%.*s> #%d\n", (int)name.len, name.data, e);
            ptrdiff_t n = gal_dump_style(d, node, 0, buf, sizeof buf);
            for (char *p = buf, *end = buf + n; p < end;) {
                char *nl = memchr(p, '\n', end - p);
                if (!nl) nl = end;
                printf("    %.*s\n", (int)(nl - p), p);
                p = nl + 1;
            }
            for (int pk = 1; pk < GAL_PSEUDO_COUNT; pk++) {
                gal_cstyle const *ps = gal_pseudo_style(d, node, pk);
                if (!ps) continue;
                printf("    ::%s display=%d content_kind=%d ncontent=%d\n", pk == 1 ? "before" : pk == 2 ? "after" : pk == 3 ? "marker" : "placeholder",
                       ps->display, ps->content_kind, ps->ncontent);
            }
        }
        return 0;
    }
    if (!strcmp(cmd, "layout")) {
        if (!gal_layout(d, &m)) { fprintf(stderr, "gal: layout failed\n"); return 1; }
        ptrdiff_t n = gal_dump_layout(d, buf, sizeof buf);
        fwrite(buf, 1, n < (ptrdiff_t)sizeof buf ? n : (ptrdiff_t)sizeof buf, stdout);
    }
    gal_freechain(&a);
    return 0;
}
