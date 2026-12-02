// bench_vs.c: galley against lexbor (https://github.com/lexbor/lexbor),
// on the same inputs, best of N runs each.
//
//   html   FILE   parse to a document tree
//   css    FILE   parse a style sheet (rules, selectors, declarations)
//   style  HTML CSS   apply a sheet to a document: lexbor's cascade (the
//                 winning declaration per property) against galley's
//                 gal_style (cascade, inheritance and computed values of
//                 every property, with the UA sheet)
//
// Build (lexbor in .work/lexbor, built static):
//   cc -O2 -std=c99 -I.work/lexbor/source -o .work/bench_vs bench/bench_vs.c \
//      .work/lexbor/build/liblexbor_static.a -lm -lpthread
#define _POSIX_C_SOURCE 200809L
#define GALLEY_IMPLEMENTATION
#define GALLEY_HOSTED
#include "../galley.h"
#include <lexbor/html/html.h>
#include <lexbor/css/css.h>
#include <lexbor/style/style.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: bench_vs html|css|style FILE [CSS] [N]\n"); return 2; }
    char const *what = argv[1];
    int style = !strcmp(what, "style");
    int iters = argc > (style ? 4 : 3) ? atoi(argv[style ? 4 : 3]) : 5;
    gal_arena fa = gal_newarena(1 << 20);
    gal_str src = gal_readfile(&fa, argv[2]);
    gal_str css = style ? gal_readfile(&fa, argv[3]) : src;
    if (!src.data || !css.data) { fprintf(stderr, "cannot read input\n"); return 1; }
    double bg = 1e9, bl = 1e9;
    for (int i = 0; i < iters; i++) {
        // galley
        gal_arena a = gal_newarena(1 << 24);
        gal_ctx *cx = gal_new(&a, 0);
        double t0 = now();
        if (!strcmp(what, "html")) {
            gal_parse(cx, &a, src);
        } else if (!strcmp(what, "css")) {
            // what gal_style does per sheet: tokens, rules, selectors, values
            gal_doc *d = gal_parse(cx, &a, GAL_S(""));
            gal_t t;
            memset(&t, 0, sizeof t);
            t.cx = cx; t.arena = &a; t.doc = d;
            gal_comp C;
            memset(&C, 0, sizeof C);
            C.t = &t; C.cx = cx; C.d = d;
            C.R = (gal_ruleset *)gal_alloc(&a, sizeof(gal_ruleset), 16);
            gal_sheetsrc s;
            memset(&s, 0, sizeof s);
            s.css = src; s.url = GAL_S("bench.css"); s.origin = GAL_ORIGIN_AUTHOR; s.cond = -1;
            gal_compsheetarg ca = {&C, &s};
            gal_run_(&t, 0, gal_compsheet_job_, &ca);
        } else {
            gal_doc *d = gal_parse(cx, &a, src);
            gal_add_sheet(d, css, GAL_S("bench.css"), GAL_ORIGIN_AUTHOR);
            gal_media m = gal_screen(800, 600);
            gal_style(d, &m);
        }
        double t1 = now();
        if (t1 - t0 < bg) bg = t1 - t0;
        gal_freechain(&a);
        // lexbor
        if (getenv("NOLEXBOR")) continue;
        t0 = now();
        if (!strcmp(what, "html")) {
            lxb_html_document_t *doc = lxb_html_document_create();
            lxb_html_document_parse(doc, (lxb_char_t const *)src.data, (size_t)src.len);
            t1 = now();
            lxb_html_document_destroy(doc);
        } else if (!strcmp(what, "css")) {
            lxb_css_parser_t *p = lxb_css_parser_create();
            lxb_css_parser_init(p, NULL);
            lxb_css_parser_selectors_init(p);
            lxb_css_stylesheet_t *sst = lxb_css_stylesheet_create(NULL);
            lxb_css_stylesheet_parse(sst, p, (lxb_char_t const *)src.data, (size_t)src.len);
            t1 = now();
            lxb_css_stylesheet_destroy(sst, true);
            lxb_css_parser_destroy(p, true);
        } else {
            lxb_html_document_t *doc = lxb_html_document_create();
            lxb_style_init(doc);
            lxb_css_parser_t *p = lxb_css_parser_create();
            lxb_css_parser_init(p, NULL);
            lxb_css_parser_selectors_init(p);
            lxb_css_stylesheet_t *sst = lxb_css_stylesheet_create(NULL);
            lxb_css_stylesheet_parse(sst, p, (lxb_char_t const *)css.data, (size_t)css.len);
            lxb_html_document_stylesheet_attach(doc, sst);
            lxb_html_document_parse(doc, (lxb_char_t const *)src.data, (size_t)src.len);
            t1 = now();
            lxb_html_document_destroy(doc);
            lxb_css_stylesheet_destroy(sst, true);
            lxb_css_parser_destroy(p, true);
        }
        if (t1 - t0 < bl) bl = t1 - t0;
    }
    double mb = (double)(style ? src.len + css.len : src.len) / 1e6;
    printf("%-6s %-28s %7.1f MB  galley %8.2f ms (%6.1f MB/s)  lexbor %8.2f ms (%6.1f MB/s)\n",
           what, argv[2], mb, bg * 1e3, mb / bg, bl * 1e3, mb / bl);
    return 0;
}
