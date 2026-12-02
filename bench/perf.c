// perf.c: the numbers bench/perf.sh records. Times (best of N) for
// parsing HTML, compiling a style sheet, styling and laying out a page,
// with 1 thread and with T.
//
//     perf PAGE.html SHEET.css N T
#define _POSIX_C_SOURCE 200809L
#define GALLEY_IMPLEMENTATION
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

int main(int argc, char **argv)
{
    if (argc < 5) return 2;
    int n = atoi(argv[3]), threads = atoi(argv[4]);
    gal_arena fa = gal_newarena(1 << 20);
    gal_str page = gal_readfile(&fa, argv[1]), css = gal_readfile(&fa, argv[2]);
    if (!page.data || !css.data) return 1;
    double parse = 1e9, sheet = 1e9, style1 = 1e9, layout1 = 1e9, styleT = 1e9, layoutT = 1e9;
    for (int i = 0; i < n; i++) {
        for (int t = 0; t < 2; t++) {
            gal_arena a = gal_newarena(1 << 24);
            gal_ctx *cx = gal_new(&a, 0);
            if (t) gal_hostthreads(cx, threads);
            double t0 = now();
            gal_doc *d = gal_parse(cx, &a, page);
            double t1 = now();
            gal_media m = gal_screen(800, 600);
            gal_style(d, &m);
            double t2 = now();
            gal_layout(d, &m);
            double t3 = now();
            if (!t) { if (t1 - t0 < parse) parse = t1 - t0; if (t2 - t1 < style1) style1 = t2 - t1; if (t3 - t2 < layout1) layout1 = t3 - t2; }
            else { if (t2 - t1 < styleT) styleT = t2 - t1; if (t3 - t2 < layoutT) layoutT = t3 - t2; }
            // the sheet alone, applied to an empty document
            if (!t) {
                gal_doc *e = gal_parse(cx, &a, GAL_S("<p>"));
                gal_add_sheet(e, css, GAL_S("perf.css"), GAL_ORIGIN_AUTHOR);
                double s0 = now();
                gal_style(e, &m);
                double s1 = now();
                if (s1 - s0 < sheet) sheet = s1 - s0;
            }
            gal_freechain(&a);
        }
    }
    printf("parse_ms\t%.2f\nsheet_ms\t%.2f\nstyle_ms\t%.2f\nlayout_ms\t%.2f\nstyle_%dt_ms\t%.2f\nlayout_%dt_ms\t%.2f\n",
           parse * 1e3, sheet * 1e3, style1 * 1e3, layout1 * 1e3, threads, styleT * 1e3, threads, layoutT * 1e3);
    return 0;
}
