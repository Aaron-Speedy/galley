// fuzz_css.c: libFuzzer target for CSS: the tokenizer and every parse
// entry point, An+B, colors, and the input as a style sheet applied to a
// fixed document that exercises selectors.
//
//     clang -std=c99 -g -O1 -fsanitize=fuzzer,address,undefined \
//           -o fuzz_css fuzz/fuzz_css.c
#define GALLEY_IMPLEMENTATION
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdlib.h>
#include <string.h>

static char const page[] =
    "<!doctype html><html lang=en><body class='a b'><div id=x class=c><p>t <span class=d>u</span></p>"
    "<ul><li>1<li class=e>2<li>3</ul><table><tr><td>4<td>5</table><svg><circle r=1></svg>"
    "<input type=checkbox checked><a href=#>l</a><section style='display:grid'><div>g</div></section>"
    "<div style='display:flex'><b>f</b><i>i</i></div></div></body></html>";

static char dump[1 << 16];

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    gal_str in = {(char const *)data, (ptrdiff_t)size};
    static gal_arena ca;
    static gal_ctx *cx;
    if (!cx) { ca = gal_newarena(1 << 20); cx = gal_new(&ca, 0); }
    gal_arena a = gal_newarena(1 << 16);
    gal_ctoks *ts = gal_css_tokenize(cx, &a, in, size & 1);
    if (!ts) abort();
    for (int what = GAL_CP_STYLESHEET; what <= GAL_CP_DECL; what++) {
        gal_cssnode *v;
        int n = gal_css_parse(cx, &a, ts, 0, ts->n - 1, what, &v);
        if (n < 0) abort();
    }
    int32_t A, B;
    gal_css_anb(ts, 0, ts->n - 1, &A, &B);
    gal_color c;
    ptrdiff_t ns = 0;
    gal_parse_color(cx, in, (int32_t)(size & 1), &c, dump, sizeof dump, &ns);
    // as a sheet on a document
    gal_str p = {page, (ptrdiff_t)sizeof(page) - 1};
    gal_doc *d = gal_parse(cx, &a, p);
    gal_add_sheet(d, in, GAL_S("fuzz.css"), GAL_ORIGIN_AUTHOR);
    gal_media m = gal_screen(800, 600);
    if (!gal_style(d, &m) || !gal_layout(d, &m)) abort();
    for (int e = 0; e < d->nelems; e++) gal_dump_style(d, d->elems[e], 1, dump, sizeof dump);
    gal_dump_layout(d, dump, sizeof dump);
    gal_freechain(&a);
    return 0;
}
