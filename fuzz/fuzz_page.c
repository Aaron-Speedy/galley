// fuzz_page.c: libFuzzer target for the whole pipeline: parse, style
// (sheets, @import through a fetch that serves parts of the input,
// selectors, the cascade, var()), layout, hit testing and the dumps.
//
//     clang -std=c99 -g -O1 -fsanitize=fuzzer,address,undefined \
//           -o fuzz_page fuzz/fuzz_page.c
//
// The first byte picks the viewport and media; the input is the page.
// Linked and imported sheets are served from the input after its first
// NUL byte (so a corpus can hold page and sheet). Then everything runs
// again with an arena that fails at one allocation chosen from the
// input's hash: no crash, and the failure must be reported.
#define GALLEY_IMPLEMENTATION
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdlib.h>
#include <string.h>

static int ngrows, failat;
static gal_str sheet;

static void *grow_failing(void *ctx, ptrdiff_t *size)
{
    (void)ctx;
    if (++ngrows == failat) return 0;
    if (*size < 4096) *size = 4096;
    return malloc((size_t)*size);
}
static void drop(void *ctx, void *p, ptrdiff_t size) { (void)ctx; (void)size; free(p); }

static int32_t fetch(void *ctx, gal_str base, gal_str url, gal_arena *a, gal_str *out)
{
    (void)ctx; (void)base; (void)a;
    if (!sheet.len) return 0;
    // different URLs get different suffixes of the sheet
    ptrdiff_t off = url.len % (sheet.len ? sheet.len : 1);
    out->data = sheet.data + off;
    out->len = sheet.len - off;
    return 1;
}

static char dump[1 << 16];

// One context for the process (contexts are read-only once made); each
// input gets fresh documents in fresh arenas.
static gal_ctx *context(void)
{
    static gal_arena ca;
    static gal_ctx *cx;
    if (!cx) {
        gal_host h;
        memset(&h, 0, sizeof h);
        h.fetch = fetch;
        ca = gal_newarena(1 << 20);
        cx = gal_new(&ca, &h);
    }
    return cx;
}

static int run(gal_arena *a, gal_str in, int mediabyte, int *failed)
{
    gal_ctx *cx = context();
    if (!cx) { *failed = 1; return 0; }
    gal_doc *d = gal_parse(cx, a, in);
    if (!d) { *failed = 1; return 0; }
    gal_media m = gal_screen((float)(mediabyte & 7) * 150, (float)(mediabyte >> 3 & 7) * 100 + 1);
    m.dark = mediabyte >> 6 & 1;
    m.type = mediabyte >> 7;
    int ok = !gal_failed(d) && gal_style(d, &m) && gal_layout(d, &m);
    if (ok) {
        gal_dump_layout(d, dump, sizeof dump);
        for (int e = 0; e < d->nelems && e < 64; e++) gal_dump_style(d, d->elems[e], 0, dump, sizeof dump);
        for (int k = 0; k < 16; k++) gal_hit(d, (float)(k * 37 % 800), (float)(k * 53 % 600));
        // every box's geometry must be finite
        for (int b = 0; b < d->nboxes; b++) {
            gal_box const *x = &d->boxes[b];
            if (x->x != x->x || x->y != x->y || x->w != x->w || x->h != x->h) abort();
        }
    }
    *failed = gal_failed(d);
    return ok;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (!size) return 0;
    int mediabyte = data[0];
    gal_str in = {(char const *)data + 1, (ptrdiff_t)size - 1};
    sheet.data = 0;
    sheet.len = 0;
    for (size_t i = 1; i < size; i++) {
        if (data[i] == 0) {
            sheet.data = (char const *)data + i + 1;
            sheet.len = (ptrdiff_t)(size - i - 1);
            in.len = (ptrdiff_t)(i - 1);
            break;
        }
    }
    gal_arena a = gal_newarena(1 << 16);
    int failed = 0;
    run(&a, in, mediabyte, &failed);
    if (failed) abort();   // malloc does not fail here
    gal_freechain(&a);

    uint32_t h = 2166136261u;
    for (size_t i = 0; i < size; i++) h = (h ^ data[i]) * 16777619u;
    ngrows = 0;
    failat = 1 + (int)(h % 200);
    gal_arena b;
    memset(&b, 0, sizeof b);
    b.grow = grow_failing;
    b.drop = drop;
    int ok = run(&b, in, mediabyte, &failed);
    if (ngrows >= failat && ok && !failed) abort();   // a failure went unreported
    gal_freechain(&b);
    return 0;
}
