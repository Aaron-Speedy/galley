// Unlicense (public domain): see LICENSE in the repository root
//
// A page: a document and the resources it uses, and Galley's work on it.
//
// Loading fetches the document, then builds it: parse, fetch the style
// sheets and images it names (in parallel, once), style, fetch the
// background images the styles name, lay out. Resources stay in the page,
// so a rebuild for a new viewport (a resize, a zoom) never touches the
// network: it parses, styles and lays out again from memory into a fresh
// arena, which is simple and, for real pages, a few tens of milliseconds.
#include "gb.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#define MAX_DOC   (64 << 20)
#define MAX_SHEET (8 << 20)
#define MAX_IMG   (24 << 20)
#define MAX_IMGS  400

char const *ui_about(char const *name);   // ui.c: about: pages

// ------------------------------------------------------------ resources

static gb_sheetent *sheet_find(gb_page *p, char const *url)
{
    for (int i = 0; i < p->nsheets; i++) if (!strcmp(p->sheets[i].url, url)) return &p->sheets[i];
    return 0;
}

static void sheet_add(gb_page *p, char const *url, gb_fetch *f, int ok)
{
    if (sheet_find(p, url)) return;
    if (p->nsheets == p->capsheets) {
        p->capsheets = p->capsheets ? 2 * p->capsheets : 16;
        p->sheets = realloc(p->sheets, (size_t)p->capsheets * sizeof *p->sheets);
    }
    gb_sheetent *e = &p->sheets[p->nsheets++];
    memset(e, 0, sizeof *e);
    e->url = gb_strdup(url);
    e->ok = ok;
    if (ok) { net_to_utf8(&f->body, f->charset, 0); e->data = f->body; memset(&f->body, 0, sizeof f->body); }
}

static gb_imgent *img_find(gb_page *p, char const *url)
{
    for (int i = 0; i < p->nimgs; i++) if (!strcmp(p->imgs[i].url, url)) return &p->imgs[i];
    return 0;
}

static void img_add(gb_page *p, char const *url, gb_fetch *f, int ok)
{
    if (img_find(p, url)) return;
    if (p->nimgs == p->capimgs) {
        p->capimgs = p->capimgs ? 2 * p->capimgs : 32;
        p->imgs = realloc(p->imgs, (size_t)p->capimgs * sizeof *p->imgs);
    }
    gb_imgent *e = &p->imgs[p->nimgs++];
    memset(e, 0, sizeof *e);
    e->url = gb_strdup(url);
    if (ok) image_decode(f->body.data, f->body.len, f->ctype, &e->img);
}

gb_image *page_image(gb_page *p, char const *url)
{
    char *abs = url_resolve(p->base, url);
    pthread_mutex_lock(&p->lock);
    gb_imgent *e = img_find(p, abs);
    pthread_mutex_unlock(&p->lock);
    free(abs);
    return e && e->img.ok ? &e->img : 0;
}

// Fetch the URLs not yet cached, in parallel; kind 0 sheets, 1 images.
static void fetch_all(gb_page *p, char **urls, int n, int kind)
{
    if (!n || p->offline) return;
    gb_fetch *out = gb_xalloc((ptrdiff_t)n * (ptrdiff_t)sizeof *out);
    double t0 = gb_now();
    net_get_many((char const *const *)urls, n, out, kind ? MAX_IMG : MAX_SHEET);
    p->t.fetch += (gb_now() - t0) * 1000;
    pthread_mutex_lock(&p->lock);
    for (int i = 0; i < n; i++) {
        int ok = out[i].status >= 200 && out[i].status < 300;
        if (kind) img_add(p, urls[i], &out[i], ok);
        else sheet_add(p, urls[i], &out[i], ok);
        net_free(&out[i]);
    }
    pthread_mutex_unlock(&p->lock);
    free(out);
}

typedef struct { char **v; int n, cap; } strlist;

static void sl_add(strlist *l, char *s)
{
    for (int i = 0; i < l->n; i++) if (!strcmp(l->v[i], s)) { free(s); return; }
    if (l->n == l->cap) { l->cap = l->cap ? 2 * l->cap : 32; l->v = realloc(l->v, (size_t)l->cap * sizeof *l->v); }
    l->v[l->n++] = s;
}

static void sl_free(strlist *l)
{
    for (int i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    memset(l, 0, sizeof *l);
}

static char *cstr(gal_str s) { return gb_strndup(s.data ? s.data : "", s.data ? s.len : 0); }

static int has_token(gal_str v, char const *tok)
{
    ptrdiff_t n = (ptrdiff_t)strlen(tok);
    for (ptrdiff_t i = 0; i < v.len;) {
        while (i < v.len && isspace((unsigned char)v.data[i])) i++;
        ptrdiff_t j = i;
        while (j < v.len && !isspace((unsigned char)v.data[j])) j++;
        if (j - i == n && !strncasecmp(v.data + i, tok, (size_t)n)) return 1;
        i = j;
    }
    return 0;
}

// ------------------------------------------------------------ host callbacks

static int32_t host_fetch(void *ctx, gal_str base, gal_str url, gal_arena *a, gal_str *out)
{
    gb_page *p = ctx;
    char *b = base.len ? cstr(base) : gb_strdup(p->base);
    char *u = cstr(url);
    char *abs = url_resolve(b, u);
    free(b); free(u);
    pthread_mutex_lock(&p->lock);
    gb_sheetent *e = sheet_find(p, abs);
    pthread_mutex_unlock(&p->lock);
    if (!e && !p->offline) {   // an @import found while styling
        gb_fetch f;
        double t0 = gb_now();
        int ok = net_get(abs, &f, MAX_SHEET);
        pthread_mutex_lock(&p->lock);
        p->t.fetch += (gb_now() - t0) * 1000;
        sheet_add(p, abs, &f, ok);
        e = sheet_find(p, abs);
        pthread_mutex_unlock(&p->lock);
        net_free(&f);
    }
    free(abs);
    if (!e || !e->ok) return 0;
    char *m = gal_alloc(a, e->data.len + 1, 1);
    if (!m) return 0;
    memcpy(m, e->data.data, (size_t)e->data.len);
    out->data = m;
    out->len = e->data.len;
    return 1;
}

// An @font-face that applies: its first source in a format FreeType
// reads (local() names are left to the url() that follows them).
static void host_fontface(void *ctx, gal_fontface const *ff)
{
    gb_page *p = ctx;
    for (int32_t i = 0; i < ff->nsrc; i++) {
        gal_fontsrc const *src = &ff->src[i];
        if (!src->url.len) continue;
        gal_str f = src->format;
        static char const *const ok[] = { "woff2", "woff", "truetype", "opentype", "woff2-variations",
            "woff-variations", "truetype-variations", "opentype-variations", 0 };
        int good = !f.len;
        for (int k = 0; !good && ok[k]; k++)
            good = (ptrdiff_t)strlen(ok[k]) == f.len && !strncasecmp(f.data, ok[k], (size_t)f.len);
        if (!good) continue;
        char *b = ff->base.len ? cstr(ff->base) : gb_strdup(p->base);
        if (ff->base.len) { char *t = url_resolve(p->base, b); free(b); b = t; }
        char *u = cstr(src->url);
        char *abs = url_resolve(b, u);
        free(b); free(u);
        int32_t id = font_web_add(ff, abs);
        free(abs);
        for (int k = 0; k < p->nweb; k++) if (p->web[k] == id) return;
        if (p->nweb == p->capweb) {
            p->capweb = p->capweb ? 2 * p->capweb : 16;
            p->web = realloc(p->web, (size_t)p->capweb * sizeof *p->web);
        }
        p->web[p->nweb++] = id;
        p->webhash = gb_hash(&id, sizeof id, p->webhash + 1);
        return;
    }
}

static int32_t host_font(void *ctx, gal_fontreq const *q)
{
    gb_page *p = ctx;
    return font_match_web(q, p->web, p->nweb, p->webhash, !p->offline);
}

static int32_t host_image(void *ctx, gal_str tag, gal_str url, float *w, float *h)
{
    (void)tag;
    char *u = cstr(url);
    gb_image *im = page_image(ctx, u);
    free(u);
    if (!im) return 0;
    *w = (float)im->w;
    *h = (float)im->h;
    return 1;
}

static void host_measure(void *ctx, int32_t font, float size, gal_str const *runs, int32_t n, float *w)
{
    gb_page *p = ctx;
    font_measure(&p->scale, font, size, runs, n, w);
}

static void host_diag(void *ctx, gal_diag const *d)
{
    gb_page *p = ctx;
    p->ndiags++;
    if (getenv("GB_DIAG"))
        fprintf(stderr, "diag %d: %.*s (%.*s @%td)\n", d->code, (int)d->msg.len, d->msg.data,
                (int)d->src.len, d->src.data, d->where);
}

// ------------------------------------------------------------ building

static void free_build(gb_page *p)
{
    if (p->cx || p->doc) gal_freechain(&p->arena);
    p->cx = 0;
    p->doc = 0;
    free(p->clip); p->clip = 0;
    free(p->fixed); p->fixed = 0;
    free(p->boff); p->boff = 0;
    free(p->bscroll); p->bscroll = 0;
}

static int32_t first_elem(gal_doc *d, gal_atom name)
{
    for (int32_t e = 0; e < d->nelems; e++) if (d->nodes[d->elems[e]].name == name && d->nodes[d->elems[e]].ns == GAL_NS_HTML) return d->elems[e];
    return 0;
}

static void collect_text(gal_doc *d, int32_t node, gb_buf *o)
{
    for (int32_t c = d->nodes[node].first; c; c = d->nodes[c].next) {
        if (d->nodes[c].type == GAL_TEXT) buf_put(o, d->nodes[c].text.data, d->nodes[c].text.len);
        else if (d->nodes[c].type == GAL_ELEMENT) collect_text(d, c, o);
    }
}

static int transparent(gal_color c) { return c.a <= 0; }

// The box whose clip and scroll offset apply to box b: its parent, or for
// an absolutely positioned box the nearest positioned ancestor (none for
// position: fixed).
static int32_t clip_parent(gal_doc *d, int32_t b, int isfixed)
{
    gal_box const *x = &d->boxes[b];
    int32_t q = x->parent;
    if (!(x->flags & GAL_BF_ABS)) return q;
    if (isfixed) return -1;
    while (q >= 0) {
        gal_box const *y = &d->boxes[q];
        if (y->kind != GAL_BOX_TEXT && (!(y->flags & GAL_BF_ANON) || y->pseudo) && y->style && y->style->position != GAL_POSITION_STATIC) break;
        q = y->parent;
    }
    return q;
}

void page_rescroll(gb_page *p)
{
    gal_doc *d = p->doc;
    if (!d) return;
    for (int32_t b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        gal_cstyle const *s = x->style;
        int own = x->kind != GAL_BOX_TEXT && x->kind != GAL_BOX_MARKER && (!(x->flags & GAL_BF_ANON) || x->pseudo);
        int isfixed = s && own && s->position == GAL_POSITION_FIXED;
        int32_t par = x->parent;
        p->fixed[b] = (uint8_t)(isfixed || (par >= 0 && p->fixed[par]));
        float *c = p->clip[b], *o = p->boff[b];
        c[0] = c[1] = -1e30f; c[2] = c[3] = 1e30f;
        o[0] = o[1] = 0;
        int32_t q = clip_parent(d, b, isfixed);
        if (q < 0) continue;
        gal_box const *y = &d->boxes[q];
        memcpy(c, p->clip[q], sizeof p->clip[q]);
        o[0] = p->boff[q][0];
        o[1] = p->boff[q][1];
        if (y->flags & GAL_BF_SCROLL) {
            // the container's padding box, where it is now, clips; its
            // scroll position moves what is inside
            float x0 = y->x + y->border[3] + o[0], y0 = y->y + y->border[0] + o[1];
            float x1 = y->x + y->w - y->border[1] + o[0], y1 = y->y + y->h - y->border[2] + o[1];
            if (y->style->overflow_x != GAL_OVERFLOW_VISIBLE) { if (x0 > c[0]) c[0] = x0; if (x1 < c[2]) c[2] = x1; }
            if (y->style->overflow_y != GAL_OVERFLOW_VISIBLE) { if (y0 > c[1]) c[1] = y0; if (y1 < c[3]) c[3] = y1; }
            o[0] -= p->bscroll[q][0];
            o[1] -= p->bscroll[q][1];
        }
    }
}

int32_t page_scroller(gb_page *p, int32_t node, float dx, float dy)
{
    gal_doc *d = p->doc;
    if (!d || node <= 0) return -1;
    int32_t b = -1;
    for (int32_t n = node; n > 0 && b < 0; n = d->nodes[n].parent) b = gal_box_of(d, n);
    for (; b >= 0; b = d->boxes[b].parent) {
        gal_box const *y = &d->boxes[b];
        if (!(y->flags & GAL_BF_SCROLL) || !y->style) continue;
        int ax = y->style->overflow_x == GAL_OVERFLOW_AUTO || y->style->overflow_x == GAL_OVERFLOW_SCROLL;
        int ay = y->style->overflow_y == GAL_OVERFLOW_AUTO || y->style->overflow_y == GAL_OVERFLOW_SCROLL;
        float mx, my;
        page_scroll_range(p, b, &mx, &my);
        if ((dy > 0 && ay && p->bscroll[b][1] < my - .5f) || (dy < 0 && ay && p->bscroll[b][1] > .5f) ||
            (dx > 0 && ax && p->bscroll[b][0] < mx - .5f) || (dx < 0 && ax && p->bscroll[b][0] > .5f)) return b;
        if (y->style->position == GAL_POSITION_FIXED) break;
    }
    return -1;
}

void page_scroll_range(gb_page *p, int32_t b, float *mx, float *my)
{
    gal_box const *y = &p->doc->boxes[b];
    float px1 = y->x + y->w - y->border[1], py1 = y->y + y->h - y->border[2];
    *mx = y->ox + y->ow - px1;
    *my = y->oy + y->oh - py1;
    if (*mx < 0) *mx = 0;
    if (*my < 0) *my = 0;
}

static void after_layout(gb_page *p)
{
    gal_doc *d = p->doc;
    int32_t n = d->nboxes;
    float docw = p->media.width, doch = p->media.height;
    p->clip = gb_xalloc((ptrdiff_t)(n ? n : 1) * (ptrdiff_t)sizeof *p->clip);
    p->boff = gb_xalloc((ptrdiff_t)(n ? n : 1) * (ptrdiff_t)sizeof *p->boff);
    p->bscroll = gb_xalloc((ptrdiff_t)(n ? n : 1) * (ptrdiff_t)sizeof *p->bscroll);
    p->fixed = gb_xalloc(n ? n : 1);
    p->scrolled = 0;
    page_rescroll(p);
    for (int32_t b = 0; b < n; b++) {
        gal_box const *x = &d->boxes[b];
        gal_cstyle const *s = x->style;
        float const *c = p->clip[b];
        if (!p->fixed[b] && x->kind != GAL_BOX_TEXT && s && s->visibility == GAL_VISIBILITY_VISIBLE) {
            float r = x->x + x->w, bt = x->y + x->h;
            if (r > c[2]) r = c[2];
            if (bt > c[3]) bt = c[3];
            if (r > docw && x->w > 0) docw = r;
            if (bt > doch && x->h > 0) doch = bt;
        }
    }
    for (int32_t r = 0; r < d->nruns; r++) {
        gal_run const *u = &d->runs[r];
        if (u->box >= 0 && !p->fixed[u->box] && u->y + u->h > doch && u->y + u->h < p->clip[u->box][3]) doch = u->y + u->h;
    }
    p->docw = docw;
    p->doch = doch;
    // the canvas takes the root's background, or the body's
    p->canvas = (gal_color){1, 1, 1, 1};
    p->canvasbox = -1;
    int32_t html = first_elem(d, GAL_A_html), body = first_elem(d, GAL_A_body);
    gal_cstyle const *hs = html ? gal_style_of(d, html) : 0;
    gal_cstyle const *bs = body ? gal_style_of(d, body) : 0;
    if (hs && (!transparent(hs->background_color) || hs->background_image[0].kind != GAL_IMAGE_NONE)) {
        if (!transparent(hs->background_color)) p->canvas = hs->background_color;
        p->canvasbox = gal_box_of(d, html);
    } else if (bs && (!transparent(bs->background_color) || bs->background_image[0].kind != GAL_IMAGE_NONE)) {
        if (!transparent(bs->background_color)) p->canvas = bs->background_color;
        p->canvasbox = gal_box_of(d, body);
    }
    if (p->canvas.a < 1) {   // blend over white
        float a = p->canvas.a;
        p->canvas = (gal_color){p->canvas.r * a + (1 - a), p->canvas.g * a + (1 - a), p->canvas.b * a + (1 - a), 1};
    }
}

void page_build(gb_page *p, float w, float h, float scale, int dark)
{
    free_build(p);
    p->scale = scale;
    p->arena = gal_newarena(1 << 20);
    gal_host host = {0};
    host.ctx = p;
    host.font = host_font;
    host.fontface = host_fontface;
    host.metrics = font_metrics;
    host.measure = host_measure;
    host.image = host_image;
    host.fetch = host_fetch;
    host.diag = host_diag;
    p->ndiags = 0;
    p->cx = gal_new(&p->arena, &host);
    if (!p->cx) { snprintf(p->err, sizeof p->err, "out of memory"); return; }
    gal_hostthreads(p->cx, 0);
    double t0 = gb_now();
    gal_str src = {p->src.data ? p->src.data : "", p->src.len};
    p->doc = gal_parse(p->cx, &p->arena, src);
    double t1 = gb_now();
    p->t.parse = (t1 - t0) * 1000;
    if (!p->doc) { snprintf(p->err, sizeof p->err, "out of memory parsing"); return; }
    gal_doc *d = p->doc;
    d->url = (gal_str){p->url, (ptrdiff_t)strlen(p->url)};
    // <base href> and <title>
    int32_t base = first_elem(d, GAL_A_base);
    gal_str bh = base ? gal_attr_get(d, base, GAL_A_href) : (gal_str){0, 0};
    free(p->base);
    if (bh.data) { char *t = cstr(bh); p->base = url_resolve(p->url, t); free(t); }
    else p->base = gb_strdup(p->url);
    d->url = (gal_str){p->base, (ptrdiff_t)strlen(p->base)};   // linked resources resolve against <base href>
    if (!p->title) {
        int32_t t = first_elem(d, GAL_A_title);
        gb_buf tb = {0};
        if (t) collect_text(d, t, &tb);
        buf_put(&tb, "", 0);
        // collapse white space
        char *o = tb.data; int sp = 1;
        for (char *c = tb.data; *c; c++) {
            if (isspace((unsigned char)*c)) { if (!sp) *o++ = ' '; sp = 1; }
            else { *o++ = *c; sp = 0; }
        }
        if (o > tb.data && o[-1] == ' ') o--;
        *o = 0;
        p->title = tb.data;
    }
    p->media = gal_screen(w, h);   // image sources choose by it
    p->media.dpr = scale;
    p->media.dark = dark;
    // sheets and images named in the document, fetched in parallel once
    if (!p->offline) {
        strlist sheets = {0}, imgs = {0};
        for (int32_t e = 0; e < d->nelems; e++) {
            int32_t node = d->elems[e];
            gal_node const *n = &d->nodes[node];
            if (n->ns != GAL_NS_HTML) continue;
            if (n->name == GAL_A_link) {
                gal_str rel = gal_attr_get(d, node, GAL_A_rel), href = gal_attr_get(d, node, GAL_A_href);
                if (rel.data && href.data && has_token(rel, "stylesheet") && !has_token(rel, "alternate")) {
                    char *t = cstr(href);
                    char *abs = url_resolve(p->base, t);
                    free(t);
                    if (!sheet_find(p, abs)) sl_add(&sheets, abs); else free(abs);
                }
            } else if ((n->name == GAL_A_img || n->name == GAL_A_input || n->name == GAL_A_video) && imgs.n < MAX_IMGS) {
                gal_str s = {0, 0};
                float density = 1;
                if (!gal_image_source(d, node, &p->media, &s, &density)) s = (gal_str){0, 0};
                if (s.data && s.len) {
                    char *t = cstr(s);
                    char *abs = url_resolve(p->base, t);
                    free(t);
                    if (!img_find(p, abs)) sl_add(&imgs, abs); else free(abs);
                }
            }
        }
        // sheets and images together: one batch for both kinds
        fetch_all(p, sheets.v, sheets.n, 0);
        fetch_all(p, imgs.v, imgs.n, 1);
        sl_free(&sheets);
        sl_free(&imgs);
    }
    t1 = gb_now();
    p->media = gal_screen(w, h);
    p->media.dpr = scale;
    p->media.dark = dark;
    gal_style(d, &p->media);
    double t2 = gb_now();
    p->t.style = (t2 - t1) * 1000;
    if (!p->offline) {   // background and list images named by styles
        strlist imgs = {0};
        for (int32_t e = 0; e < d->nelems && imgs.n < MAX_IMGS; e++) {
            gal_cstyle const *s = &d->styles[e];
            if (s->display == GAL_DISPLAY_NONE) continue;
            for (int32_t k = 0; k < s->nbackground_image; k++)
                if (s->background_image[k].kind == GAL_IMAGE_URL && s->background_image[k].url.len) {
                    char *t = cstr(s->background_image[k].url);
                    char *abs = url_resolve(p->base, t);
                    free(t);
                    if (!img_find(p, abs)) sl_add(&imgs, abs); else free(abs);
                }
            for (int32_t k = 0; k < s->nmask_image; k++)
                if (s->mask_image[k].kind == GAL_IMAGE_URL && s->mask_image[k].url.len) {
                    char *t = cstr(s->mask_image[k].url);
                    char *abs = url_resolve(p->base, t);
                    free(t);
                    if (!img_find(p, abs)) sl_add(&imgs, abs); else free(abs);
                }
            if (s->list_style_image.len) {
                char *t = cstr(s->list_style_image);
                char *abs = url_resolve(p->base, t);
                free(t);
                if (!img_find(p, abs)) sl_add(&imgs, abs); else free(abs);
            }
        }
        fetch_all(p, imgs.v, imgs.n, 1);
        sl_free(&imgs);
    }
    t2 = gb_now();
    gal_layout(d, &p->media);
    double t3 = gb_now();
    p->t.layout = (t3 - t2) * 1000;
    if (gal_failed(d)) snprintf(p->err, sizeof p->err, "Galley ran out of memory; the page is partial");
    after_layout(p);
    p->offline = 1;
}

// ------------------------------------------------------------ pages

static gb_page *page_new(char const *url)
{
    gb_page *p = gb_xalloc((ptrdiff_t)sizeof *p);
    pthread_mutex_init(&p->lock, 0);
    p->url = gb_strdup(url);
    p->base = gb_strdup(url);
    return p;
}

gb_page *page_from_html(char const *url, char const *html, float w, float h, float scale, int dark)
{
    gb_page *p = page_new(url);
    buf_puts(&p->src, html);
    p->status = 200;
    page_build(p, w, h, scale, dark);
    return p;
}

static void error_html(gb_buf *o, char const *url, char const *err)
{
    buf_puts(o, "<!doctype html><meta charset=utf-8><title>Cannot load page</title>"
                "<style>body{font:16px/1.5 sans-serif;margin:4em auto;max-width:40em;color:#333}"
                "h1{font-size:1.6em;font-weight:600}code{background:#f2f2f2;padding:2px 4px;border-radius:3px}</style>"
                "<h1>This page could not be loaded</h1><p><code>");
    buf_html(o, url, (ptrdiff_t)strlen(url));
    buf_puts(o, "</code></p><p>");
    buf_html(o, err, (ptrdiff_t)strlen(err));
    buf_puts(o, "</p>");
}

gb_page *page_load(char const *url, float w, float h, float scale, int dark)
{
    char sch[16];
    url_scheme(url, sch, sizeof sch);
    if (!strcmp(sch, "about")) {
        char const *html = ui_about(url + 6);
        if (html) return page_from_html(url, html, w, h, scale, dark);
    }
    int vsrc = !strcmp(sch, "view-source");
    char const *target = vsrc ? url + 12 : url;
    gb_page *p = page_new(url);
    gb_fetch f;
    double t0 = gb_now();
    int ok = net_get(target, &f, MAX_DOC);
    p->t.fetch = (gb_now() - t0) * 1000;
    p->status = f.status;
    if (f.url && !vsrc) {   // keep the fragment across redirects
        char const *frag = url_fragment(url);
        gb_buf u = {0};
        buf_put(&u, f.url, url_fragment(f.url) - f.url);
        buf_puts(&u, frag);
        free(p->url);
        p->url = u.data;
    }
    char const *ct = f.ctype ? f.ctype : "text/html";
    int html = !strcmp(ct, "text/html") || !strcmp(ct, "application/xhtml+xml") || !strncmp(ct, "application/octet", 17);
    if (!ok && f.body.len == 0) {
        snprintf(p->err, sizeof p->err, "%s", f.err[0] ? f.err : "failed");
        error_html(&p->src, target, p->err);
    } else if (vsrc) {
        net_to_utf8(&f.body, f.charset, html);
        buf_puts(&p->src, "<!doctype html><meta charset=utf-8><title>");
        buf_html(&p->src, url, (ptrdiff_t)strlen(url));
        buf_puts(&p->src, "</title><style>body{margin:0}pre{font:13px/1.45 monospace;margin:8px;white-space:pre-wrap;"
                          "overflow-wrap:anywhere}.n{color:#999;display:inline-block;width:4em;text-align:right;"
                          "margin-right:1em}</style><pre>");
        int line = 1;
        char const *s = f.body.data ? f.body.data : "";
        ptrdiff_t n = f.body.len, i = 0;
        while (i < n || line == 1) {
            ptrdiff_t j = i;
            while (j < n && s[j] != '\n') j++;
            buf_printf(&p->src, "<span class=n>%d</span>", line++);
            buf_html(&p->src, s + i, j - i);
            buf_puts(&p->src, "\n");
            i = j + 1;
            if (j >= n) break;
        }
        buf_puts(&p->src, "</pre>");
    } else if (!strncmp(ct, "image/", 6)) {
        // an image: a document showing it, with the image cached under its URL
        img_add(p, p->url, &f, 1);
        buf_puts(&p->src, "<!doctype html><meta charset=utf-8><style>body{margin:0;background:#0e0e0e;min-height:100vh;"
                          "display:flex;align-items:center;justify-content:center}img{max-width:100%}</style><img src=\"");
        buf_html(&p->src, p->url, (ptrdiff_t)strlen(p->url));
        buf_puts(&p->src, "\">");
        p->title = gb_strdup(p->url);
    } else if (!html) {
        net_to_utf8(&f.body, f.charset, 0);
        buf_puts(&p->src, "<!doctype html><meta charset=utf-8><style>pre{font:13px/1.45 monospace;white-space:pre-wrap;"
                          "overflow-wrap:anywhere;margin:8px}</style><pre>");
        buf_html(&p->src, f.body.data ? f.body.data : "", f.body.len);
        buf_puts(&p->src, "</pre>");
    } else {
        net_to_utf8(&f.body, f.charset, 1);
        p->src = f.body;
        memset(&f.body, 0, sizeof f.body);
        if (!ok) snprintf(p->err, sizeof p->err, "%s", f.err);
    }
    net_free(&f);
    page_build(p, w, h, scale, dark);
    return p;
}

// ------------------------------------------------------------ inline SVG

static void xml_esc(gb_buf *o, gal_str v, int attr)
{
    for (ptrdiff_t i = 0; i < v.len; i++) {
        char ch = v.data[i];
        if (ch == '&') buf_put(o, "&amp;", 5);
        else if (ch == '<') buf_put(o, "&lt;", 4);
        else if (ch == '>') buf_put(o, "&gt;", 4);
        else if (attr && ch == '"') buf_put(o, "&quot;", 6);
        else buf_put(o, &ch, 1);
    }
}

static int32_t elem_by_id(gal_doc *d, gal_str id)
{
    for (int32_t e = 0; e < d->nelems; e++) {
        gal_str v = gal_attr_get(d, d->elems[e], GAL_A_id);
        if (v.data && v.len == id.len && !memcmp(v.data, id.data, (size_t)id.len)) return d->elems[e];
    }
    return 0;
}

static void svg_out(gal_doc *d, int32_t node, gb_buf *o, gal_str cur, int depth, float w, float h, int inuse);

static void svg_children(gal_doc *d, int32_t node, gb_buf *o, gal_str cur, int depth, int inuse)
{
    for (int32_t c = d->nodes[node].first; c; c = d->nodes[c].next) {
        if (d->nodes[c].type == GAL_TEXT) xml_esc(o, d->nodes[c].text, 0);
        else if (d->nodes[c].type == GAL_ELEMENT) svg_out(d, c, o, cur, depth + 1, -1, -1, inuse);
    }
}

static int name_is(gal_str n, char const *z) { return n.len == (ptrdiff_t)strlen(z) && !memcmp(n.data, z, (size_t)n.len); }

// the painting properties Galley computes, which replace the attributes
static int svg_paint_attr(gal_str an)
{
    static char const *const k[] = { "fill", "stroke", "fill-opacity", "stroke-opacity", "stroke-width",
        "fill-rule", "stroke-linecap", "stroke-linejoin", "stroke-dasharray", "stroke-dashoffset",
        "stroke-miterlimit", "style", "class", 0 };
    for (int i = 0; k[i]; i++) if (name_is(an, k[i])) return 1;
    return 0;
}

static void svg_paint_out(gb_buf *o, char const *prop, gal_paint const *p, float op, gal_color const *cc, gal_str cur)
{
    char tmp[160];
    if (cc && p->kind == GAL_PAINT_COLOR && !memcmp(&p->color, cc, sizeof *cc)) {
        // currentColor where the content is defined: the <use>'s color instead
        snprintf(tmp, sizeof tmp, " %s=\"", prop); buf_puts(o, tmp);
        xml_esc(o, cur, 1);
        snprintf(tmp, sizeof tmp, "\" %s-opacity=\"%g\"", prop, (double)op); buf_puts(o, tmp);
        return;
    }
    int kind = p->kind == GAL_PAINT_URL ? (p->url.len ? GAL_PAINT_URL : p->fallback) : p->kind;
    if (kind == GAL_PAINT_NONE) { snprintf(tmp, sizeof tmp, " %s=\"none\"", prop); buf_put(o, tmp, (ptrdiff_t)strlen(tmp)); return; }
    if (kind == GAL_PAINT_URL) {
        // nanosvg resolves local references only: url(#id)
        char const *h = memchr(p->url.data, '#', (size_t)p->url.len);
        if (h) {
            snprintf(tmp, sizeof tmp, " %s=\"url(", prop); buf_put(o, tmp, (ptrdiff_t)strlen(tmp));
            xml_esc(o, (gal_str){h, p->url.data + p->url.len - h}, 1);
            buf_put(o, ")\"", 2);
            return;
        }
    }
    gal_color c = p->color;
    float r = c.r < 0 ? 0 : c.r > 1 ? 1 : c.r, g = c.g < 0 ? 0 : c.g > 1 ? 1 : c.g, b = c.b < 0 ? 0 : c.b > 1 ? 1 : c.b;
    snprintf(tmp, sizeof tmp, " %s=\"rgb(%d,%d,%d)\" %s-opacity=\"%g\"", prop, (int)(r * 255 + .5f), (int)(g * 255 + .5f),
             (int)(b * 255 + .5f), prop, (double)(op * (kind == GAL_PAINT_COLOR ? c.a : 1)));
    buf_put(o, tmp, (ptrdiff_t)strlen(tmp));
}

static int paint_eq(gal_paint const *a, gal_paint const *b)
{
    return a->kind == b->kind && !memcmp(&a->color, &b->color, sizeof a->color) && a->url.len == b->url.len &&
           (!a->url.len || !memcmp(a->url.data, b->url.data, (size_t)a->url.len));
}

// the computed painting properties as attributes. diff: only those that
// differ from the parent's (content cloned by <use>, which inherits from
// the <use> rather than from where it is defined)
static void svg_style_out_(gal_doc *d, int32_t node, gb_buf *o, int diff, gal_str cur)
{
    gal_cstyle const *s = gal_style_of(d, node);
    if (!s) return;
    gal_cstyle const *ps = diff == 1 && d->nodes[node].parent ? gal_style_of(d, d->nodes[node].parent) : 0;
    if (diff) {
        if (!ps || !paint_eq(&s->fill, &ps->fill) || s->fill_opacity != ps->fill_opacity) svg_paint_out(o, "fill", &s->fill, s->fill_opacity, &s->color, cur);
        if (!ps || !paint_eq(&s->stroke, &ps->stroke) || s->stroke_opacity != ps->stroke_opacity) svg_paint_out(o, "stroke", &s->stroke, s->stroke_opacity, &s->color, cur);
        return;
    }
    svg_paint_out(o, "fill", &s->fill, s->fill_opacity, 0, cur);
    svg_paint_out(o, "stroke", &s->stroke, s->stroke_opacity, 0, cur);
    char tmp[200];
    snprintf(tmp, sizeof tmp, " stroke-width=\"%g\" stroke-miterlimit=\"%g\" fill-rule=\"%s\" stroke-linecap=\"%s\" stroke-linejoin=\"%s\"",
             (double)gal_len_resolve(&s->stroke_width, 0, 1), (double)s->stroke_miterlimit,
             s->fill_rule == GAL_FILLRULE_EVENODD ? "evenodd" : "nonzero",
             s->stroke_linecap == GAL_LINECAP_ROUND ? "round" : s->stroke_linecap == GAL_LINECAP_SQUARE ? "square" : "butt",
             s->stroke_linejoin == GAL_LINEJOIN_ROUND ? "round" : s->stroke_linejoin == GAL_LINEJOIN_BEVEL ? "bevel" : "miter");
    buf_put(o, tmp, (ptrdiff_t)strlen(tmp));
    if (s->nstroke_dasharray) {
        buf_puts(o, " stroke-dasharray=\"");
        for (int i = 0; i < s->nstroke_dasharray && i < 32; i++) {
            snprintf(tmp, sizeof tmp, "%s%g", i ? " " : "", (double)gal_len_resolve(&s->stroke_dasharray[i], 0, 0));
            buf_puts(o, tmp);
        }
        snprintf(tmp, sizeof tmp, "\" stroke-dashoffset=\"%g\"", (double)gal_len_resolve(&s->stroke_dashoffset, 0, 0));
        buf_puts(o, tmp);
    }
}

static void svg_style_out(gal_doc *d, int32_t node, gb_buf *o) { svg_style_out_(d, node, o, 0, (gal_str){0, 0}); }

// An element and its subtree as XML for nanosvg. currentColor becomes the
// element's color; <use> of a local id is expanded in place (sprites).
static void svg_out(gal_doc *d, int32_t node, gb_buf *o, gal_str cur, int depth, float w, float h, int inuse)
{
    gal_node const *n = &d->nodes[node];
    if (depth > 64 || o->len > (8 << 20)) return;
    gal_cstyle const *cs = inuse ? 0 : gal_style_of(d, node);
    if (cs && cs->display == GAL_DISPLAY_NONE) return;
    gal_str name = gal_atom_name(d, n->name);
    static char const *const skip[] = { "style", "script", "foreignObject", "title", "desc", "metadata", 0 };
    for (int k = 0; skip[k]; k++) if ((ptrdiff_t)strlen(skip[k]) == name.len && !memcmp(name.data, skip[k], (size_t)name.len)) return;
    if (name.len == 3 && !memcmp(name.data, "use", 3)) {
        gal_str ref = {0, 0};
        for (int32_t a = 0; a < n->nattr; a++) {
            gal_attr const *at = &d->attrs[n->attr + a];
            gal_str an = gal_atom_name(d, at->name);
            if (an.len == 4 && !memcmp(an.data, "href", 4)) ref = at->value;
        }
        if (!ref.data || ref.len < 2 || ref.data[0] != '#') return;
        int32_t t = elem_by_id(d, (gal_str){ref.data + 1, ref.len - 1});
        if (!t) return;
        float x = 0, y = 0;
        gal_str xv = gal_attr_get(d, node, GAL_A_x), yv = gal_attr_get(d, node, GAL_A_y);
        if (xv.data) { char *t = cstr(xv); x = strtof(t, 0); free(t); }
        if (yv.data) { char *t = cstr(yv); y = strtof(t, 0); free(t); }
        char tmp[96];
        snprintf(tmp, sizeof tmp, "<g transform=\"translate(%g %g)\"", x, y);
        buf_put(o, tmp, (ptrdiff_t)strlen(tmp));
        if (cs) svg_style_out(d, node, o);   // the symbol's content inherits the <use>'s
        else for (int32_t a = 0; a < n->nattr; a++) {   // presentation attributes carry over
            gal_attr const *at = &d->attrs[n->attr + a];
            gal_str an = gal_atom_name(d, at->name);
            if ((an.len == 4 && !memcmp(an.data, "fill", 4)) || (an.len == 6 && !memcmp(an.data, "stroke", 6)) ||
                (an.len == 5 && !memcmp(an.data, "class", 5))) {
                buf_put(o, " ", 1); buf_put(o, an.data, an.len); buf_put(o, "=\"", 2);
                xml_esc(o, at->value, 1); buf_put(o, "\"", 1);
            }
        }
        buf_put(o, ">", 1);
        gal_str tn = gal_atom_name(d, d->nodes[t].name);
        if (name_is(tn, "symbol") || name_is(tn, "svg")) {
            buf_puts(o, "<g");
            svg_style_out_(d, t, o, 2, cur);
            buf_puts(o, ">");
            svg_children(d, t, o, cur, depth, 1);
            buf_puts(o, "</g>");
        }
        else svg_out(d, t, o, cur, depth + 1, -1, -1, 1);
        buf_put(o, "</g>", 4);
        return;
    }
    buf_put(o, "<", 1); buf_put(o, name.data, name.len);
    for (int32_t a = 0; a < n->nattr; a++) {
        gal_attr const *at = &d->attrs[n->attr + a];
        gal_str an = gal_atom_name(d, at->name);
        if (w >= 0 && ((an.len == 5 && !memcmp(an.data, "width", 5)) || (an.len == 6 && !memcmp(an.data, "height", 6)))) continue;
        if ((cs || inuse) && svg_paint_attr(an)) continue;   // computed values are written below
        buf_put(o, " ", 1);
        if (at->ns == GAL_NS_XLINK) buf_put(o, "xlink:", 6);
        buf_put(o, an.data, an.len);
        buf_put(o, "=\"", 2);
        gal_str v = at->value;
        if (v.len == 12 && !strncasecmp(v.data, "currentcolor", 12)) xml_esc(o, cur, 1);
        else xml_esc(o, v, 1);
        buf_put(o, "\"", 1);
    }
    if (w >= 0) {
        char tmp[80];
        snprintf(tmp, sizeof tmp, " width=\"%g\" height=\"%g\"", w, h);
        buf_put(o, tmp, (ptrdiff_t)strlen(tmp));
    }
    if (cs) svg_style_out(d, node, o);
    else if (inuse) svg_style_out_(d, node, o, 1, cur);
    buf_put(o, ">", 1);
    svg_children(d, node, o, cur, depth, inuse);
    buf_put(o, "</", 2); buf_put(o, name.data, name.len); buf_put(o, ">", 1);
}

gb_image *page_inline_svg(gb_page *p, int32_t node, float w, float h)
{
    char key[64];
    snprintf(key, sizeof key, "inline-svg:%d", node);
    pthread_mutex_lock(&p->lock);
    gb_imgent *e = img_find(p, key);
    pthread_mutex_unlock(&p->lock);
    if (e) return e->img.svg || e->img.px ? &e->img : 0;
    gal_doc *d = p->doc;
    gal_cstyle const *s = gal_style_of(d, node);
    char col[32] = "black";
    if (s) snprintf(col, sizeof col, "#%02x%02x%02x", (int)(s->color.r * 255 + .5f), (int)(s->color.g * 255 + .5f), (int)(s->color.b * 255 + .5f));
    gb_buf o = {0};
    svg_out(d, node, &o, (gal_str){col, (ptrdiff_t)strlen(col)}, 0, w, h, 0);
    gb_fetch f;
    memset(&f, 0, sizeof f);
    f.body = o;
    pthread_mutex_lock(&p->lock);
    img_add(p, key, &f, o.len > 0);
    e = img_find(p, key);
    pthread_mutex_unlock(&p->lock);
    buf_free(&o);
    return e && (e->img.svg || e->img.px) ? &e->img : 0;
}

void page_free(gb_page *p)
{
    if (!p) return;
    free_build(p);
    for (int i = 0; i < p->nsheets; i++) { free(p->sheets[i].url); buf_free(&p->sheets[i].data); }
    for (int i = 0; i < p->nimgs; i++) { free(p->imgs[i].url); image_free(&p->imgs[i].img); }
    free(p->sheets); free(p->imgs);
    free(p->web); free(p->url); free(p->base); free(p->title); free(p->srctext);
    buf_free(&p->src);
    pthread_mutex_destroy(&p->lock);
    free(p);
}

// ------------------------------------------------------------ queries

int32_t page_link(gb_page *p, int32_t node, char **href)
{
    gal_doc *d = p->doc;
    if (!d) return 0;
    for (int32_t n = node; n > 0; n = d->nodes[n].parent) {
        gal_node const *x = &d->nodes[n];
        if (x->type != GAL_ELEMENT || (x->name != GAL_A_a && x->name != GAL_A_area)) continue;
        gal_str h = gal_attr_get(d, n, GAL_A_href);
        if (!h.data) continue;
        if (href) { char *t = cstr(h); *href = url_resolve(p->base, t); free(t); }
        return n;
    }
    return 0;
}

int32_t page_anchor(gb_page *p, char const *frag)
{
    gal_doc *d = p->doc;
    if (!d || !frag || !*frag) return 0;
    gb_buf f = {0};
    for (char const *c = frag; *c; c++) {
        if (*c == '%' && isxdigit((unsigned char)c[1]) && isxdigit((unsigned char)c[2])) {
            char h[3] = {c[1], c[2], 0};
            char v = (char)strtol(h, 0, 16);
            buf_put(&f, &v, 1);
            c += 2;
        } else buf_put(&f, c, 1);
    }
    int32_t found = 0;
    gal_atom aname = GAL_A_name;
    for (int32_t e = 0; e < d->nelems && !found; e++) {
        int32_t n = d->elems[e];
        gal_str v = gal_attr_get(d, n, GAL_A_id);
        if (v.data && v.len == f.len && !memcmp(v.data, f.data, (size_t)f.len)) found = n;
    }
    for (int32_t e = 0; e < d->nelems && !found; e++) {
        int32_t n = d->elems[e];
        if (d->nodes[n].name != GAL_A_a) continue;
        gal_str v = gal_attr_get(d, n, aname);
        if (v.data && v.len == f.len && !memcmp(v.data, f.data, (size_t)f.len)) found = n;
    }
    buf_free(&f);
    return found;
}

// Hit testing when boxes inside scroll containers have moved, which
// gal_hit does not know: the last box in tree order (the deepest, and
// mostly the topmost) whose moved rectangle holds the point, inside its
// clip; text by its runs, inline boxes by their fragments.
static int32_t hit_scrolled(gb_page *p, float vx, float vy, float sx, float sy)
{
    gal_doc *d = p->doc;
    int32_t best = 0;
    for (int32_t b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        float X = vx + (p->fixed[b] ? 0 : sx) - p->boff[b][0], Y = vy + (p->fixed[b] ? 0 : sy) - p->boff[b][1];
        float const *c = p->clip[b];
        float px = X + p->boff[b][0], py = Y + p->boff[b][1];   // the point in clip coordinates
        if (px < c[0] || px >= c[2] || py < c[1] || py >= c[3]) continue;
        if (x->style && x->style->visibility != GAL_VISIBILITY_VISIBLE) continue;
        int in = 0;
        if (x->kind == GAL_BOX_TEXT || x->kind == GAL_BOX_MARKER) {
            for (int32_t r = 0; r < x->nruns && !in; r++) {
                gal_run const *u = &d->runs[x->run + r];
                in = X >= u->x && X < u->x + u->w && Y >= u->y && Y < u->y + u->h;
            }
        } else if (x->kind == GAL_BOX_INLINE || x->nfrags > 0) {
            for (int32_t k = 0; k < x->nfrags && !in; k++) {
                gal_frag const *f = &d->frags[x->frag + k];
                in = X >= f->x && X < f->x + f->w && Y >= f->y && Y < f->y + f->h;
            }
        } else in = X >= x->x && X < x->x + x->w && Y >= x->y && Y < x->y + x->h;
        if (in) best = x->node;
    }
    return best;
}

int32_t page_hit(gb_page *p, float vx, float vy, float sx, float sy)
{
    gal_doc *d = p->doc;
    if (!d) return 0;
    if (p->scrolled) return hit_scrolled(p, vx, vy, sx, sy);
    // fixed boxes are at their scroll-0 place: try the viewport point first
    int32_t n = gal_hit(d, vx, vy);
    if (n) {
        int32_t b = gal_box_of(d, n);
        if (b >= 0 && p->fixed[b]) return n;
    }
    return gal_hit(d, vx + sx, vy + sy);
}
