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

// A rectangle as drawn: through the transforms of box b and its
// ancestors (the bounding box, as getBoundingClientRect reports it).
static void drawn(gal_doc *d, int b, float *x, float *y, float *w, float *h)
{
    float a[6] = {1, 0, 0, 1, 0, 0}, m[6];
    int any = 0;
    for (int p = b; p >= 0; p = d->boxes[p].parent) {
        if (!gal_box_transform(d, p, m)) continue;
        float r[6] = {m[0] * a[0] + m[2] * a[1], m[1] * a[0] + m[3] * a[1], m[0] * a[2] + m[2] * a[3],
                      m[1] * a[2] + m[3] * a[3], m[0] * a[4] + m[2] * a[5] + m[4], m[1] * a[4] + m[3] * a[5] + m[5]};
        memcpy(a, r, sizeof(a));
        any = 1;
    }
    if (!any) return;
    float cx[4] = {*x, *x + *w, *x, *x + *w}, cy[4] = {*y, *y, *y + *h, *y + *h};
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int q = 0; q < 4; q++) {
        float tx = a[0] * cx[q] + a[2] * cy[q] + a[4], ty = a[1] * cx[q] + a[3] * cy[q] + a[5];
        if (tx < x0) x0 = tx;
        if (tx > x1) x1 = tx;
        if (ty < y0) y0 = ty;
        if (ty > y1) y1 = ty;
    }
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
}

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
    // scripting on, as Chromium records these pages, unless the page is
    // marked <html data-noscript> (tools/chrome_rects.py does the same)
    gal_parseopts po = {0};
    po.scripting = 1;
    for (ptrdiff_t i = 0; i + 19 <= src.len && i < 4096; i++)
        if (!memcmp(src.data + i, "<html data-noscript", 19)) { po.scripting = 0; break; }
    gal_doc *d = gal_parse_ex(cx, &a, src, &po);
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
        float bx = x->x, by = x->y, bw = x->w, bh = x->h;
        drawn(d, b, &bx, &by, &bw, &bh);
        printf("E %d %.*s %g %g %g %g\n", e, (int)nm.len, nm.data, bx, by, bw, bh);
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
            float rx = rn->x, ry = rn->y, rw = rn->w, rh = rn->h;
            drawn(d, b, &rx, &ry, &rw, &rh);
            printf("T %d %g %g %g %g\n", d->nodes[p].elem, rx, ry, rw, rh);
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
