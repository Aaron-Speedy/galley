// Extensions: every registry, through the public API.
#ifndef GALLEY_NO_IMPL
#define GALLEY_IMPLEMENTATION
#endif
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL %s\n", msg); fails++; } } while (0)

// :--even-id matches elements whose id has an even length
static int32_t evenid(void *ctx, gal_doc *d, int32_t node, gal_str arg)
{
    (void)ctx; (void)arg;
    gal_str v = gal_attr_get(d, node, GAL_A_id);
    return v.data && v.len % 2 == 0;
}
// :--attr-is(name) matches elements having that attribute
static int32_t attris(void *ctx, gal_doc *d, int32_t node, gal_str arg)
{
    (void)ctx;
    gal_atom a = gal_atom_find(d, arg);
    return a && gal_attr_get(d, node, a).data != 0;
}
// --double(x) -> calc(x * 2)
static int32_t dbl(void *ctx, gal_str args, gal_arena *a, gal_str *out)
{
    (void)ctx;
    char *p = gal_alloc(a, args.len + 16, 1);
    if (!p) return 0;
    int n = sprintf(p, "calc(%.*s * 2)", (int)args.len, args.data);
    out->data = p;
    out->len = n;
    return 1;
}
// a computed-value hook: force headings to weight 900
static void hook(void *ctx, gal_doc *d, int32_t node, int32_t pseudo, gal_cstyle *s)
{
    (void)ctx;
    if (pseudo == 0 && d->nodes[node].name == GAL_A_h1) s->font_weight = 900;
}
// @--note { ... }: counts its uses
static int notes;
static void note(void *ctx, gal_doc *d, gal_ctoks const *ts, int32_t pb, int32_t pe, int32_t bb, int32_t be)
{
    (void)ctx; (void)d; (void)ts; (void)pb; (void)pe; (void)bb; (void)be;
    notes++;
}
// display: --row: children side by side, each at its max-content width
static void rowlayout(void *ctx, gal_lctx *L, int32_t box, float availw, float availh, float *w, float *h)
{
    (void)ctx; (void)availh;
    float x = 0, hh = 0;
    for (int32_t c = gal_lctx_first(L, box); c >= 0; c = gal_lctx_next(L, c)) {
        float cw, ch;
        gal_lctx_layout(L, c, availw / 2, -1, &cw, &ch);
        gal_lctx_place(L, c, x, 0);
        x += cw;
        if (ch > hh) hh = ch;
    }
    *w = x;
    *h = hh;
}

static char buf[1 << 16];

static int has(gal_doc *d, char const *id, char const *line)
{
    for (int n = 1; n < d->nnodes; n++) {
        gal_str v = gal_attr_get(d, n, GAL_A_id);
        if (!v.data || v.len != (ptrdiff_t)strlen(id) || memcmp(v.data, id, (size_t)v.len)) continue;
        ptrdiff_t k = gal_dump_style(d, n, 1, buf, sizeof buf - 1);
        buf[k] = 0;
        return strstr(buf, line) != 0;
    }
    return 0;
}

static int seq(gal_str a, gal_str b) { return a.len == b.len && (!a.len || !memcmp(a.data, b.data, (size_t)a.len)); }
static int32_t urlfetch(void *ctx, gal_str base, gal_str url, gal_arena *ar, gal_str *out)
{
    (void)ctx; (void)ar; (void)base; (void)url;
    static char const css[] = "p{background:url(../img/x.png)}@font-face{font-family:F;src:url(//cdn.ex.com/f.woff2),url(\"/f/../f.ttf#x\")}";
    out->data = css;
    out->len = (int32_t)sizeof(css) - 1;
    return 1;
}

int main(void)
{
    gal_arena a = gal_newarena(1 << 20);
    gal_ctx *cx = gal_new(&a, 0);
    CHECK(gal_ext_pseudoclass(cx, GAL_S("--even-id"), evenid, 0) >= 0, "register pseudo-class");
    CHECK(gal_ext_pseudoclass(cx, GAL_S("--attr-is"), attris, 0) >= 0, "register functional pseudo-class");
    CHECK(gal_ext_uastyle(cx, GAL_S("my-card { display: block; margin: 3px }")) >= 0, "UA style");
    CHECK(gal_ext_unit(cx, GAL_S("u"), 4, 0, 0, 0) >= 0, "unit");
    CHECK(gal_ext_unit(cx, GAL_S("px"), 4, 0, 0, 0) < 0, "built-in unit names refused");
    CHECK(gal_ext_property(cx, GAL_S("--size"), GAL_S("<length>"), 0, GAL_S("7px")) >= 0, "typed property");
    CHECK(gal_ext_function(cx, GAL_S("--double"), dbl, 0) >= 0, "function");
    CHECK(gal_ext_computed(cx, hook, 0) >= 0, "hook");
    CHECK(gal_ext_atrule(cx, GAL_S("--note"), note, 0) >= 0, "at-rule");
    CHECK(gal_ext_display(cx, GAL_S("--row"), rowlayout, 0) >= 0, "display");
    gal_str html = GAL_S(
        "<style>"
        ":--even-id { color: red }"
        ":--attr-is(data-x) { margin-left: 5u }"
        "#a { --size: 2em; font-size: 10px }"
        "#b { width: --double(5px) }"
        "@--note something { a: b }"
        "@property --tint { syntax: '<color>'; inherits: true; initial-value: blue }"
        "#c { --tint: rgb(0 128 0) }"
        ".row { display: --row; width: 100px }"
        ".row > div { width: 20px; height: 10px }"
        "</style>"
        "<my-card id=card></my-card><p id=ab data-x>x</p><p id=abc>y</p>"
        "<div id=a></div><div id=b></div><h1 id=h>t</h1><div id=c><span id=d></span></div>"
        "<div class=row id=r><div id=r1></div><div id=r2></div></div>");
    gal_doc *d = gal_parse(cx, &a, html);
    CHECK(gal_ext_unit(cx, GAL_S("v"), 1, 0, 0, 0) < 0, "registration refused after use");
    gal_media m = gal_screen(800, 600);
    CHECK(gal_style(d, &m), "style");
    CHECK(has(d, "ab", "\ncolor: rgb(255, 0, 0);"), ":--even-id matches");
    CHECK(!has(d, "abc", "\ncolor: rgb(255, 0, 0);"), ":--even-id does not match odd");
    CHECK(has(d, "ab", "margin-left: 20px;"), ":--attr-is() and the u unit");
    CHECK(has(d, "card", "display: block;") && has(d, "card", "margin-top: 3px;"), "UA style for a new element");
    CHECK(has(d, "a", "--size: 20px;"), "typed property computes em");
    CHECK(has(d, "d", "--size: 7px;"), "typed non-inherited property has its initial value");
    CHECK(has(d, "d", "--tint: rgb(0, 128, 0);"), "@property inherits");
    CHECK(has(d, "h", "--tint: rgb(0, 0, 255);"), "@property initial value");
    CHECK(has(d, "b", "width: 10px;"), "custom function");
    CHECK(has(d, "h", "font-weight: 900;"), "computed-value hook");
    CHECK(notes == 1, "custom at-rule called once");
    CHECK(gal_layout(d, &m), "layout");
    int r1 = -1, r2 = -1;
    for (int n = 1; n < d->nnodes; n++) {
        gal_str v = gal_attr_get(d, n, GAL_A_id);
        if (v.data && v.len == 2 && !memcmp(v.data, "r1", 2)) r1 = gal_box_of(d, n);
        if (v.data && v.len == 2 && !memcmp(v.data, "r2", 2)) r2 = gal_box_of(d, n);
    }
    CHECK(r1 >= 0 && r2 >= 0 && d->boxes[r2].x - d->boxes[r1].x == 20 && d->boxes[r1].y == d->boxes[r2].y, "custom display lays out a row");
    // text decorations propagate into inline descendants, not into inline blocks
    {
        gal_doc *d2 = gal_parse(cx, &a, GAL_S("<p style='text-decoration:underline'><b id=x>x</b><span id=y style='display:inline-block'>y</span></p>"));
        gal_style(d2, &m);
        int bx = 0, by = 0;
        for (int n = 1; n < d2->nnodes; n++) {
            gal_str v = gal_attr_get(d2, n, GAL_A_id);
            if (v.data && v.data[0] == 'x') bx = n;
            if (v.data && v.data[0] == 'y') by = n;
        }
        CHECK(gal_style_of(d2, bx)->ndecorations == 1 && gal_style_of(d2, bx)->decorations[0].line == GAL_DECO_UNDERLINE, "decorations propagate");
        CHECK(gal_style_of(d2, by)->ndecorations == 0, "decorations stop at inline blocks");
    }
    // restyle and relayout with other media: the results replace the old
    {
        gal_doc *d3 = gal_parse(cx, &a, GAL_S("<style>@media (max-width:500px){p{width:100px}}</style><p id=p>x</p>"));
        gal_media wide = gal_screen(800, 600), narrow = gal_screen(400, 300);
        int p = 0;
        CHECK(gal_style(d3, &wide) && gal_layout(d3, &wide), "first layout");
        for (int n = 1; n < d3->nnodes; n++) if (gal_attr_get(d3, n, GAL_A_id).data) p = n;
        float w1 = d3->boxes[gal_box_of(d3, p)].w;
        CHECK(gal_style(d3, &narrow) && gal_layout(d3, &narrow), "second layout");
        float w2 = d3->boxes[gal_box_of(d3, p)].w;
        CHECK(gal_style(d3, &wide) && gal_layout(d3, &wide), "third layout");
        float w3 = d3->boxes[gal_box_of(d3, p)].w;
        CHECK(w1 == 784 && w2 == 100 && w3 == 784, "relayout follows the media");
    }
    // @font-face rules: reported in order when their conditions hold
    {
        gal_doc *d5 = gal_parse(cx, &a, GAL_S("<style>@font-face{font-family:\"A B\";src:local(Foo),url(a.woff2) format(\"woff2\"),url('b.ttf');"
            "font-weight:300 700;font-style:italic;unicode-range:U+0-7F,u+4??}"
            "@media (max-width:100px){@font-face{font-family:Never;src:url(n.woff)}}"
            "@font-face{font-family:NoSrc}@font-face{font-family:Two Words;src:url(c.woff);font-display:swap}</style><p>x"));
        gal_media m5 = gal_screen(800, 600);
        CHECK(gal_style(d5, &m5), "style with @font-face");
        gal_fontface const *f = d5->fontfaces;
        CHECK(d5->nfontfaces == 2, "two faces apply");
        if (d5->nfontfaces == 2) {
            CHECK(f[0].family.len == 3 && f[0].nsrc == 3 && f[0].src[0].local.len == 3 && f[0].src[1].format.len == 5 &&
                  f[0].src[2].url.len == 5 && f[0].weight[0] == 300 && f[0].weight[1] == 700 && f[0].style == GAL_FONTSTYLE_ITALIC &&
                  f[0].nrange == 2 && f[0].range[1] == 0x7f && f[0].range[2] == 0x400 && f[0].range[3] == 0x4ff, "first face's descriptors");
            CHECK(f[1].family.len == 9 && f[1].display == 2 && f[1].weight[0] == 400, "second face");
        }
    }
    // url() values resolve against their sheet's URL
    {
        gal_doc *d6 = gal_parse(cx, &a, GAL_S("<link rel=stylesheet href=../css/s.css><p style=\"list-style-image:url(i/l.png)\">x"));
        d6->url = GAL_S("https://ex.com/a/b/page.html?q=1");
        gal_host h0 = cx->host;
        cx->host.fetch = urlfetch;
        gal_media m6 = gal_screen(800, 600);
        CHECK(gal_style(d6, &m6), "style with relative urls");
        cx->host = h0;
        gal_cstyle const *s6 = 0;
        for (int32_t q = 0; q < 16 && !s6; q++) { gal_cstyle const *z = gal_style_of(d6, q); if (z && z->list_style_image.len) s6 = z; }
        CHECK(s6 && s6->nbackground_image == 1 && seq(s6->background_image[0].url, GAL_S("https://ex.com/a/img/x.png")), "sheet-relative background url");
        CHECK(s6 && seq(s6->list_style_image, GAL_S("https://ex.com/a/b/i/l.png")), "inline style url against the document");
        CHECK(d6->nfontfaces == 1 && seq(d6->fontfaces[0].src[0].url, GAL_S("https://cdn.ex.com/f.woff2")) &&
              seq(d6->fontfaces[0].src[1].url, GAL_S("https://ex.com/f/../f.ttf#x") ) == 0 &&
              seq(d6->fontfaces[0].src[1].url, GAL_S("https://ex.com/f.ttf#x")), "font urls: network-path and dot segments");
    }
    // out of memory at every stage: fixed arenas of growing sizes; each
    // run unwinds to the entry point and reports failure, or succeeds
    {
        static char mem[1 << 20];
        static char const page[] = "<style>p{width:calc(50% - 1em)} .g{display:grid;grid-template-areas:'a b'}"
            " .f{display:flex}</style><div class=g><p class=a>x y z</p><b class=b>w</b></div>"
            "<div class=f><span>q</span><p style='float:left'>r</p></div><table><tr><td>t</table>";
        int ok = 0, failed = 0, wrong = 0;
        for (int size = 1024; size <= (int)sizeof(mem); size += size / 8) {
            gal_arena fa = {mem, mem + size, 0, 0, 0, 0};
            gal_doc *d4 = gal_parse(cx, &fa, GAL_S(page));
            gal_media m4 = gal_screen(400, 300);
            int r = d4 && gal_style(d4, &m4) && gal_layout(d4, &m4);
            if (r) ok++; else failed++;
            if (r && d4 && gal_failed(d4)) wrong++;
            if (!r && d4 && !gal_failed(d4)) wrong++;
        }
        CHECK(ok > 0 && failed > 0 && !wrong, "out of memory unwinds and is reported");
    }
    printf("ext: %s (%d failures)\n", fails ? "FAIL" : "ok", fails);
    gal_freechain(&a);
    return fails != 0;
}
