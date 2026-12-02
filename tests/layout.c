// Layout differential test: lay out pages and print galley's boxes in
// tools/layout_compare.py's format (P, E and T lines).
//
//     layout [-t N] tests/layout              every page under a directory
//     layout [-t N] page.html ...             given pages
//
// Pages are named by their path relative to tests/layout, without .html.
#ifndef GALLEY_NO_IMPL
#define GALLEY_IMPLEMENTATION
#endif
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>

static int threads;

static void page(char const *path)
{
    gal_arena a = gal_newarena(1 << 20);
    gal_host host = {0};
    host.fetch = gal_hostfetch;
    gal_ctx *cx = gal_new(&a, &host);
    if (threads > 1) gal_hostthreads(cx, threads);
    gal_str src = gal_readfile(&a, path);
    if (!src.data) { fprintf(stderr, "layout: cannot read %s\n", path); gal_freechain(&a); return; }
    char const *rel = strstr(path, "tests/layout/");
    rel = rel ? rel + 13 : path;
    printf("P %.*s\n", (int)(strlen(rel) - 5), rel);
    gal_doc *d = gal_parse(cx, &a, src);
    d->url.data = path;
    d->url.len = (ptrdiff_t)strlen(path);
    gal_media m = gal_screen(800, 600);
    if (!gal_style(d, &m) || !gal_layout(d, &m)) { printf("# failed\n"); gal_freechain(&a); return; }
    // element boxes: each element's principal box (inline: the union of fragments)
    int *first = calloc((size_t)d->nnodes + 1, sizeof(int));
    for (int n = 0; n <= d->nnodes; n++) first[n] = -1;
    for (int b = d->nboxes - 1; b >= 0; b--) {
        gal_box const *x = &d->boxes[b];
        if (x->node > 0 && !(x->flags & GAL_BF_ANON) && !x->pseudo) first[x->node] = b;
    }
    for (int e = 0; e < d->nelems; e++) {
        int node = d->elems[e];
        gal_str nm = gal_atom_name(d, d->nodes[node].name);
        int b = first[node];
        if (b < 0) { printf("E %d %.*s none\n", e, (int)nm.len, nm.data); continue; }
        gal_box const *x = &d->boxes[b];
        printf("E %d %.*s %g %g %g %g\n", e, (int)nm.len, nm.data, x->x, x->y, x->w, x->h);
    }
    // text runs, by text node in tree order
    for (int n = 1; n < d->nnodes; n++) {
        if (d->nodes[n].type != GAL_TEXT) continue;
        int p = d->nodes[n].parent;
        if (!p || d->nodes[p].type != GAL_ELEMENT) continue;
        int b = first[n];
        if (b < 0) continue;
        gal_box const *x = &d->boxes[b];
        for (int r = x->run; r < x->run + x->nruns; r++) {
            gal_run const *rn = &d->runs[r];
            printf("T %d %g %g %g %g\n", d->nodes[p].elem, rn->x, rn->y, rn->w, rn->h);
        }
    }
    free(first);
    gal_freechain(&a);
}

static int cmp(void const *a, void const *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void walk(char const *dir)
{
    DIR *dp = opendir(dir);
    if (!dp) { page(dir); return; }
    char **names = 0;
    int n = 0, cap = 0;
    struct dirent *de;
    while ((de = readdir(dp))) {
        if (de->d_name[0] == '.' || !strcmp(de->d_name, "expected")) continue;
        if (n == cap) { cap = cap ? cap * 2 : 64; names = realloc(names, sizeof(char *) * cap); }
        size_t l = strlen(dir) + strlen(de->d_name) + 2;
        names[n] = malloc(l);
        snprintf(names[n], l, "%s/%s", dir, de->d_name);
        n++;
    }
    closedir(dp);
    qsort(names, n, sizeof(char *), cmp);
    for (int i = 0; i < n; i++) {
        size_t l = strlen(names[i]);
        DIR *sub = opendir(names[i]);
        if (sub) { closedir(sub); walk(names[i]); }
        else if (l > 5 && !strcmp(names[i] + l - 5, ".html")) page(names[i]);
        free(names[i]);
    }
    free(names);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-t") && i + 1 < argc) { threads = atoi(argv[++i]); continue; }
        walk(argv[i]);
    }
    return 0;
}
