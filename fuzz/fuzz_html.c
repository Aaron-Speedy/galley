// fuzz_html.c: libFuzzer target for the HTML parser.
//
//     clang -std=c99 -g -O1 -fsanitize=fuzzer,address,undefined \
//           -o fuzz_html fuzz/fuzz_html.c
//
// Each input is parsed three ways: as a document, as a fragment (the
// context element chosen by the first byte), and through the tokenizer
// alone; the trees are dumped. Then it is parsed again with an arena
// whose grow callback fails at one allocation chosen from the input's
// hash: the parse must not crash, and must report the failure.
#define GALLEY_IMPLEMENTATION
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdlib.h>
#include <string.h>

static int ngrows, failat;

static void *grow_failing(void *ctx, ptrdiff_t *size)
{
    (void)ctx;
    if (++ngrows == failat) return 0;
    if (*size < 4096) *size = 4096;
    return malloc((size_t)*size);
}

static void drop(void *ctx, void *p, ptrdiff_t size)
{
    (void)ctx;
    (void)size;
    free(p);
}

static void ontoken(void *u, gal_token const *t) { (void)u; (void)t; }

static char dump[1 << 16];

static char const *const contexts[] = {
    "", "body", "div", "table", "tr", "td", "select", "template", "textarea", "title",
    "script", "style", "plaintext", "noscript", "svg", "math", "frameset", "html", "head",
};

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    gal_str in = {(char const *)data, (ptrdiff_t)size};
    gal_arena a = gal_newarena(1 << 16);
    gal_ctx *cx = gal_new(&a, 0);
    gal_doc *d = gal_parse(cx, &a, in);
    if (!d || gal_failed(d)) abort();   // malloc does not fail here
    gal_dump_tree(d, dump, sizeof dump);

    gal_parseopts o;
    memset(&o, 0, sizeof o);
    if (size) {
        char const *c = contexts[data[0] % (sizeof contexts / sizeof *contexts)];
        o.context.data = c;
        o.context.len = (ptrdiff_t)strlen(c);
        o.context_ns = data[0] >= 128 ? GAL_NS_SVG : GAL_NS_HTML;
        o.scripting = data[0] & 1;
    }
    d = gal_parse_ex(cx, &a, in, &o);
    if (!d || gal_failed(d)) abort();
    gal_dump_tree(d, dump, sizeof dump);
    gal_str none = {"", 0};
    gal_html_tokens(cx, &a, in, size ? data[size-1] % 6 : 0, none, ontoken, 0);
    gal_freechain(&a);

    // out of memory at a chosen allocation
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < size; i++) h = (h ^ data[i]) * 16777619u;
    ngrows = 0;
    failat = 1 + (int)(h % 64);
    gal_arena b;
    memset(&b, 0, sizeof b);
    b.grow = grow_failing;
    b.drop = drop;
    gal_ctx *cx2 = gal_new(&b, 0);
    if (cx2) {
        int before = ngrows;
        d = gal_parse(cx2, &b, in);
        if (d) {
            gal_dump_tree(d, dump, sizeof dump);
            if (ngrows >= failat && before < failat && !gal_failed(d)) abort();
        }
    }
    gal_freechain(&b);
    return 0;
}
