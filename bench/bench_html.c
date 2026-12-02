// bench_html.c: parse speed. bench_html FILE [ITERATIONS]
// Prints the best time of the iterations, MB/s and the node count.
#define _POSIX_C_SOURCE 200809L
#define GALLEY_IMPLEMENTATION
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: bench_html FILE [N]\n"); return 2; }
    int iters = argc > 2 ? atoi(argv[2]) : 10;
    gal_arena fa = gal_newarena(1 << 20);
    gal_str src = gal_readfile(&fa, argv[1]);
    if (!src.data) { fprintf(stderr, "cannot read %s\n", argv[1]); return 1; }
    gal_arena a = gal_newarena(1 << 24);
    gal_ctx *cx = gal_new(&a, 0);
    double best = 1e9;
    int nodes = 0, errors = 0;
    for (int i = 0; i < iters; i++) {
        gal_mark m = gal_save(&a);
        double t0 = now();
        gal_doc *d = gal_parse(cx, &a, src);
        double t = now() - t0;
        if (t < best) best = t;
        nodes = d->nnodes;
        errors = d->nerrors;
        gal_reset(&a, m);
    }
    printf("%s: %.2f MB in %.2f ms best of %d: %.0f MB/s, %d nodes, %d parse errors\n", argv[1],
           (double)src.len / 1e6, best * 1e3, iters, (double)src.len / 1e6 / best, nodes, errors);
    gal_freechain(&a);
    gal_freechain(&fa);
    return 0;
}
