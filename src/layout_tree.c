// ----------------------------------------------------------------------
// Layout: the box tree
// ----------------------------------------------------------------------

// Pieces of text: words, spaces and forced breaks, with their widths.
enum { GAL_PK_WORD, GAL_PK_SPACE, GAL_PK_TAB, GAL_PK_BREAK };
typedef struct {
    i32 off, len;        // in the box's processed text
    i32 soff, slen;      // in the node's source text
    f32 w;
    u8  kind;            // GAL_PK_
    u8  brk;             // a line may break before this piece (GAL_BRK_)
    u8  hang;            // a collapsible space: hangs (vanishes) at line end
    u8  pad;
} gal_piece;

// Inline formatting context items, in order.
enum { GAL_II_TEXT, GAL_II_OPEN, GAL_II_CLOSE, GAL_II_ATOMIC, GAL_II_BR,
       GAL_II_FLOAT, GAL_II_ABS, GAL_II_BLOCK };
typedef struct { u8 kind; i32 box; } gal_iitem;

// A collapsing margin: the largest positive and the most negative.
typedef struct { f32 pos, neg; } gal_strut;

// A cached layout result (see gal_lbox_).
typedef struct {
    u8  valid;
    f32 w, h, cbw, cbh;
    f32 outh, baseline, lastbase;
    gal_strut bstrut;
    i32 line0;
} gal_lcache;

// Layout scratch per box.
typedef struct {
    f32 minc, maxc;          // intrinsic border-box inline sizes
    f32 cminc, cmaxc;        // min- and max-content of the content alone (ignoring width)
    f32 ctlbase;             // form controls with text: baseline from the content box top
                             // (-2: at the border box bottom, checkboxes; -1: none)
    u8  hasintr;
    u8  ifc;                 // a block container with inline content
    u8  replaced;
    u8  smallcaps;           // text: lowercase drawn as synthesized small capitals
    i32 toff;                // text: where its source starts in its node's text
    i32 it, nit;             // ifc: items in L->it
    i32 pc, npc;             // text: pieces in L->pc
    gal_str text;            // text: processed text; generated: source text
    i32 relto;               // the box its x, y are relative to
    f32 sx, sy;              // abs: static position, relative to the parent box
    f32 iw, ih, ir;          // replaced: intrinsic width, height, ratio (0: none)
    u8  hasiw, hasih, loaded;   // loaded: the size is the image's, not attributes'
    f32 lastbase;            // block containers: the last line's baseline (-1 none)
    u8  wset;                // the caller set the border-box width
    u8  hset;                // ... and the height (flex and grid stretch)
    u8  empty;               // block: no content, margins collapse through
    u8  emptydone;
    i32 srel;                // abs: the box the static position is relative to
    gal_strut bstrut;        // in-flow blocks: margins collapsing at the bottom
    i32 run0, run1, frag0, frag1;   // inline content: runs and fragments of its last layout
    i32 line0;               // the first line made while laying it out (-1 none)
    gal_lcache lc[2];        // measure (height auto) and final (height given)
    f32 *gx, *gy; i32 ngx, ngy;   // grid containers: line positions (content box)
    i32 groff, gcoff, gner, gnec;
} gal_lb;

typedef struct gal_flt gal_flt;   // floats (layout_block.c)
typedef struct { b32 valid; i32 font; f32 size; gal_metrics m; } gal_mcache;

struct gal_lctx {
    gal_t *t;
    gal_doc *d;
    gal_ctx *cx;
    gal_media const *m;
    gal_box *B; i32 nb, cbx;
    gal_lb *X;  i32 cxx;
    gal_piece *pc; i32 npc, cpc;
    gal_iitem *it; i32 nit, cit;
    gal_line *ln; i32 nln, cln;
    gal_frag *fr; i32 nfr, cfr;
    gal_run *rn; i32 nrn, crn;
    gal_colrule *cr; i32 ncr, ccr;   // column rules
    i32 *abs; i32 nabs, cabs;   // out-of-flow boxes waiting for their containing block
    gal_arena scratch;          // temporaries with stack-like lifetimes (gal_scratch_)
    gal_mcache mcache[64];      // font metrics by (font, size)
    b32 hasscratch;
    f32 icbw, icbh;
};
typedef struct gal_lctx gal_L;

static gal_box *gal_bnew_(gal_L *L, i32 node, i32 kind, gal_cstyle const *s, i32 parent)
{
    if (L->nb >= GAL_MAX_NODES) gal_oom_(L->t);
    i32 b = L->nb;
    gal_box *x = PUSH(L->t, L->B, L->nb, L->cbx);
    GROW(L->t, L->X, L->cxx, L->nb);
    gal_zero_(&L->X[b], (iz)sizeof(gal_lb));
    L->X[b].ctlbase = -1;
    x->node = node;
    x->kind = (u8)kind;
    x->style = s;
    x->parent = parent;
    x->first = x->last = x->next = x->prev = -1;
    x->baseline = -1;
    L->X[b].relto = parent;
    if (parent >= 0) {
        gal_box *p = &L->B[parent];
        x->prev = p->last;
        if (p->last >= 0) L->B[p->last].next = b; else p->first = b;
        p->last = b;
    }
    return x;
}

// Unlink box b from its parent and append it to np.
static void gal_bmove_(gal_L *L, i32 b, i32 np)
{
    gal_box *x = &L->B[b];
    if (x->parent >= 0) {
        gal_box *p = &L->B[x->parent];
        if (x->prev >= 0) L->B[x->prev].next = x->next; else p->first = x->next;
        if (x->next >= 0) L->B[x->next].prev = x->prev; else p->last = x->prev;
    }
    x->parent = np;
    x->next = -1;
    x->prev = L->B[np].last;
    if (x->prev >= 0) L->B[x->prev].next = b; else L->B[np].first = b;
    L->B[np].last = b;
    L->X[b].relto = np;
}

// Insert box b (unlinked) before ref under parent.
static void gal_binsert_(gal_L *L, i32 parent, i32 b, i32 ref)
{
    gal_box *x = &L->B[b], *p = &L->B[parent];
    x->parent = parent;
    L->X[b].relto = parent;
    if (ref < 0) {
        x->prev = p->last; x->next = -1;
        if (p->last >= 0) L->B[p->last].next = b; else p->first = b;
        p->last = b;
        return;
    }
    x->next = ref;
    x->prev = L->B[ref].prev;
    if (x->prev >= 0) L->B[x->prev].next = b; else p->first = b;
    L->B[ref].prev = b;
}

static b32 gal_isblocklevel_(gal_box const *b) { return !(b->flags & GAL_BF_INLINE); }
static b32 gal_isoof_(gal_box const *b) { return (b->flags & (GAL_BF_FLOAT | GAL_BF_ABS)) != 0; }

// The element is replaced: its content is outside CSS (images, form
// controls, embedded documents).
// A positive integer attribute (HTML's rules, roughly), or the default.
static i32 gal_posattr_(gal_doc *d, i32 node, i32 name, i32 def)
{
    gal_str v = gal_trim_(gal_attr_get(d, node, name));
    i32 k = 0;
    iz i = 0;
    for (; i < v.len && gal_isdigit_((u8)v.data[i]) && k < 100000; i++) k = k * 10 + (v.data[i] - '0');
    return i && k > 0 ? k : def;
}

static b32 gal_isreplaced_(gal_doc *d, i32 node)
{
    gal_node const *n = &d->nodes[node];
    if (n->ns == GAL_NS_SVG) {
        // an outermost <svg>
        i32 p = n->parent;
        return n->name == GAL_A_svg && (!p || d->nodes[p].ns != GAL_NS_SVG);
    }
    if (n->ns != GAL_NS_HTML) return 0;
    gal_atom a = n->name;
    if (a == GAL_A_input) {
        gal_str ty = gal_attr_get(d, node, GAL_A_type);
        return !gal_strieq_(ty, S("hidden"));
    }
    // (with scripting off, as Galley always lays out unless the document
    // was parsed with it on, a canvas shows its fallback content)
    if (a == GAL_A_canvas) return d->x->scripting;
    return a == GAL_A_img || a == GAL_A_video || a == GAL_A_iframe ||
           a == GAL_A_embed || a == GAL_A_object || a == GAL_A_textarea || a == GAL_A_select ||
           a == GAL_A_meter || a == GAL_A_progress || a == GAL_A_audio || a == GAL_A_math;
}

// An HTML length attribute ("100", "100px", "50%"): px, or <0 when absent
// or a percentage (not used for intrinsic sizes).
static f32 gal_attrlen_(gal_doc *d, i32 node, gal_atom a)
{
    gal_str v = gal_trim_(gal_attr_get(d, node, a));
    if (!v.len) return -1;
    f64 x = 0;
    iz i = 0;
    b32 dig = 0;
    while (i < v.len && gal_isdigit_((u8)v.data[i])) { x = x * 10 + (v.data[i] - '0'); i++; dig = 1; }
    if (i < v.len && v.data[i] == '.') {
        f64 sc = 0.1;
        i++;
        while (i < v.len && gal_isdigit_((u8)v.data[i])) { x += (v.data[i] - '0') * sc; sc /= 10; i++; dig = 1; }
    }
    if (!dig) return -1;
    if (i < v.len && v.data[i] == '%') return -1;
    return (f32)x;
}

// The text of an element (its text children, white space collapsed), or
// its attribute alt when present.
static gal_str gal_ctltext_(gal_L *L, i32 node, gal_atom alt)
{
    gal_doc *d = L->d;
    gal_str a = gal_attr_get(d, node, alt);
    if (a.data) return a;
    gal_buf b = {0, 0, 0};
    b32 sp = 1;
    for (i32 c = d->nodes[node].first; c; c = d->nodes[c].next) {
        if (d->nodes[c].type != GAL_TEXT) continue;
        gal_str t = d->nodes[c].text;
        for (iz i = 0; i < t.len; i++) {
            u8 ch = (u8)t.data[i];
            if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f') { if (!sp) gal_bputc_(L->t, &b, ' '); sp = 1; }
            else { gal_bputc_(L->t, &b, (char)ch); sp = 0; }
        }
    }
    gal_str r = {b.data ? b.data : "", b.len};
    if (r.len && r.data[r.len - 1] == ' ') r.len--;
    return r;
}

static void gal_hostmeasure_(gal_ctx *cx, i32 font, f32 size, gal_str const *runs, i32 n, f32 *w);

// The width of a control's text in its font.
static f32 gal_ctltextw_(gal_L *L, gal_box const *x, gal_str s)
{
    if (!s.len) return 0;
    f32 w = 0;
    gal_hostmeasure_(L->cx, x->style->font, x->style->font_size, &s, 1, &w);
    return w;
}

// A plain decimal number (sign, digits, fraction); NaN-free, 0 when bad.
static f64 gal_svgnum_(gal_str v)
{
    f64 x = 0, sc = 1;
    b32 neg = 0, dot = 0;
    iz i = 0;
    if (i < v.len && (v.data[i] == '-' || v.data[i] == '+')) neg = v.data[i++] == '-';
    for (; i < v.len; i++) {
        char c = v.data[i];
        if (c >= '0' && c <= '9') { if (dot) { sc /= 10; x += (c - '0') * sc; } else x = x * 10 + (c - '0'); }
        else if (c == '.' && !dot) dot = 1;
        else break;
    }
    return neg ? -x : x;
}

// An <svg> width or height as a natural size: px or a bare number, else -1.
static f32 gal_svglen_(gal_doc *d, i32 node, gal_atom a)
{
    gal_str v = gal_trim_(gal_attr_get(d, node, a));
    if (v.len > 2 && (v.data[v.len - 2] | 32) == 'p' && (v.data[v.len - 1] | 32) == 'x') v.len -= 2;
    for (iz i = 0; i < v.len; i++) if (!gal_isdigit_((u8)v.data[i]) && v.data[i] != '.') return -1;
    return v.len ? (f32)gal_svgnum_(v) : -1;
}

// The ratio of a viewBox's width to its height, or 0.
static f32 gal_viewboxratio_(gal_str v)
{
    f64 n[4];
    i32 k = 0;
    iz i = 0;
    while (k < 4) {
        while (i < v.len && (gal_isspace_((u8)v.data[i]) || v.data[i] == ',')) i++;
        iz j = i;
        while (j < v.len && !gal_isspace_((u8)v.data[j]) && v.data[j] != ',') j++;
        if (j == i) return 0;
        n[k++] = gal_svgnum_((gal_str){v.data + i, j - i});
        i = j;
    }
    return n[2] > 0 && n[3] > 0 ? (f32)(n[2] / n[3]) : 0;
}

// Intrinsic size of a replaced element.
static void gal_replacedsize_(gal_L *L, i32 b)
{
    gal_doc *d = L->d;
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    i32 node = x->node;
    gal_node const *n = &d->nodes[node];
    gal_atom a = n->name;
    f32 w = -1, h = -1;
    gal_host const *host = &d->cx->host;
    gal_str src;
    f32 dens = 1;
    b32 hassrc = gal_imgsrc_(L->t, d, node, L->m, &src, &dens);
    b32 loaded = 0;
    // (a video's image is its poster, which sizes it until video data
    // would; an iframe's src is a page)
    if (host->image && hassrc && a != GAL_A_iframe) {
        f32 iw, ih;
        if (dens <= 0) dens = 1;
        if (host->image(host->ctx, gal_atom_name(d, a), src, &iw, &ih)) { w = iw / dens; h = ih / dens; loaded = 1; }
    }
    f32 aw = gal_attrlen_(d, node, GAL_A_width), ah = gal_attrlen_(d, node, GAL_A_height);
    f32 ratio = -1;   // -1: from the natural size
    if (n->ns == GAL_NS_SVG) {
        // natural size from absolute width and height, ratio from the
        // viewBox (or from both sizes); with neither, the size fills the
        // containing block (gal_replacedsizes_); with nothing, 300 x 150
        w = gal_svglen_(d, node, GAL_A_width);
        h = gal_svglen_(d, node, GAL_A_height);
        ratio = gal_viewboxratio_(gal_attr_get(d, node, GAL_A_viewBox));
        if (ratio <= 0) ratio = w > 0 && h > 0 ? w / h : 0;
        if (w < 0 && h < 0 && !ratio) { w = 300; h = 150; }
    } else if (a == GAL_A_img) {
        if (w < 0 && h < 0 && aw < 0 && ah < 0) { w = 0; h = 0; }
    } else if (a == GAL_A_canvas) {
        // the attributes are its natural size, 300 x 150 by default
        if (aw >= 0) w = aw;
        if (ah >= 0) h = ah;
        if (w < 0) w = 300;
        if (h < 0) h = 150;
    } else if (a == GAL_A_video || a == GAL_A_iframe || a == GAL_A_embed || a == GAL_A_object) {
        // no natural ratio unless a poster gave one: each side defaults
        // on its own (the attributes come in as CSS width and height)
        if (w < 0 || h < 0) ratio = 0;
        if (w < 0) w = 300;
        if (h < 0) h = 150;
    } else if (a == GAL_A_input || a == GAL_A_select || a == GAL_A_textarea || a == GAL_A_meter || a == GAL_A_progress) {
        // form controls: their size from their font, roughly as browsers
        f32 fs = x->style->font_size;
        gal_metrics fm;
        gal_zero_(&fm, (iz)sizeof(fm));
        gal_hostmetrics_(L->cx, x->style->font, fs, &fm);
        f32 lh = fm.ascent + fm.descent + fm.linegap;
        f32 avg = fm.avgchar > 0 ? fm.avgchar : fm.zero;
        // text sits centred in one line of the content box
        L->X[b].ctlbase = -1;
        if (a == GAL_A_textarea) {
            // cols (20) average characters and a scrollbar, by rows (2) lines
            i32 cols = gal_posattr_(d, node, GAL_A_cols, 20), rows = gal_posattr_(d, node, GAL_A_rows, 2);
            w = (f32)gal_ceil_(avg * (f32)cols) + 15;
            h = lh * (f32)rows;
            // (a scroll container: its baseline is its bottom margin edge)
        }
        else if (a == GAL_A_meter) { w = 80; h = 16; }
        else if (a == GAL_A_progress) { w = 160; h = 16; }
        else if (a == GAL_A_select) {
            // the widest option's text, and room for the arrow (a list box:
            // the option's padding, no arrow)
            i32 size = gal_posattr_(d, node, GAL_A_size, 0);
            b32 multi = gal_attr_get(d, node, GAL_A_multiple).data != 0;
            b32 listbox = multi || size > 1;
            f32 mx = 0;
            i32 nopt = 0;
            for (i32 o = d->nodes[node].first; o; o = d->nodes[o].next) {
                gal_node const *on = &d->nodes[o];
                if (on->type != GAL_ELEMENT) continue;
                i32 lo = o, hi = o;
                if (on->name == GAL_A_optgroup) { lo = on->first; hi = 0; }
                for (i32 q = lo; q; q = q == hi ? 0 : d->nodes[q].next) {
                    if (d->nodes[q].type != GAL_ELEMENT || d->nodes[q].name != GAL_A_option) { if (q == hi) break; continue; }
                    f32 tw = gal_ctltextw_(L, x, gal_ctltext_(L, q, GAL_A_label));
                    if (tw > mx) mx = tw;
                    nopt++;
                    if (q == hi) break;
                }
            }
            w = (f32)gal_ceil_(mx) + 20;
            h = lh + 2;
            L->X[b].ctlbase = fm.ascent + fm.linegap / 2;
            if (listbox) {
                // rows of options (padding 0 2px 1px, at least 1.2em high);
                // 4 rows when multiple without a size (Chromium)
                (void)nopt;
                i32 rows = size > 1 ? size : 4;
                f32 rowh = lh > 1.2f * fs ? lh : 1.2f * fs;
                w = mx + 4;
                h = (rowh + 1) * (f32)rows;
                L->X[b].ctlbase = -1;
            }
        } else {
            gal_str ty = gal_attr_get(d, node, GAL_A_type);
            if (gal_strieq_(ty, S("checkbox")) || gal_strieq_(ty, S("radio"))) { w = 13; h = 13; L->X[b].ctlbase = -2; }
            // (Chromium's sizes; baselines as measured with Ahem)
            else if (gal_strieq_(ty, S("range"))) { w = 129; h = 16; L->X[b].ctlbase = -2; }
            else if (gal_strieq_(ty, S("color"))) { w = 44; h = 23; L->X[b].ctlbase = -3; }
            else if (gal_strieq_(ty, S("file"))) {
                // a button and its label: 34 average characters wide
                w = (f32)gal_ceil_((fm.zero > 0 ? fm.zero : avg) * 34);
                h = lh + 7;
                L->X[b].ctlbase = fm.ascent + fm.linegap / 2 + 0.5f;
            }
            else if (gal_strieq_(ty, S("submit")) || gal_strieq_(ty, S("reset")) || gal_strieq_(ty, S("button"))) {
                // a push button: its value (or the default label)
                gal_str v = gal_attr_get(d, node, GAL_A_value);
                if (!v.data) v = gal_strieq_(ty, S("submit")) ? S("Submit") : gal_strieq_(ty, S("reset")) ? S("Reset") : S("");
                w = gal_ctltextw_(L, x, v);
                h = lh;
                L->X[b].ctlbase = fm.ascent + fm.linegap / 2;
            } else {
                // size (20) average characters, one line high
                f32 extra = fm.maxchar > avg ? (f32)gal_floor_(fm.maxchar + 0.5f) - avg : 0;
                w = (f32)gal_ceil_(avg * (f32)gal_posattr_(d, node, GAL_A_size, 20)) + extra;
                h = lh;
                L->X[b].ctlbase = fm.ascent + fm.linegap / 2;
            }
        }
        ratio = 0;   // (no natural ratio: a set width leaves the height alone)
    } else if (a == GAL_A_audio) {
        w = 300; h = 54;
    } else {
        w = h = 0;
    }
    // an image without a loaded source takes its size from width and
    // height; the ratio comes from the image
    if (ratio < 0) ratio = (w > 0 && h > 0) ? w / h : 0;
    if (n->ns == GAL_NS_HTML && a == GAL_A_img && !loaded) {
        if (aw >= 0 && ah >= 0 && !ratio) ratio = ah > 0 ? aw / ah : 0;
        if (aw >= 0) w = aw;
        if (ah >= 0) h = ah;
        if (aw >= 0 && ah < 0 && ratio > 0) h = aw / ratio;
        if (ah >= 0 && aw < 0 && ratio > 0) w = ah * ratio;
    }
    X->iw = w < 0 ? 0 : w;
    X->ih = h < 0 ? 0 : h;
    X->loaded = (u8)loaded;
    X->hasiw = w >= 0;
    X->hasih = h >= 0;
    X->ir = ratio;
}

// ---- counters and generated text ----

typedef struct { gal_str name; i32 value; i32 ownerparent; } gal_ctr;

typedef struct {
    gal_ctr *v; i32 n, cap;
    i32 quotedepth;
} gal_ctrs;

static i32 gal_ctrfind_(gal_ctrs *C, gal_str name)
{
    for (i32 i = C->n - 1; i >= 0; i--) if (gal_streq_(C->v[i].name, name)) return i;
    return -1;
}

static void gal_ctrreset_(gal_t *t, gal_ctrs *C, gal_str name, i32 value, i32 ownerparent)
{
    // a reset on an element whose sibling already made one replaces it
    for (i32 i = C->n - 1; i >= 0 && C->v[i].ownerparent == ownerparent; i--) {
        if (gal_streq_(C->v[i].name, name)) { C->v[i].value = value; return; }
    }
    gal_ctr *c = PUSH(t, C->v, C->n, C->cap);
    c->name = name;
    c->value = value;
    c->ownerparent = ownerparent;
}

// Append a counter value in a list style.
static void gal_ctrfmt_(gal_t *t, gal_buf *b, i32 v, gal_str style)
{
    char tmp[64];
    i32 n = 0;
    if (gal_strieq_(style, S("none"))) return;
    if (gal_strieq_(style, S("disc"))) { gal_bputs_(t, b, S("\xe2\x80\xa2")); return; }
    if (gal_strieq_(style, S("circle"))) { gal_bputs_(t, b, S("\xe2\x97\xa6")); return; }
    if (gal_strieq_(style, S("square"))) { gal_bputs_(t, b, S("\xe2\x96\xaa")); return; }
    if (gal_strieq_(style, S("disclosure-open"))) { gal_bputs_(t, b, S("\xe2\x96\xbe")); return; }
    if (gal_strieq_(style, S("disclosure-closed"))) { gal_bputs_(t, b, S("\xe2\x96\xb8")); return; }
    b32 lroman = gal_strieq_(style, S("lower-roman")), uroman = gal_strieq_(style, S("upper-roman"));
    if ((lroman || uroman) && v > 0 && v < 4000) {
        static char const *const r[] = {"m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i"};
        static i32 const rv[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
        for (i32 k = 0; k < 13; k++) {
            while (v >= rv[k]) {
                for (char const *c = r[k]; *c; c++) gal_bputc_(t, b, uroman ? (char)gal_upper_((u8)*c) : *c);
                v -= rv[k];
            }
        }
        return;
    }
    b32 la = gal_strieq_(style, S("lower-alpha")) || gal_strieq_(style, S("lower-latin"));
    b32 ua = gal_strieq_(style, S("upper-alpha")) || gal_strieq_(style, S("upper-latin"));
    if ((la || ua) && v > 0) {
        while (v > 0 && n < 60) { v--; tmp[n++] = (char)((ua ? 'A' : 'a') + v % 26); v /= 26; }
        while (n) gal_bputc_(t, b, tmp[--n]);
        return;
    }
    if (gal_strieq_(style, S("lower-greek")) && v > 0) {
        while (v > 0 && n < 60) { v--; tmp[n++] = (char)(v % 24); v /= 24; }
        while (n) {
            char u[4];
            i32 cp = 0x3b1 + tmp[--n];
            if (cp >= 0x3c2) cp++;   // skip final sigma
            gal_bput_(t, b, u, gal_utf8enc_(cp, u));
        }
        return;
    }
    if (gal_strieq_(style, S("decimal-leading-zero")) && v >= 0 && v < 10) gal_bputc_(t, b, '0');
    gal_bputint_(t, b, v);
}

// The marker text of a list item.
static gal_str gal_markertext_(gal_t *t, gal_cstyle const *s, gal_ctrs *C)
{
    gal_buf b = {0, 0, 0};
    gal_str ty = s->list_style_type;
    if (s->list_style_type_isstr) { gal_bputs_(t, &b, ty); goto done; }
    if (gal_strieq_(ty, S("none"))) goto done;
    i32 k = gal_ctrfind_(C, S("list-item"));
    i32 v = k >= 0 ? C->v[k].value : 0;
    gal_ctrfmt_(t, &b, v, ty);
    b32 symbol = gal_strieq_(ty, S("disc")) || gal_strieq_(ty, S("circle")) || gal_strieq_(ty, S("square")) ||
                 gal_strieq_(ty, S("disclosure-open")) || gal_strieq_(ty, S("disclosure-closed"));
    gal_bputs_(t, &b, symbol ? S(" ") : S(". "));
done:;
    gal_str r = {b.data ? b.data : "", b.len};
    return r;
}

// The text of a ::before or ::after's content.
static gal_str gal_contenttext_(gal_t *t, gal_doc *d, i32 elnode, gal_cstyle const *s, gal_ctrs *C)
{
    gal_buf b = {0, 0, 0};
    for (i32 q = 0; q < s->ncontent; q++) {
        gal_content const *c = &s->content[q];
        switch (c->kind) {
        case GAL_CONTENT_STRING: gal_bputs_(t, &b, c->s); break;
        case GAL_CONTENT_ATTR: {
            gal_atom a = gal_atom_find(d, c->s);
            if (a) gal_bputs_(t, &b, gal_attr_get(d, elnode, a));
            break;
        }
        case GAL_CONTENT_COUNTER: {
            i32 k = gal_ctrfind_(C, c->s);
            gal_ctrfmt_(t, &b, k >= 0 ? C->v[k].value : 0, c->style);
            break;
        }
        case GAL_CONTENT_COUNTERS: {
            b32 first = 1;
            for (i32 k = 0; k < C->n; k++) {
                if (!gal_streq_(C->v[k].name, c->s)) continue;
                if (!first) gal_bputs_(t, &b, c->sep);
                gal_ctrfmt_(t, &b, C->v[k].value, c->style);
                first = 0;
            }
            if (first) gal_ctrfmt_(t, &b, 0, c->style);
            break;
        }
        case GAL_CONTENT_OPEN_QUOTE: case GAL_CONTENT_CLOSE_QUOTE: {
            b32 open = c->kind == GAL_CONTENT_OPEN_QUOTE;
            if (!open && C->quotedepth > 0) C->quotedepth--;
            i32 depth = C->quotedepth;
            if (s->nquotes > 0) {
                i32 pair = depth < s->nquotes / 2 ? depth : s->nquotes / 2 - 1;
                gal_bputs_(t, &b, s->quotes[pair * 2 + (open ? 0 : 1)]);
            } else if (s->nquotes < 0) {
                static char const *const q4[] = {"\xe2\x80\x9c", "\xe2\x80\x9d", "\xe2\x80\x98", "\xe2\x80\x99"};
                char const *z = q4[(depth ? 2 : 0) + (open ? 0 : 1)];
                gal_bputs_(t, &b, (gal_str){z, 3});
            }
            if (open) C->quotedepth++;
            break;
        }
        case GAL_CONTENT_NO_OPEN_QUOTE: C->quotedepth++; break;
        case GAL_CONTENT_NO_CLOSE_QUOTE: if (C->quotedepth > 0) C->quotedepth--; break;
        }
    }
    gal_str r = {b.data ? b.data : "", b.len};
    return r;
}

// Counter operations of an element (counter-reset, -set, -increment,
// and list-item's implicit ones).
static void gal_ctrapply_(gal_t *t, gal_doc *d, i32 node, gal_cstyle const *s, gal_ctrs *C, i32 parentnode)
{
    gal_node const *n = &d->nodes[node];
    b32 html = n->ns == GAL_NS_HTML;
    b32 hasreset = 0;
    for (i32 q = 0; q < s->ncounter_reset; q++) {
        gal_counter const *c = &s->counter_reset[q];
        if (gal_streq_(c->name, S("list-item"))) hasreset = 1;
        gal_ctrreset_(t, C, c->name, c->value, parentnode);
    }
    if (html && !hasreset && (n->name == GAL_A_ol || n->name == GAL_A_ul || n->name == GAL_A_menu || n->name == GAL_A_dir)) {
        i32 start = 1;
        if (n->name == GAL_A_ol) {
            gal_str st = gal_trim_(gal_attr_get(d, node, GAL_A_start));
            if (st.len) {
                b32 neg = st.data[0] == '-';
                i64 v = 0;
                for (iz i = neg; i < st.len && gal_isdigit_((u8)st.data[i]); i++) if (v < 1000000000) v = v * 10 + (st.data[i] - '0');
                start = (i32)(neg ? -v : v);
            }
        }
        gal_ctrreset_(t, C, S("list-item"), start - 1, parentnode);
    }
    b32 listitem = s->display == GAL_DISPLAY_LIST_ITEM || s->display == GAL_DISPLAY_INLINE_LIST_ITEM;
    b32 hasinc = 0;
    for (i32 q = 0; q < s->ncounter_increment; q++) {
        gal_counter const *c = &s->counter_increment[q];
        if (gal_streq_(c->name, S("list-item"))) hasinc = 1;
        i32 k = gal_ctrfind_(C, c->name);
        if (k < 0) { gal_ctrreset_(t, C, c->name, 0, parentnode); k = C->n - 1; }
        C->v[k].value += c->value;
    }
    if (listitem && !hasinc) {
        i32 k = gal_ctrfind_(C, S("list-item"));
        if (k < 0) { gal_ctrreset_(t, C, S("list-item"), 0, parentnode); k = C->n - 1; }
        gal_str vv = gal_trim_(gal_attr_get(d, node, GAL_A_value));
        if (html && n->name == GAL_A_li && vv.len) {
            b32 neg = vv.data[0] == '-';
            i64 v = 0;
            for (iz i = neg; i < vv.len && gal_isdigit_((u8)vv.data[i]); i++) if (v < 1000000000) v = v * 10 + (vv.data[i] - '0');
            C->v[k].value = (i32)(neg ? -v : v);
        } else C->v[k].value += 1;
    }
    for (i32 q = 0; q < s->ncounter_set; q++) {
        gal_counter const *c = &s->counter_set[q];
        i32 k = gal_ctrfind_(C, c->name);
        if (k < 0) { gal_ctrreset_(t, C, c->name, 0, parentnode); k = C->n - 1; }
        C->v[k].value = c->value;
    }
}

// The box kind for a display value.
static i32 gal_boxkind_(i32 display)
{
    switch (display) {
    case GAL_DISPLAY_INLINE: case GAL_DISPLAY_RUBY: case GAL_DISPLAY_RUBY_TEXT: return GAL_BOX_INLINE;
    case GAL_DISPLAY_FLEX: case GAL_DISPLAY_INLINE_FLEX: return GAL_BOX_FLEX;
    case GAL_DISPLAY_GRID: case GAL_DISPLAY_INLINE_GRID: return GAL_BOX_GRID;
    case GAL_DISPLAY_TABLE: case GAL_DISPLAY_INLINE_TABLE: case GAL_DISPLAY_TABLE_ROW_GROUP:
    case GAL_DISPLAY_TABLE_HEADER_GROUP: case GAL_DISPLAY_TABLE_FOOTER_GROUP: case GAL_DISPLAY_TABLE_ROW:
    case GAL_DISPLAY_TABLE_COLUMN: case GAL_DISPLAY_TABLE_COLUMN_GROUP:
        return GAL_BOX_TABLE;
    }
    if (display >= GAL_DISPLAY_CUSTOM) return GAL_BOX_CUSTOM;
    return GAL_BOX_BLOCK;
}

static b32 gal_isinlinedisplay_(i32 d)
{
    return d == GAL_DISPLAY_INLINE || d == GAL_DISPLAY_INLINE_BLOCK || d == GAL_DISPLAY_INLINE_FLEX ||
           d == GAL_DISPLAY_INLINE_GRID || d == GAL_DISPLAY_INLINE_TABLE || d == GAL_DISPLAY_INLINE_LIST_ITEM ||
           d == GAL_DISPLAY_RUBY || d == GAL_DISPLAY_RUBY_TEXT;
}

// Set a box's flags from its style.
static void gal_boxflags_(gal_box *x)
{
    gal_cstyle const *s = x->style;
    if (s->position == GAL_POSITION_ABSOLUTE || s->position == GAL_POSITION_FIXED) x->flags |= GAL_BF_ABS;
    else if (s->float_ != GAL_FLOAT_NONE) x->flags |= GAL_BF_FLOAT;
    if (gal_isinlinedisplay_(s->display) && !(x->flags & (GAL_BF_ABS | GAL_BF_FLOAT))) x->flags |= GAL_BF_INLINE;
    if (s->overflow_x != GAL_OVERFLOW_VISIBLE && s->overflow_x != GAL_OVERFLOW_CLIP) x->flags |= GAL_BF_SCROLL;
}

// A generated box (::before, ::after, ::marker) with its text.
static i32 gal_genbox_(gal_L *L, i32 elbox, i32 elnode, gal_cstyle const *ps, i32 pseudo, gal_str text)
{
    i32 kind = pseudo == GAL_PSEUDO_MARKER ? GAL_BOX_MARKER : gal_boxkind_(ps->display);
    gal_box *g = gal_bnew_(L, elnode, kind, ps, elbox);
    i32 gb = L->nb - 1;
    g->pseudo = (u8)pseudo;
    g->flags |= GAL_BF_ANON;
    if (pseudo == GAL_PSEUDO_MARKER) {
        g->flags |= GAL_BF_INLINE;
        L->X[gb].text = text;
        return gb;
    }
    gal_boxflags_(g);
    if (text.len) {
        gal_box *tx = gal_bnew_(L, -1, GAL_BOX_TEXT, ps, gb);
        tx->flags |= GAL_BF_INLINE | GAL_BF_ANON;
        tx->pseudo = (u8)pseudo;
        L->X[L->nb - 1].text = text;
    }
    return gb;
}

// What a replaced element shows when its resource is unavailable (no
// source, or the host could not load it): 0 the replaced box as usual;
// 1 its children (an object's fallback content); 2 an img's alt text,
// in *alt, after a 16px broken-image icon when *icon (Chromium's alt
// rendering: the html rendering section, "images").
static i32 gal_fallback_(gal_L *L, i32 node, gal_cstyle const *s, gal_str *alt, b32 *icon)
{
    gal_doc *d = L->d;
    gal_node const *n = &d->nodes[node];
    gal_host const *host = &d->cx->host;
    *icon = 0;
    alt->data = 0; alt->len = 0;
    if (n->ns != GAL_NS_HTML || (n->name != GAL_A_img && n->name != GAL_A_object)) return 0;
    gal_str src;
    f32 dens = 1, iw, ih;
    b32 hassrc = gal_imgsrc_(L->t, d, node, L->m, &src, &dens) && src.len;
    // with no image host nothing loads (as a missing file in a browser)
    b32 loaded = hassrc && host->image && host->image(host->ctx, gal_atom_name(d, n->name), src, &iw, &ih);
    if (loaded) return 0;
    if (n->name == GAL_A_object) return 1;
    *alt = gal_attr_get(d, node, GAL_A_alt);
    if (!hassrc && !alt->len) return 0;   // nothing to show: an empty image
    // a size and no alt text (or quirks): a replaced box of that size
    b32 dims = s->width.kind != GAL_L_AUTO && s->height.kind != GAL_L_AUTO;
    if (dims && (d->mode == GAL_QUIRKS || !alt->len)) return 0;
    *icon = alt->data == 0 || alt->len > 0;
    return 2;
}

static gal_cstyle const *gal_anonstyle_(gal_L *L, gal_cstyle const *ps, i32 display);

// An img shown as its alt text: an inline img lays out as an inline-block
// (Chromium's alt container) holding a 16px float (the icon's place) and
// the text.
static void gal_altboxes_(gal_L *L, i32 bi, gal_str alt, b32 icon)
{
    gal_box *x = &L->B[bi];
    i32 node = x->node;
    gal_cstyle const *ps = x->style;
    if (ps->display == GAL_DISPLAY_INLINE || ps->display == GAL_DISPLAY_BLOCK) {
        // (the container is a formatting context: it holds the float)
        gal_cstyle *ib = NEW(L->t, 1, gal_cstyle);
        *ib = *ps;
        ib->display = ps->display == GAL_DISPLAY_INLINE ? GAL_DISPLAY_INLINE_BLOCK : GAL_DISPLAY_FLOW_ROOT;
        // an inline one's width and height are ignored (Chromium resets them)
        if (ps->display == GAL_DISPLAY_INLINE) {
            ib->width.kind = ib->height.kind = GAL_L_AUTO;
            ib->width.haspct = ib->height.haspct = 0;
        }
        x->style = ib;
        x->kind = GAL_BOX_BLOCK;
        gal_boxflags_(x);
    }
    i32 cb = bi;
    if (icon) {
        gal_cstyle *fs = (gal_cstyle *)gal_anonstyle_(L, ps, GAL_DISPLAY_BLOCK);
        fs->float_ = GAL_FLOAT_LEFT;
        fs->width.kind = fs->height.kind = GAL_L_LEN;
        fs->width.px = fs->height.px = 16;
        fs->width.pct = fs->height.pct = 0;
        fs->width.haspct = fs->height.haspct = 0;
        gal_box *f = gal_bnew_(L, node, GAL_BOX_BLOCK, fs, cb);
        f->flags |= GAL_BF_ANON;
        gal_boxflags_(f);
    }
    if (alt.len) {
        gal_box *tx = gal_bnew_(L, -1, GAL_BOX_TEXT, L->B[cb].style, cb);
        tx->flags |= GAL_BF_INLINE | GAL_BF_ANON;
        L->X[L->nb - 1].text = alt;
    }
}

// font-variant-caps small-caps (and all-small-caps, petite-caps) without
// a font that has them: Chromium synthesizes them, drawing lowercase (all-:
// every letter) uppercase at 0.7 of the size. A text node splits into text
// boxes at those changes, the small ones with an uppercasing style at that
// size. Returns 0 when the node needs no split.
static i32 gal_toupper_cp_(i32 c);
static i32 gal_tolower_cp_(i32 c);
static b32 gal_smallcaps_(gal_L *L, i32 node, i32 pbox, gal_str text)
{
    gal_cstyle const *ps = L->B[pbox].style;
    i32 fc = ps->font_variant_caps, tt = ps->text_transform;
    b32 all = fc == GAL_FONTCAPS_ALL_SMALL_CAPS || fc == GAL_FONTCAPS_ALL_PETITE_CAPS;
    if (!(all || fc == GAL_FONTCAPS_SMALL_CAPS || fc == GAL_FONTCAPS_PETITE_CAPS)) return 0;
    if (tt == GAL_TEXTTRANSFORM_UPPERCASE && !all) return 0;
    gal_cstyle *ss = 0;
    iz i = 0, seg = 0;
    i32 cur = -1, nseg = 0;
    while (i <= text.len) {
        i32 small = -1;
        iz j = i;
        if (i < text.len) {
            i32 c = gal_utf8_((u8 const *)text.data, text.len, &j);
            b32 lower = gal_toupper_cp_(c) != c, upper = gal_tolower_cp_(c) != c;
            if (tt == GAL_TEXTTRANSFORM_LOWERCASE && upper) { lower = 1; upper = 0; }
            small = lower || (all && upper);
            if (cur < 0) cur = small;
        }
        if (i == text.len || small != cur) {
            if (i == text.len && nseg == 0 && !cur) return 0;   // nothing small: one plain box
            gal_cstyle const *st = ps;
            if (cur) {
                if (!ss) {
                    ss = NEW(L->t, 1, gal_cstyle);
                    *ss = *ps;
                    ss->font_size = ps->font_size * 0.7f;
                    ss->text_transform = GAL_TEXTTRANSFORM_UPPERCASE;
                }
                st = ss;
            }
            gal_bnew_(L, node, GAL_BOX_TEXT, st, pbox);
            gal_box *tx = &L->B[L->nb - 1];
            tx->flags |= GAL_BF_INLINE;
            gal_lb *TX = &L->X[L->nb - 1];
            TX->text.data = text.data + seg;
            TX->text.len = i - seg;
            TX->toff = (i32)seg;
            TX->smallcaps = (u8)cur;
            nseg++;
            seg = i;
            cur = small;
            if (i == text.len) break;
        }
        i = j;
    }
    return 1;
}

// Build the box tree from the styled document. Iterative: a stack of
// DOM nodes to visit, with exit markers for counters and ::after.
typedef struct { i32 node, pbox, exit; } gal_bstk;

static void gal_buildboxes_(gal_L *L)
{
    gal_t *t = L->t;
    gal_doc *d = L->d;
    gal_node const *N = d->nodes;
    gal_ctrs C;
    gal_zero_(&C, (iz)sizeof(C));
    gal_bstk *stk = 0;
    i32 ns = 0, cs = 0;
    // the root element
    i32 root = 0;
    for (i32 c = N[0].first; c; c = N[c].next) if (N[c].type == GAL_ELEMENT) { root = c; break; }
    if (!root) return;
    gal_bstk *s0 = PUSH(t, stk, ns, cs);
    s0->node = root; s0->pbox = -1; s0->exit = 0;
    while (ns) {
        gal_bstk e = stk[--ns];
        if (e.exit) {
            // leaving an element: ::after, then counters scoped to its children
            i32 node = e.node;
            gal_node const *n = &N[node];
            if (e.exit == 2) {
                gal_cstyle const *ps = gal_pseudo_style(d, node, GAL_PSEUDO_AFTER);
                if (ps) gal_genbox_(L, e.pbox, node, ps, GAL_PSEUDO_AFTER, gal_contenttext_(t, d, node, ps, &C));
            }
            while (C.n && C.v[C.n - 1].ownerparent == node) C.n--;
            (void)n;
            continue;
        }
        i32 node = e.node;
        gal_node const *n = &N[node];
        if (n->type == GAL_TEXT) {
            if (e.pbox < 0 || !n->text.len) continue;
            gal_box *pb = &L->B[e.pbox];
            if (pb->kind == GAL_BOX_REPLACED) continue;
            if (gal_smallcaps_(L, node, e.pbox, n->text)) continue;
            gal_box *tx = gal_bnew_(L, node, GAL_BOX_TEXT, pb->style, e.pbox);
            tx->flags |= GAL_BF_INLINE;
            L->X[L->nb - 1].text = n->text;
            continue;
        }
        if (n->type != GAL_ELEMENT || n->elem < 0) continue;
        gal_cstyle const *s = &d->styles[n->elem];
        if (s->display == GAL_DISPLAY_NONE) continue;
        i32 parentnode = n->parent;
        gal_ctrapply_(t, d, node, s, &C, parentnode);
        // exit marker (counters), pushed before children
        gal_bstk *x = PUSH(t, stk, ns, cs);
        x->node = node; x->exit = 1; x->pbox = e.pbox;
        if (s->display == GAL_DISPLAY_CONTENTS) {
            for (i32 c = n->last; c; c = N[c].prev) {
                gal_bstk *y = PUSH(t, stk, ns, cs);
                y->node = c; y->pbox = e.pbox; y->exit = 0;
            }
            continue;
        }
        b32 rep = gal_isreplaced_(d, node);
        gal_str alt;
        b32 icon;
        i32 fb = rep ? gal_fallback_(L, node, s, &alt, &icon) : 0;
        if (fb) rep = 0;
        b32 br = n->ns == GAL_NS_HTML && n->name == GAL_A_br;
        i32 kind = rep ? GAL_BOX_REPLACED : br ? GAL_BOX_BR : gal_boxkind_(s->display);
        gal_box *b = gal_bnew_(L, node, kind, s, e.pbox);
        i32 bi = L->nb - 1;
        gal_boxflags_(b);
        if (n->ns == GAL_NS_HTML && n->name == GAL_A_body && e.pbox == 0 && L->B[0].style &&
            L->B[0].style->overflow_x == GAL_OVERFLOW_VISIBLE && L->B[0].style->overflow_y == GAL_OVERFLOW_VISIBLE)
            // the root is visible: body's overflow goes to the viewport and
            // body itself is used as visible (no clip, no scroller)
            b->flags &= (u16)~GAL_BF_SCROLL;
        if (rep) { L->X[bi].replaced = 1; gal_replacedsize_(L, bi); }
        if (br) { b->flags |= GAL_BF_INLINE; b->flags &= (u16)~(GAL_BF_FLOAT | GAL_BF_ABS); }
        if (rep || br) continue;
        if (fb == 2) { gal_altboxes_(L, bi, alt, icon); continue; }
        // ::marker, ::before, children, ::after
        b32 listitem = s->display == GAL_DISPLAY_LIST_ITEM || s->display == GAL_DISPLAY_INLINE_LIST_ITEM;
        if (listitem) {
            gal_cstyle const *ms = gal_pseudo_style(d, node, GAL_PSEUDO_MARKER);
            if (ms) {
                gal_str mt;
                if (ms->content_kind == GAL_CONTENT_LIST) mt = gal_contenttext_(t, d, node, ms, &C);
                else mt = gal_markertext_(t, s, &C);
                if (mt.len && ms->content_kind != GAL_CONTENT_NONE) gal_genbox_(L, bi, node, ms, GAL_PSEUDO_MARKER, mt);
            }
        }
        gal_cstyle const *bs = gal_pseudo_style(d, node, GAL_PSEUDO_BEFORE);
        if (bs) gal_genbox_(L, bi, node, bs, GAL_PSEUDO_BEFORE, gal_contenttext_(t, d, node, bs, &C));
        b32 after = gal_pseudo_style(d, node, GAL_PSEUDO_AFTER) != 0;
        gal_bstk *y = PUSH(t, stk, ns, cs);
        y->node = node; y->pbox = bi; y->exit = after ? 2 : 1;
        // the exit marker above handles counters for the parent scope;
        // this one handles ::after and the element's own children scope
        stk[ns - 2].exit = 1;
        // a closed <details> shows only its first <summary> child
        i32 only = 0;
        if (n->ns == GAL_NS_HTML && n->name == GAL_A_details) {
            i32 sum = 0;
            for (i32 c = n->first; c && !sum; c = N[c].next)
                if (N[c].type == GAL_ELEMENT && N[c].ns == GAL_NS_HTML && N[c].name == GAL_A_summary) sum = c;
            if (!gal_attr_get(d, node, GAL_A_open).data) only = sum ? sum : -1;
            if (!sum) {
                // no summary: the UA's own, "Details", as a block line
                gal_box *g = gal_bnew_(L, node, GAL_BOX_BLOCK, s, bi);
                i32 gb = L->nb - 1;
                g->flags |= GAL_BF_ANON;
                gal_box *tx = gal_bnew_(L, -1, GAL_BOX_TEXT, s, gb);
                tx->flags |= GAL_BF_INLINE | GAL_BF_ANON;
                L->X[L->nb - 1].text = S("Details");
            }
        }
        for (i32 c = n->last; c; c = N[c].prev) {
            if (N[c].type != GAL_ELEMENT && N[c].type != GAL_TEXT) continue;
            if (only && c != only) continue;
            gal_bstk *z = PUSH(t, stk, ns, cs);
            z->node = c; z->pbox = bi; z->exit = 0;
        }
    }
}

// ---- white space ----

// Is the text all collapsible white space (for the style)?
static b32 gal_allcollapsible_(gal_str s, gal_cstyle const *st)
{
    if (st->ws_collapse != GAL_WSCOLLAPSE_COLLAPSE && st->ws_collapse != GAL_WSCOLLAPSE_PRESERVE_BREAKS) return s.len == 0;
    for (iz i = 0; i < s.len; i++) {
        u8 c = (u8)s.data[i];
        if (c == '\n' && st->ws_collapse == GAL_WSCOLLAPSE_PRESERVE_BREAKS) return 0;
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f') return 0;
    }
    return 1;
}

// A style for an anonymous box inside a box with style ps.
static gal_cstyle const *gal_anonstyle_(gal_L *L, gal_cstyle const *ps, i32 display)
{
    gal_sstate *st = L->d->x->style;
    gal_cstyle *s = NEW(L->t, 1, gal_cstyle);
    *s = st->init;
    for (i32 p = 0; p < GAL_P_COUNT; p++) if (gal_props_[p].inherited) gal_copyprop_(s, ps, p);
    s->font = ps->font;
    s->lang = ps->lang;
    s->customs = ps->customs;
    for (i32 q = 0; q < 4; q++) s->border_width[q] = 0;
    s->display = (u8)display;
    return s;
}

// Wrap runs of inline-level children of a block container in anonymous
// blocks when it also has block-level children. Runs of collapsible
// white space are dropped. Flex and grid containers wrap every run.
static void gal_fixkids_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    b32 flexgrid = x->kind == GAL_BOX_FLEX || x->kind == GAL_BOX_GRID;
    b32 anyblock = 0;
    for (i32 c = x->first; c >= 0; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        if (y->kind == GAL_BOX_MARKER) continue;
        if (gal_isblocklevel_(y) && !gal_isoof_(y)) anyblock = 1;
    }
    if (!anyblock && !flexgrid) return;
    i32 c = x->first;
    while (c >= 0) {
        gal_box *y = &L->B[c];
        b32 inl = (y->flags & GAL_BF_INLINE) || y->kind == GAL_BOX_TEXT || y->kind == GAL_BOX_BR;
        if (flexgrid && (y->flags & GAL_BF_INLINE) && y->kind != GAL_BOX_TEXT) inl = 0;   // items are blockified
        if (!inl || y->kind == GAL_BOX_MARKER) { c = y->next; continue; }
        // a run of inline-level boxes (floats and abs boxes in between join
        // it, and those just before it: Blink reparents them into the new
        // anonymous block)
        i32 r0 = c, r1 = c;
        while (!flexgrid && L->B[r0].prev >= 0 && gal_isoof_(&L->B[L->B[r0].prev]) && L->B[L->B[r0].prev].kind != GAL_BOX_MARKER)
            r0 = L->B[r0].prev;
        b32 content = 0;
        for (i32 q = c; q >= 0; q = L->B[q].next) {
            gal_box *z = &L->B[q];
            b32 zi = (z->flags & GAL_BF_INLINE) || z->kind == GAL_BOX_TEXT || z->kind == GAL_BOX_BR;
            if (flexgrid && (z->flags & GAL_BF_INLINE) && z->kind != GAL_BOX_TEXT) zi = 0;
            if (!zi && !(gal_isoof_(z) && !flexgrid)) break;
            r1 = q;
            if (z->kind == GAL_BOX_TEXT) { if (!gal_allcollapsible_(L->X[q].text, z->style)) content = 1; }
            else if (zi) content = 1;
        }
        i32 after = L->B[r1].next;
        if (!content) {
            // only collapsible white space (and out-of-flow boxes): drop the
            // text, keep the rest where it is
            for (i32 q = r0; q != after;) {
                i32 nx = L->B[q].next;
                if (L->B[q].kind == GAL_BOX_TEXT) {
                    gal_box *z = &L->B[q];
                    if (z->prev >= 0) L->B[z->prev].next = z->next; else x->first = z->next;
                    if (z->next >= 0) L->B[z->next].prev = z->prev; else x->last = z->prev;
                    z->parent = -1;
                }
                q = nx;
            }
            c = after;
            continue;
        }
        // wrap [r0, r1] in an anonymous block, with an anonymous style:
        // the container's inherited values, initial values for the rest
        gal_box *a = gal_bnew_(L, x->node, GAL_BOX_BLOCK, gal_anonstyle_(L, x->style, GAL_DISPLAY_BLOCK), -1);
        i32 ab = L->nb - 1;
        x = &L->B[b];
        a->flags |= GAL_BF_ANON;
        gal_binsert_(L, b, ab, r0);
        // anonymous boxes inherit from the container; their own non-inherited
        // values are initial: use an anonymous style
        L->X[ab].relto = b;
        for (i32 q = r0; q != after;) {
            i32 nx = L->B[q].next;
            gal_bmove_(L, q, ab);
            q = nx;
        }
        c = after;
    }
}

// Scratch memory for temporaries freed in reverse order (line layout):
// a separate arena when the document's can grow, else the document's
// (then never reset, as other allocations may follow).
static gal_mark gal_scratchmark_(gal_L *L)
{
    gal_mark m = {0, 0, 0};
    if (L->hasscratch) m = gal_save(&L->scratch);
    return m;
}
static void gal_scratchreset_(gal_L *L, gal_mark m)
{
    if (L->hasscratch) gal_reset(&L->scratch, m);
}
static void *gal_scratch_(gal_L *L, iz n)
{
    void *p = L->hasscratch ? gal_alloc(&L->scratch, n, 16) : gal_alloc(L->t->arena, n, 16);
    if (!p) gal_oom_(L->t);
    return p;
}
