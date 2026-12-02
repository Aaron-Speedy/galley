#define _POSIX_C_SOURCE 200809L
// Threads: the same results whatever the number of threads. Styles and
// lays out pages with 1 thread and with N, and compares the computed
// styles and box trees byte for byte. Run under ThreadSanitizer too.
//
//     threads [-n N] [-time] page.html ...
#ifndef GALLEY_NO_IMPL
#define GALLEY_IMPLEMENTATION
#endif
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

// Everything galley computed, as text: styles of every element, the box
// tree with runs.
static char *dumpall(char const *path, int threads, double *ts, double *tl, long *len)
{
    gal_arena a = gal_newarena(1 << 22);
    gal_host host = {0};
    host.fetch = gal_hostfetch;
    gal_ctx *cx = gal_new(&a, &host);
    if (threads > 1) gal_hostthreads(cx, threads);
    gal_str src = gal_readfile(&a, path);
    if (!src.data) { fprintf(stderr, "threads: cannot read %s\n", path); exit(2); }
    gal_doc *d = gal_parse(cx, &a, src);
    d->url.data = path;
    d->url.len = (ptrdiff_t)strlen(path);
    gal_media m = gal_screen(800, 600);
    double t0 = now();
    if (!gal_style(d, &m)) { fprintf(stderr, "style failed\n"); exit(1); }
    double t1 = now();
    if (!gal_layout(d, &m)) { fprintf(stderr, "layout failed\n"); exit(1); }
    double t2 = now();
    if (ts) *ts = t1 - t0;
    if (tl) *tl = t2 - t1;
    size_t cap = 1 << 24, n = 0;
    char *out = malloc(cap);
    for (int e = 0; e < d->nelems; e++) {
        for (;;) {
            ptrdiff_t k = gal_dump_style(d, d->elems[e], 1, out + n, (ptrdiff_t)(cap - n));
            if ((size_t)k < cap - n) { n += (size_t)k; break; }
            cap *= 2;
            out = realloc(out, cap);
        }
    }
    for (;;) {
        ptrdiff_t k = gal_dump_layout(d, out + n, (ptrdiff_t)(cap - n));
        if ((size_t)k < cap - n) { n += (size_t)k; break; }
        cap *= 2;
        out = realloc(out, cap);
    }
    gal_freechain(&a);
    *len = (long)n;
    return out;
}

int main(int argc, char **argv)
{
    int n = 8, timing = 0, fails = 0, pages = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n") && i + 1 < argc) { n = atoi(argv[++i]); continue; }
        if (!strcmp(argv[i], "-time")) { timing = 1; continue; }
        long l1, l2;
        double s1, y1, s2, y2;
        char *a = dumpall(argv[i], 1, &s1, &y1, &l1);
        char *b = dumpall(argv[i], n, &s2, &y2, &l2);
        pages++;
        if (l1 != l2 || memcmp(a, b, (size_t)l1)) {
            fails++;
            printf("DIFFER %s (%ld vs %ld bytes)\n", argv[i], l1, l2);
        }
        if (timing) printf("%s: style %.1f ms (1) %.1f ms (%d), layout %.1f ms (1) %.1f ms (%d)\n",
                           argv[i], s1 * 1e3, s2 * 1e3, n, y1 * 1e3, y2 * 1e3, n);
        free(a);
        free(b);
    }
    printf("threads: %d/%d pages identical with %d threads\n", pages - fails, pages, n);
    return fails != 0;
}
