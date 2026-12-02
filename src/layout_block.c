// ----------------------------------------------------------------------
// Layout: block and inline formatting, floats
// ----------------------------------------------------------------------

// Coordinates during layout: a box's x, y are relative to the border box
// of the box named by its relto (its parent, or its containing block for
// absolutely positioned boxes); lines, fragments and runs are relative to
// their block container. gal_finish_ makes everything absolute.

static void gal_sadd_(gal_strut *s, f32 m) { if (m > s->pos) s->pos = m; if (m < s->neg) s->neg = m; }
static f32 gal_sres_(gal_strut s) { return s.pos + s.neg; }
static void gal_sjoin_(gal_strut *s, gal_strut o) { gal_sadd_(s, o.pos); gal_sadd_(s, o.neg); }

// Floats of a block formatting context: margin boxes in the coordinates
// of the BFC root's border box.
struct gal_flt { f32 x0, y0, x1, y1; u8 right; };
typedef struct {
    struct gal_flt *f; i32 n, cap;
    f32 lasttop;        // floats may not be placed above an earlier float's top
    // queries mostly move down the page: floats before start all end at or
    // above watermark, so queries below it skip them (others scan all)
    i32 start;
    f32 watermark;
    f32 maxbot[2];      // the lowest bottom of left and right floats (clearance)
} gal_bfc;

// The first float a query at y0 needs to look at.
static i32 gal_fstart_(gal_bfc *F, f32 y0)
{
    if (y0 < F->watermark) return 0;
    while (F->start < F->n && F->f[F->start].y1 <= y0) F->start++;
    F->watermark = y0;
    return F->start;
}

// The constraints a box is laid out under.
typedef struct {
    f32 cbw, cbh;       // containing block size (cbh < 0: indefinite)
    gal_bfc *bfc;       // the block formatting context (in-flow blocks)
    f32 bx, by;         // the box's border-box offset in the BFC
} gal_lc;

#define GAL_INF 1e30f

// ---- floats ----

// The free band [*l, *r) for content at BFC y range [y0, y1) inside the
// container's [cl, cr).
static void gal_band_(gal_bfc *F, f32 y0, f32 y1, f32 cl, f32 cr, f32 *l, f32 *r)
{
    *l = cl;
    *r = cr;
    if (!F) return;
    if (y1 <= y0) y1 = y0 + 0.001f;
    for (i32 i = gal_fstart_(F, y0); i < F->n; i++) {
        struct gal_flt const *f = &F->f[i];
        if (f->y1 <= y0 || f->y0 >= y1) continue;
        if (f->x1 <= f->x0) continue;   // zero-width floats take no room
        if (!f->right) { if (f->x1 > *l) *l = f->x1; }
        else { if (f->x0 < *r) *r = f->x0; }
    }
}

// The lowest bottom of floats overlapping [y0, y1) that is below y0, or
// GAL_INF when none.
static f32 gal_nextfloatbottom_(gal_bfc *F, f32 y0, f32 y1)
{
    f32 best = GAL_INF;
    if (!F) return best;
    if (y1 <= y0) y1 = y0 + 0.001f;
    for (i32 i = gal_fstart_(F, y0); i < F->n; i++) {
        struct gal_flt const *f = &F->f[i];
        if (f->y1 <= y0 || f->y0 >= y1) continue;
        if (f->y1 > y0 && f->y1 < best) best = f->y1;
    }
    return best;
}

// The y below the floats a clear value clears.
static f32 gal_clearance_(gal_bfc const *F, i32 clear)
{
    f32 y = -GAL_INF;
    if (!F || !F->n || clear == GAL_CLEAR_NONE) return y;
    if (clear == GAL_CLEAR_BOTH || clear == GAL_CLEAR_LEFT) if (F->maxbot[0] > y) y = F->maxbot[0];
    if (clear == GAL_CLEAR_BOTH || clear == GAL_CLEAR_RIGHT) if (F->maxbot[1] > y) y = F->maxbot[1];
    return y;
}

// Place a float's margin box (w, h) at or below y in [cl, cr); returns
// its top left in BFC coordinates.
static void gal_placefloat_(gal_L *L, gal_bfc *F, f32 w, f32 h, b32 right, f32 y, f32 cl, f32 cr, f32 *ox, f32 *oy)
{
    if (y < F->lasttop) y = F->lasttop;
    for (i32 guard = 0; guard < 100000; guard++) {
        f32 l, r;
        gal_band_(F, y, y + (h > 0 ? h : 0.001f), cl, cr, &l, &r);
        // fits, or nothing is in the way (a float wider than the container
        // goes where there are no floats)
        b32 any = l > cl || r < cr;
        if (r - l >= w - 0.001f || !any) {
            *ox = right ? r - w : l;
            *oy = y;
            break;
        }
        f32 nb = gal_nextfloatbottom_(F, y, y + (h > 0 ? h : 0.001f));
        if (nb >= GAL_INF) { *ox = right ? r - w : l; *oy = y; break; }
        y = nb;
    }
    struct gal_flt *f = PUSH(L->t, F->f, F->n, F->cap);
    f->x0 = *ox; f->y0 = *oy; f->x1 = *ox + w; f->y1 = *oy + h;
    f->right = (u8)right;
    F->lasttop = *oy;
    if (F->n == 1) F->maxbot[0] = F->maxbot[1] = -GAL_INF;
    if (f->y1 > F->maxbot[right ? 1 : 0]) F->maxbot[right ? 1 : 0] = f->y1;
}

// ---- sizes ----

static f32 gal_lenpx_(gal_len const *l, f32 basis)
{
    if (l->kind == GAL_L_LEN) return l->px + (l->haspct ? l->pct * (basis > 0 && basis < GAL_INF ? basis : 0) / 100 : 0);
    if (l->kind == GAL_L_CALC) return gal_len_resolve(l, basis > 0 && basis < GAL_INF ? basis : 0, 0);
    return 0;
}

// Is a length definite against a basis (percentages need a definite one)?
static b32 gal_lendef_(gal_len const *l, f32 basis)
{
    if (l->kind == GAL_L_LEN) return !l->haspct || basis >= 0;
    if (l->kind == GAL_L_CALC) return basis >= 0;
    return 0;
}

// Resolve margins (auto as 0), borders and paddings into the box.
static void gal_edges_(gal_box *x, f32 cbw)
{
    gal_cstyle const *s = x->style;
    for (i32 q = 0; q < 4; q++) {
        x->margin[q] = s->margin[q].kind == GAL_L_AUTO ? 0 : gal_lenpx_(&s->margin[q], cbw);
        x->border[q] = s->border_width[q];
        x->padding[q] = gal_lenpx_(&s->padding[q], cbw);
        if (x->padding[q] < 0) x->padding[q] = 0;
    }
}

static f32 gal_pbh_(gal_box const *x) { return x->padding[1] + x->padding[3] + x->border[1] + x->border[3]; }
static f32 gal_pbv_(gal_box const *x) { return x->padding[0] + x->padding[2] + x->border[0] + x->border[2]; }

// A size property (width, min-width ...) as a border-box size, or -1 when
// it is auto or not definite. basis is the containing block size.
static f32 gal_boxsize_(gal_box const *x, gal_len const *l, f32 basis, b32 horiz)
{
    if (!gal_lendef_(l, basis)) return -1;
    f32 v = gal_lenpx_(l, basis);
    if (v < 0) v = 0;
    if (x->style->box_sizing == GAL_BOXSIZING_CONTENT_BOX) v += horiz ? gal_pbh_(x) : gal_pbv_(x);
    else { f32 pb = horiz ? gal_pbh_(x) : gal_pbv_(x); if (v < pb) v = pb; }
    return v;
}

static f32 gal_clampw_(gal_L *L, i32 b, f32 w, f32 cbw);
static f32 gal_clamph_(gal_box const *x, f32 h, f32 cbh);
static void gal_intrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc);

// A width property's border-box size, with the sizing keywords resolved:
// min-content, max-content, fit-content (against avail, the space for the
// margin box) and stretch. -1 for auto and for what is not definite.
static f32 gal_wsize_(gal_L *L, i32 b, gal_len const *l, f32 cbw, f32 avail)
{
    gal_box *x = &L->B[b];
    switch (l->kind) {
    case GAL_L_MIN_CONTENT: case GAL_L_MAX_CONTENT: case GAL_L_FIT_CONTENT: case GAL_L_STRETCH: {
        f32 mn, mx;
        gal_intrinsic_(L, b, &mn, &mx);
        if (L->X[b].hasintr & 1) { mn = L->X[b].cminc; mx = L->X[b].cmaxc; }
        f32 av = avail - x->margin[1] - x->margin[3];
        if (l->kind == GAL_L_MIN_CONTENT) return mn;
        if (l->kind == GAL_L_MAX_CONTENT) return mx;
        if (l->kind == GAL_L_STRETCH) return av > gal_pbh_(x) ? av : gal_pbh_(x);
        if (l->hasarg) {
            f32 cap = gal_len_resolve(l, cbw, 0) + (x->style->box_sizing == GAL_BOXSIZING_CONTENT_BOX ? gal_pbh_(x) : 0);
            if (av > cap) av = cap;
        }
        f32 w = mx < av ? mx : av;
        return w < mn ? mn : w;
    }
    }
    return gal_boxsize_(x, l, cbw, 1);
}

static void gal_intrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc);
static void gal_lbox_(gal_L *L, i32 b, gal_lc const *c);

// ---- the inline formatting context ----

// Collect the items of a block container's inline content, processing
// text into pieces on the way (white space collapses across boxes).
// Process the text of block container b's inline content, in order
// (white space collapses across its boxes). W's sink receives the pieces.
static void gal_ifctext_(gal_L *L, i32 b, gal_wsstate *W)
{
    gal_lb *X = &L->X[b];
    W->prevspace = 1;   // leading white space of a block collapses away
    W->prevword = 0;
    W->capnext = 1;
    for (i32 k = 0; k < X->nit; k++) {
        gal_iitem *it = &L->it[X->it + k];
        if (it->kind == GAL_II_TEXT) gal_textpieces_(L, it->box, W);
        else if (it->kind == GAL_II_ATOMIC || it->kind == GAL_II_BLOCK) { W->prevspace = it->kind == GAL_II_BLOCK; W->prevword = 0; }
        else if (it->kind == GAL_II_BR) { W->prevspace = 1; W->prevword = 0; }
    }
}

static void gal_ifcitems_(gal_L *L, i32 b)
{
    gal_lb *X = &L->X[b];
    X->it = L->nit;
    gal_wsstate W;
    gal_zero_(&W, (iz)sizeof(W));
    // iterative walk: descend into inline boxes
    i32 c = L->B[b].first;
    while (c >= 0) {
        gal_box *y = &L->B[c];
        i32 kind = -1;
        b32 descend = 0;
        if (y->kind == GAL_BOX_MARKER) {
            if (y->style && y->style->list_style_position == GAL_LISTPOS_INSIDE) kind = GAL_II_TEXT;
            else {
                // outside markers are laid out with the first line
                kind = -1;
            }
        } else if (y->flags & GAL_BF_ABS) kind = GAL_II_ABS;
        else if (y->flags & GAL_BF_FLOAT) kind = GAL_II_FLOAT;
        else if (y->kind == GAL_BOX_TEXT) kind = GAL_II_TEXT;
        else if (y->kind == GAL_BOX_BR) kind = GAL_II_BR;
        else if (y->kind == GAL_BOX_INLINE) { kind = GAL_II_OPEN; descend = 1; }
        else if (y->flags & GAL_BF_INLINE) kind = GAL_II_ATOMIC;
        else kind = GAL_II_BLOCK;   // block-level inside inline content
        (void)W;
        if (kind >= 0) {
            gal_iitem *it = PUSH(L->t, L->it, L->nit, L->cit);
            it->kind = (u8)kind;
            it->box = c;
        }
        if (descend && y->first >= 0) { c = y->first; continue; }
        if (descend) {
            gal_iitem *it = PUSH(L->t, L->it, L->nit, L->cit);
            it->kind = GAL_II_CLOSE;
            it->box = c;
        }
        // next: sibling, or close the inline boxes we leave
        while (c >= 0 && L->B[c].next < 0) {
            c = L->B[c].parent;
            if (c == b || c < 0) { c = -1; break; }
            gal_iitem *it = PUSH(L->t, L->it, L->nit, L->cit);
            it->kind = GAL_II_CLOSE;
            it->box = c;
        }
        if (c >= 0) c = L->B[c].next;
    }
    X->nit = L->nit - X->it;
}

// Font metrics of a box's style, cached on nothing (the host is asked).
static void gal_boxmetrics_(gal_L *L, gal_cstyle const *s, f32 *a, f32 *d, f32 *lh)
{
    // a small direct-mapped cache of the host's answers by (font, size)
    u32 h = ((u32)s->font * 2654435761u) ^ (u32)(s->font_size * 64);
    gal_mcache *e = &L->mcache[(h ^ h >> 13) & 63];
    gal_metrics m;
    if (e->valid && e->font == s->font && e->size == s->font_size) m = e->m;
    else {
        gal_zero_(&m, (iz)sizeof(m));
        gal_hostmetrics_(L->cx, s->font, s->font_size, &m);
        e->valid = 1;
        e->font = s->font;
        e->size = s->font_size;
        e->m = m;
    }
    *a = m.ascent;
    *d = m.descent;
    if (s->line_height.kind == GAL_L_LEN) *lh = s->line_height_isnum ? s->line_height_num * s->font_size : s->line_height.px;
    else *lh = m.ascent + m.descent + m.linegap;
}

// A position in the item stream: item k, piece p (text items).
typedef struct { i32 k, p; } gal_ipos;

// Inline-start and -end sizes (margin, border, padding) of an inline box.
static f32 gal_istart_(gal_box const *x) { return x->margin[3] + x->border[3] + x->padding[3]; }
static f32 gal_iend_(gal_box const *x) { return x->margin[1] + x->border[1] + x->padding[1]; }

// The height a block container b gives its children as a containing
// block: its content height when definite, else -1.
// Quirks mode: an auto-height <html>, and a <body> in it, fill the
// viewport (cbh: the space they are in); their least border-box height,
// or -1.
static f32 gal_quirkfill_(gal_L *L, i32 b, f32 cbh)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    if (L->d->mode != GAL_QUIRKS || cbh < 0 || (x->flags & (GAL_BF_ANON | GAL_BF_FLOAT | GAL_BF_ABS | GAL_BF_INLINE)) ||
        x->kind != GAL_BOX_BLOCK || s->height.kind != GAL_L_AUTO) return -1;
    gal_node const *n = &L->d->nodes[x->node];
    if (n->type != GAL_ELEMENT || n->ns != GAL_NS_HTML) return -1;
    if (n->name == GAL_A_body) {
        i32 p = x->parent;
        if (p < 0 || (L->B[p].flags & GAL_BF_ANON) || L->d->nodes[L->B[p].node].name != GAL_A_html) return -1;
    } else if (n->name != GAL_A_html || x->parent >= 0) return -1;
    f32 h = cbh - x->margin[0] - x->margin[2];
    return h > 0 ? h : 0;
}

// The containing block height a box gives its children (-1: auto). In
// quirks mode a percentage looks through auto-height blocks to the next
// definite height (the percentage height quirk).
static f32 gal_childcbh_(gal_L *L, i32 b, f32 cbh)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    // an anonymous block is skipped when resolving percentages (CSS 2.1 10.1)
    if ((x->flags & GAL_BF_ANON) && !(x->flags & GAL_BF_INLINE) && !L->X[b].hset) return cbh;
    f32 h0 = gal_boxsize_(x, &s->height, cbh, 0);
    if (h0 < 0 && !L->X[b].hset && s->aspect_ratio > 0 && !s->aspect_auto && !L->X[b].replaced && L->X[b].wset) {
        // a height from aspect-ratio and the width is definite (as the
        // box's own height is computed in gal_lbox2_)
        h0 = s->box_sizing == GAL_BOXSIZING_BORDER_BOX ? x->w / s->aspect_ratio
                                                        : (x->w - gal_pbh_(x)) / s->aspect_ratio + gal_pbv_(x);
        h0 = gal_clamph_(x, h0, cbh);
    }
    if (h0 >= 0) return h0 - gal_pbv_(x);
    if (L->X[b].hset) return x->h - gal_pbv_(x);
    if (L->d->mode != GAL_QUIRKS) return -1;
    f32 fill = gal_quirkfill_(L, b, cbh);
    if (fill >= 0) return fill - gal_pbv_(x) > 0 ? fill - gal_pbv_(x) : 0;
    if (x->kind == GAL_BOX_BLOCK && s->display == GAL_DISPLAY_BLOCK && s->height.kind == GAL_L_AUTO &&
        !(x->flags & (GAL_BF_FLOAT | GAL_BF_ABS | GAL_BF_INLINE))) return cbh;
    return -1;
}

// The margin-box width of an atomic inline (laid out on demand).
static f32 gal_atomicw_(gal_L *L, i32 b, f32 cbw, f32 cbh)
{
    gal_box *x = &L->B[b];
    gal_lc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.cbw = cbw;
    c.cbh = cbh;
    if (!(x->w > 0 || x->h > 0 || L->X[b].hasintr == 2)) {
        gal_lbox_(L, b, &c);
        L->X[b].hasintr = 2;   // laid out
    }
    return x->margin[3] + x->w + x->margin[1];
}

// Lay out a block container's inline content into line boxes starting at
// content-relative y; returns the content height used. bfc and (bx, by)
// place the container in its BFC for floats. cl, cr: content box x range
// relative to the container's border box.
typedef struct {
    gal_L *L;
    i32 b;               // the block container
    gal_lc const *c;
    f32 cl, cr;          // content box, container coordinates
    f32 y;               // the next line's top, container coordinates
    f32 firstbaseline, lastbaseline;
    i32 nlines;
    b32 first;           // the first line is next (text-indent, marker)
} gal_ifc;

// One inline box's vertical extent on a line, relative to the root
// baseline (negative up).
// nom: no metrics (the quirks-mode line height quirk: a box with no text
// and no vertical edges takes no room on the line).
typedef struct { i32 box; f32 base, top, bot; f32 ctop, cbot; i32 va; f32 lb, lt; u8 nom; } gal_vbox;

// Quirks and limited-quirks mode: an inline box (the root included)
// counts towards the line's height only once it holds text or a <br>, or
// it has borders or padding (Chromium's line height quirk).
static b32 gal_lhquirk_(gal_L *L, gal_box const *y)
{
    if (L->d->mode == GAL_NO_QUIRKS) return 0;
    if (!y || y->kind != GAL_BOX_INLINE) return 1;
    return !(y->border[0] || y->border[2] || y->padding[0] || y->padding[2] || y->border[3] || y->padding[3] || y->margin[3]);
}

static void gal_layoutline_(gal_ifc *I, gal_ipos s, gal_ipos e, f32 avl, f32 avr, b32 last, b32 forcedend,
                            i32 *openstk, i32 nopen);

// Advance over an item stream; returns 1 while items remain.
static b32 gal_ipos_ok_(gal_L *L, i32 b, gal_ipos p) { return p.k < L->X[b].nit; }

static gal_iitem *gal_iat_(gal_L *L, i32 b, i32 k) { return &L->it[L->X[b].it + k]; }

// Is anything on the line [s, e) that makes it a real line box (text,
// atomic inlines, inline boxes with edges, preserved space)?
static b32 gal_linehascontent_(gal_L *L, i32 b, gal_ipos s, gal_ipos e)
{
    for (i32 k = s.k; k <= e.k && k < L->X[b].nit; k++) {
        gal_iitem *it = gal_iat_(L, b, k);
        if (it->kind == GAL_II_TEXT) {
            gal_lb *X = &L->X[it->box];
            i32 p0 = k == s.k ? s.p : 0, p1 = k == e.k ? e.p : X->npc;
            for (i32 p = p0; p < p1; p++) {
                gal_piece *pc = &L->pc[X->pc + p];
                if (pc->kind == GAL_PK_WORD || pc->kind == GAL_PK_TAB || (pc->kind == GAL_PK_SPACE && !pc->hang)) return 1;
            }
        } else if (it->kind == GAL_II_ATOMIC || it->kind == GAL_II_BR || it->kind == GAL_II_BLOCK) {
            if (k < e.k || (k == e.k && e.p > 0)) return 1;
        } else if (it->kind == GAL_II_OPEN || it->kind == GAL_II_CLOSE) {
            gal_box *x = &L->B[it->box];
            if (k < e.k && (x->margin[1] + x->margin[3] + x->padding[1] + x->padding[3] + x->border[1] + x->border[3] != 0)) return 1;
        }
    }
    return 0;
}

// Lay out the inline content of block container b.
// ---- text-wrap-style: balance and pretty ----
// As Blink's ScoreLineBreaker (Knuth-Plass scores as Android's Minikin):
// a paragraph's break candidates, laid out as one long line, and the
// break points of the best score for the same number of lines as the
// greedy breaking gives.

typedef struct {
    gal_ipos at;     // the position the next line would start at
    f32 nobrk;       // the paragraph's width up to there, spaces included
    f32 ifbrk;       // up to the content before it (trailing spaces hang)
} gal_wcand;

#define GAL_WRAP_MAXC 256
#define GAL_WRAP_EPS (1.0f / 64)   // LayoutUnit's epsilon, as Blink fits

// The break candidates from pos to the paragraph's end (a forced break or
// the end of the content), with sentinels at both ends; 0 when the
// paragraph has floats, blocks or tabs (not optimised) or no room. *ended:
// the scan reached the end (else it stopped after `limit` of width).
static i32 gal_wrapcands_(gal_L *L, i32 b, gal_ipos pos, f32 cw, f32 cbh, f32 limit, gal_wcand *cd, b32 *ended)
{
    i32 n = 0;
    f32 w = 0, wc = 0;
    b32 any = 0;
    i32 openk = -1;   // the first of the OPEN items just before p
    f32 openw = 0;
    gal_ipos p = pos;
    *ended = 0;
    cd[n].at = pos; cd[n].nobrk = cd[n].ifbrk = 0; n++;
    while (gal_ipos_ok_(L, b, p)) {
        if (w > limit || n >= GAL_WRAP_MAXC - 1) goto out;
        gal_iitem *it = gal_iat_(L, b, p.k);
        if (it->kind == GAL_II_TEXT) {
            gal_lb *TX = &L->X[it->box];
            if (p.p >= TX->npc) { p.k++; p.p = 0; continue; }
            gal_piece *pc = &L->pc[TX->pc + p.p];
            if (pc->kind == GAL_PK_BREAK) { *ended = 1; goto out; }
            if (pc->kind == GAL_PK_TAB) return 0;
            if (!any && pc->kind == GAL_PK_SPACE && pc->hang) { p.p++; continue; }
            if (pc->brk && any) {
                gal_wcand *k = &cd[n++];
                if (p.p == 0 && openk >= 0) { k->at.k = openk; k->at.p = 0; k->nobrk = openw; }
                else { k->at = p; k->nobrk = w; }
                k->ifbrk = wc;
            }
            w += pc->w;
            if (!(pc->kind == GAL_PK_SPACE && pc->hang)) { wc = w; any = 1; }
            openk = -1;
            p.p++;
            continue;
        }
        if (it->kind == GAL_II_OPEN) {
            if (openk < 0) { openk = p.k; openw = w; }
            f32 e = gal_istart_(&L->B[it->box]);
            w += e;
            if (e != 0) { wc = w; any = 1; }
        } else if (it->kind == GAL_II_CLOSE) {
            f32 e = gal_iend_(&L->B[it->box]);
            w += e;
            if (e != 0) { wc = w; any = 1; }
            openk = -1;
        } else if (it->kind == GAL_II_ATOMIC) {
            b32 wrap = L->B[L->B[it->box].parent].style->text_wrap != GAL_TEXTWRAP_NOWRAP;
            f32 aw = gal_atomicw_(L, it->box, cw, cbh);
            if (any && wrap && !(n > 1 && cd[n - 1].at.k == p.k && cd[n - 1].at.p == 0)) {
                gal_wcand *k = &cd[n++];
                k->at = p; k->nobrk = w; k->ifbrk = wc;
            }
            w += aw;
            wc = w;
            any = 1;
            openk = -1;
            if (wrap && n < GAL_WRAP_MAXC - 1) {
                gal_wcand *k = &cd[n++];
                k->at.k = p.k + 1; k->at.p = 0; k->nobrk = w; k->ifbrk = wc;
            }
        } else if (it->kind == GAL_II_BR) {
            *ended = 1;
            goto out;
        } else if (it->kind == GAL_II_FLOAT || it->kind == GAL_II_BLOCK) return 0;
        p.k++; p.p = 0;
    }
    *ended = 1;
out:
    // a candidate after an atomic at the paragraph's end is no break
    if (n > 1 && cd[n - 1].at.k == p.k && cd[n - 1].at.p == p.p) n--;
    if (!*ended && n > 1) n--;   // the scan's end is no break point
    cd[n].at = p; cd[n].nobrk = w; cd[n].ifbrk = wc; n++;
    return n;
}

// Greedy breaking of candidates: the last candidate of each line into br
// (ending with n - 1); returns the line count, or max + 1 when more.
static i32 gal_wrapgreedy_(gal_wcand const *cd, i32 n, f32 av0, f32 av, i32 *br, i32 max)
{
    i32 i = 0, nl = 0;
    for (;;) {
        f32 a = (nl == 0 ? av0 : av) + GAL_WRAP_EPS;
        if (cd[n - 1].ifbrk - cd[i].nobrk <= a) { br[nl++] = n - 1; return nl; }
        i32 j = i + 1;
        while (j + 1 < n - 1 && cd[j + 1].ifbrk - cd[i].nobrk <= a) j++;
        if (nl >= max) return max + 1;
        br[nl++] = j;
        i = j;
    }
}

// Blink's ComputeScores and ComputeBreakPoints; the line count, the break
// indices in br.
static i32 gal_wrapscore_(gal_L *L, gal_wcand const *cd, i32 n, f32 av0, f32 av, f32 fs, b32 balance, b32 justify, i32 *br, i32 max)
{
    gal_mark mk = gal_scratchmark_(L);
    f32 *pen = (f32 *)gal_scratch_(L, (iz)sizeof(f32) * n);
    f32 *sc = (f32 *)gal_scratch_(L, (iz)sizeof(f32) * n);
    i32 *prev = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * n);
    i32 *li = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * n);
    for (i32 q = 0; q < n; q++) pen[q] = 0;
    if (n >= 4) pen[n - 2] += 10000;   // typographic orphans (no hyphens here)
    f32 wf = av * fs;
    f32 linepen = justify ? 0 : wf * 2 * 2;
    f32 const inf = 3.4e38f, overfull = 1e12f;
    sc[0] = 0; prev[0] = 0; li[0] = 0;
    i32 active = 0;
    for (i32 end = 1; end < n; end++) {
        b32 last = end == n - 1;
        f32 best = inf;
        i32 bestprev = 0;
        i32 lastli = li[active];
        f32 a = (lastli == 0 ? av0 : av) + GAL_WRAP_EPS;
        f32 startedge = cd[end].ifbrk - a, besthope = 0;
        for (i32 st = active; st < end; st++) {
            if (li[st] != lastli) {
                lastli = li[st];
                f32 na = (lastli == 0 ? av0 : av) + GAL_WRAP_EPS;
                if (na != a) { a = na; startedge = cd[end].ifbrk - a; besthope = 0; }
            }
            if (sc[st] + besthope >= best) continue;
            f32 delta = cd[st].nobrk - startedge;
            f32 ws = 0, extra = 0;
            if ((last || !justify) && delta < 0) ws = overfull;
            else if (last && !balance) extra = 4.0f * pen[st];
            else if (delta < 0) ws = overfull;
            else ws = delta * delta;
            if (delta < 0) active = st + 1;
            else besthope = ws;
            f32 score = sc[st] + ws + extra;
            if (score <= best) { best = score; bestprev = st; }
        }
        sc[end] = best + pen[end] + linepen;
        prev[end] = bestprev;
        li[end] = li[bestprev] + 1;
    }
    i32 nl = li[n - 1];
    if (nl <= max) {
        i32 q = nl;
        for (i32 i = n - 1; i > 0 && q > 0; i = prev[i]) br[--q] = i;
    }
    gal_scratchreset_(L, mk);
    return nl;
}

// Plan the break positions of the coming lines for text-wrap-style; the
// count of planned line ends (the paragraph's last is left to the line
// breaker), 0 for none. *susp: the paragraph's end was reached (decided).
static i32 gal_wrapplan_(gal_L *L, i32 b, gal_lc const *c, gal_ipos pos, f32 av0, f32 av, b32 balance, gal_ipos *plan, gal_ipos *pend)
{
    gal_box *x = &L->B[b];
    i32 max = balance ? 6 : 4;
    gal_mark mk = gal_scratchmark_(L);
    gal_wcand *cd = (gal_wcand *)gal_scratch_(L, (iz)sizeof(gal_wcand) * GAL_WRAP_MAXC);
    b32 ended;
    f32 cw = x->w - gal_pbh_(x);
    i32 n = gal_wrapcands_(L, b, pos, cw, gal_childcbh_(L, b, c->cbh), (f32)(2 * max + 3) * (av > 1 ? av : 1), cd, &ended);
    i32 np = 0;
    pend->k = -1;
    if (n < 2 || av <= 0) goto done;
    if (ended) *pend = cd[n - 1].at;
    i32 gbr[8], obr[8];
    i32 ng = ended ? gal_wrapgreedy_(cd, n, av0, av, gbr, max) : max + 1;
    if (ng > max || ng <= 1) goto done;
    if (!balance) {
        // only when the last line is short and one word (Blink's
        // ShouldOptimize)
        i32 ls = ng >= 2 ? gbr[ng - 2] : 0;
        f32 lw = cd[n - 1].ifbrk - cd[ls].nobrk;
        if (!(lw < av / 3 && ls == n - 2)) goto done;
    }
    b32 just = x->style->text_align == GAL_TEXTALIGN_JUSTIFY;
    i32 no = n >= 5 ? gal_wrapscore_(L, cd, n, av0, av, x->style->font_size, balance, just, obr, max) : 0;
    if (no == ng) {
        for (i32 q = 0; q + 1 < no; q++) plan[np++] = cd[obr[q]].at;
    } else if (balance) {
        // Blink's fallback: bisect the narrowest width (in 1/64 px) that
        // keeps the line count, the whole block one paragraph
        if (!(ended && !gal_ipos_ok_(L, b, cd[n - 1].at))) goto done;
        f32 sum = 0;
        for (i32 q = 0, st = 0; q < ng; st = gbr[q], q++) sum += cd[gbr[q]].ifbrk - cd[st].nobrk;
        i32 up = (i32)(av * 64), lo = (i32)(sum / (f32)ng * 0.8f * 64 + 0.5f);
        while (lo + 64 < up) {
            i32 mid = (up + lo) / 2;
            f32 m = (f32)mid / 64;
            i32 t[8];
            if (gal_wrapgreedy_(cd, n, m - (av - av0), m, t, ng) <= ng) up = mid;
            else lo = mid;
        }
        f32 m = (f32)up / 64;
        i32 t[8];
        i32 nt = gal_wrapgreedy_(cd, n, m - (av - av0), m, t, ng);
        if (nt <= ng)
            for (i32 q = 0; q + 1 < nt; q++) plan[np++] = cd[t[q]].at;
    }
done:
    gal_scratchreset_(L, mk);
    return np;
}

static void gal_lifc_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_ifc I;
    gal_zero_(&I, (iz)sizeof(I));
    I.L = L;
    I.b = b;
    I.c = c;
    I.cl = x->border[3] + x->padding[3];
    I.cr = x->w - x->border[1] - x->padding[1];
    I.y = x->border[0] + x->padding[0];
    I.firstbaseline = I.lastbaseline = -1;
    I.first = 1;
    x->line = L->nln;
    i32 run0 = L->nrn, frag0 = L->nfr;
    f32 y0 = I.y;
    f32 cw = I.cr - I.cl;
    f32 indent = gal_lenpx_(&x->style->text_indent, cw);
    // inline boxes: resolve their edges (percentages against the container)
    for (i32 k = 0; k < X->nit; k++) {
        gal_iitem *it = gal_iat_(L, b, k);
        if (it->kind == GAL_II_OPEN) {
            gal_box *y = &L->B[it->box];
            gal_edges_(y, cw);
            y->frag = -1;
        } else if (it->kind == GAL_II_FLOAT) {
            // floats are laid out and placed afresh in every layout of the
            // context (flex and grid lay their items out more than once)
            L->X[it->box].hasintr &= (u8)~12;
            L->B[it->box].w = L->B[it->box].h = 0;
        }
    }
    // the open inline boxes at each line's start, and a copy for breaking;
    // in the scratch arena (nested inline blocks would otherwise need deep
    // stacks)
    gal_mark smark = gal_scratchmark_(L);
    i32 *openstk = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * GAL_MAX_DEPTH);
    i32 *openst2 = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * GAL_MAX_DEPTH);
    i32 nopen = 0;
    gal_ipos pos = {0, 0};
    gal_bfc *F = c->bfc;
    // text-wrap-style: planned line ends (balance: the first paragraph;
    // pretty: a paragraph's last lines), and the end of the paragraph
    // already decided on
    gal_ipos plan[8], psusp = {-1, -1};
    i32 nplan = 0, iplan = 0;
    u8 tws = x->style->text_wrap != GAL_TEXTWRAP_NOWRAP ? x->style->text_wrap_style : (u8)GAL_TEXTWRAPSTYLE_AUTO;
    b32 firstline = 1;
    while (gal_ipos_ok_(L, b, pos)) {
        // the band for this line (a first guess of its height: the strut)
        f32 a, d, lh;
        gal_boxmetrics_(L, x->style, &a, &d, &lh);
        f32 guessh = lh > 0 ? lh : a + d;
        f32 avl, avr;
        gal_band_(F, c->by + I.y, c->by + I.y + guessh, c->bx + I.cl, c->bx + I.cr, &avl, &avr);
        avl -= c->bx;
        avr -= c->bx;
        f32 startx = avl + (I.first ? indent : 0);
        f32 avail = avr - startx;
        if (iplan >= nplan && (tws == GAL_TEXTWRAPSTYLE_PRETTY || (tws == GAL_TEXTWRAPSTYLE_BALANCE && firstline)) &&
            !(pos.k < psusp.k || (pos.k == psusp.k && pos.p < psusp.p))) {
            // only at the full width (floats beside or below: not done)
            f32 fl, fr;
            gal_band_(F, c->by + I.y, c->by + I.y + GAL_INF, c->bx + I.cl, c->bx + I.cr, &fl, &fr);
            nplan = iplan = 0;
            if (fl <= c->bx + I.cl && fr >= c->bx + I.cr) {
                gal_ipos pe;
                f32 av = I.cr - I.cl;
                nplan = gal_wrapplan_(L, b, c, pos, av - (I.first ? indent : 0), av, tws == GAL_TEXTWRAPSTYLE_BALANCE, plan, &pe);
                if (pe.k >= 0) psusp = pe;
            }
        }
        firstline = 0;
        // find the end of the line
        i32 pendf[64], npend = 0;   // floats that wait for the next line
        gal_ipos s = pos, brk = {-1, -1};
        f32 w = 0, wbrk = 0, wnohang = 0;
        b32 any = 0, forced = 0;
        i32 nopen0 = nopen;
        for (i32 q = 0; q < nopen; q++) openst2[q] = openstk[q];
        i32 nopen2 = nopen;
        gal_ipos p = pos;
        b32 blockline = 0;
        i32 blockk = -1;
        f32 tallest = guessh;   // the strut, or the tallest atomic's margin box
        while (gal_ipos_ok_(L, b, p)) {
            if (iplan < nplan && any && p.k == plan[iplan].k && p.p == plan[iplan].p) {
                // a planned line end (text-wrap-style)
                brk = p;
                wbrk = wnohang;
                break;
            }
            gal_iitem *it = gal_iat_(L, b, p.k);
            if (it->kind == GAL_II_TEXT) {
                gal_lb *TX = &L->X[it->box];
                if (p.p >= TX->npc) { p.k++; p.p = 0; continue; }
                gal_piece *pc = &L->pc[TX->pc + p.p];
                if (pc->kind == GAL_PK_BREAK) { p.p++; forced = 1; break; }
                if (!any && pc->kind == GAL_PK_SPACE && pc->hang) { p.p++; if (p.k == s.k) s = p; continue; }
                if (pc->brk && any) {
                    // a break before an inline box's first word goes before
                    // its start (the box begins on the next line)
                    brk = p;
                    wbrk = wnohang;
                    if (p.p == 0) {
                        f32 ew = 0;
                        while (brk.k > s.k && gal_iat_(L, b, brk.k - 1)->kind == GAL_II_OPEN) {
                            brk.k--;
                            ew += gal_istart_(&L->B[gal_iat_(L, b, brk.k)->box]);
                        }
                        if (brk.k != p.k) { brk.p = 0; wbrk = wnohang - ew; }
                    }
                }
                f32 pw = pc->w;
                if (pc->kind == GAL_PK_TAB) {
                    gal_cstyle const *ts = L->B[it->box].style;
                    f32 sp = ts->font_size;   // the space advance (Ahem: 1em)
                    {
                        gal_str one = {" ", 1};
                        f32 sw;
                        gal_hostmeasure_(L->cx, ts->font, ts->font_size, &one, 1, &sw);
                        sp = sw + ts->letter_spacing + ts->word_spacing;
                    }
                    f32 tab = ts->tab_size_isnum ? ts->tab_size * sp : ts->tab_size;
                    if (tab > 0) {
                        f32 at = startx + w - avl;
                        f32 next = ((f32)(i32)(at / tab) + 1) * tab;
                        if (next - at < sp / 2) next += tab;
                        pw = next - at;
                    }
                    pc->w = pw;
                }
                if (pc->kind == GAL_PK_WORD && w + pw > avail + 0.01f && any && brk.k >= 0) break;
                if (pc->kind == GAL_PK_WORD && w + pw > avail + 0.01f && !any) {
                    // a word wider than the line: it overflows, unless
                    // overflow-wrap lets it break anywhere
                    gal_cstyle const *ts = L->B[it->box].style;
                    if (ts->overflow_wrap != GAL_OVERFLOWWRAP_NORMAL || ts->word_break == GAL_WORDBREAK_BREAK_WORD) {
                        // keep what fits (at least one code point)
                        gal_str tx = gal_pctext_(L, it->box, pc);
                        iz cut = 0, i2 = 0;
                        f32 acc = 0;
                        while (i2 < tx.len) {
                            iz j2 = i2;
                            gal_utf8_((u8 const *)tx.data, tx.len, &j2);
                            gal_str one = {tx.data + i2, j2 - i2};
                            f32 cwid;
                            gal_hostmeasure_(L->cx, ts->font, ts->font_size, &one, 1, &cwid);
                            cwid += ts->letter_spacing;
                            if (cut && wnohang + acc + cwid > avail + 0.01f) break;
                            acc += cwid;
                            i2 = j2;
                            cut = i2;
                        }
                        if (cut < tx.len) {
                            // split the piece in two
                            gal_piece rest = *pc;
                            i32 at = TX->pc + p.p;
                            pc->len = (i32)cut;
                            pc->w = acc;
                            i32 scut = pc->slen > (i32)cut ? (i32)cut : pc->slen;
                            pc->slen = scut;
                            rest.off += (i32)cut;
                            rest.len -= (i32)cut;
                            rest.soff += scut;
                            rest.slen -= scut;
                            rest.w = rest.w - acc;
                            if (rest.w < 0) rest.w = 0;
                            rest.brk = GAL_BRK_ALLOW;
                            // insert rest after pc: pieces are per box, so
                            // move the box's later pieces up by one
                            GROW(L->t, L->pc, L->cpc, L->npc + 1);
                            gal_move_(&L->pc[at + 2], &L->pc[at + 1], (iz)(L->npc - at - 1) * (iz)sizeof(gal_piece));
                            L->npc++;
                            L->pc[at + 1] = rest;
                            // boxes after this one shift their first piece
                            for (i32 q = 0; q < L->nb; q++) if (L->X[q].pc > at && L->B[q].kind != GAL_BOX_BLOCK) L->X[q].pc++;
                            TX->npc++;
                            pc = &L->pc[at];
                        }
                    }
                }
                w += pw;
                if (!(pc->kind == GAL_PK_SPACE && pc->hang)) wnohang = w;
                if (pc->kind == GAL_PK_WORD || pc->kind == GAL_PK_TAB || !pc->hang) any = 1;
                p.p++;
                continue;
            }
            if (it->kind == GAL_II_OPEN) {
                gal_box *y = &L->B[it->box];
                w += gal_istart_(y);
                wnohang = w;
                if (gal_istart_(y) != 0) any = 1;
                if (nopen2 < GAL_MAX_DEPTH) openst2[nopen2++] = it->box;
                p.k++; p.p = 0;
                continue;
            }
            if (it->kind == GAL_II_CLOSE) {
                gal_box *y = &L->B[it->box];
                w += gal_iend_(y);
                wnohang = w;
                if (gal_iend_(y) != 0) any = 1;
                if (nopen2) nopen2--;
                p.k++; p.p = 0;
                continue;
            }
            if (it->kind == GAL_II_ATOMIC) {
                f32 aw = gal_atomicw_(L, it->box, cw, gal_childcbh_(L, b, c->cbh));
                gal_cstyle const *ps = L->B[L->B[it->box].parent].style;
                b32 wrap = ps->text_wrap != GAL_TEXTWRAP_NOWRAP;
                if (any && wrap) { brk = p; wbrk = wnohang; }
                if (any && wrap && wnohang + aw > avail + 0.01f) break;
                w += aw;
                wnohang = w;
                any = 1;
                {
                    gal_box const *ab = &L->B[it->box];
                    f32 ah = ab->margin[0] + ab->h + ab->margin[2];
                    if (ah > tallest) tallest = ah;
                }
                p.k++; p.p = 0;
                if (wrap) { brk = p; wbrk = wnohang; }
                continue;
            }
            if (it->kind == GAL_II_BR) {
                p.k++; p.p = 0;
                forced = 1;
                any = 1;
                // inline boxes closing right after the break end on this
                // line (Blink), not with an empty fragment on the next
                while (gal_ipos_ok_(L, b, p) && gal_iat_(L, b, p.k)->kind == GAL_II_CLOSE) {
                    if (nopen2) nopen2--;
                    p.k++;
                }
                break;
            }
            if (it->kind == GAL_II_FLOAT) {
                // place it now if it fits on this line, else after the line
                i32 fb = it->box;
                gal_box *fx = &L->B[fb];
                if (!fx->w && !fx->h && !(L->X[fb].hasintr & 4)) {
                    gal_lc fc;
                    gal_zero_(&fc, (iz)sizeof(fc));
                    fc.cbw = cw;
                    fc.cbh = gal_childcbh_(L, b, c->cbh);
                    gal_lbox_(L, fb, &fc);
                    L->X[fb].hasintr |= 4;
                }
                f32 fw = fx->margin[3] + fx->w + fx->margin[1], fh = fx->margin[0] + fx->h + fx->margin[2];
                b32 fits = !any || wnohang + fw <= avail + 0.01f;
                f32 fy = fits ? I.y : -1;
                if (!fits && !(L->X[fb].hasintr & 8) && npend < 64) pendf[npend++] = fb;
                if (!(L->X[fb].hasintr & 8)) {
                    if (fits) {
                        f32 ox, oy;
                        f32 cl0 = c->bx + I.cl, cr0 = c->bx + I.cr;
                        f32 clr = gal_clearance_(F, fx->style->clear);
                        f32 yy = c->by + fy;
                        if (clr > yy) yy = clr;
                        gal_placefloat_(L, F, fw, fh, fx->style->float_ == GAL_FLOAT_RIGHT, yy, cl0, cr0, &ox, &oy);
                        fx->x = ox - c->bx + fx->margin[3];
                        fx->y = oy - c->by + fx->margin[0];
                        L->X[fb].hasintr |= 8;
                        // the line's band shrinks
                        gal_band_(F, c->by + I.y, c->by + I.y + guessh, c->bx + I.cl, c->bx + I.cr, &avl, &avr);
                        avl -= c->bx;
                        avr -= c->bx;
                        f32 nstart = avl + (I.first ? indent : 0);
                        avail = avr - nstart;
                        startx = nstart;
                    }
                }
                p.k++; p.p = 0;
                continue;
            }
            if (it->kind == GAL_II_ABS) {
                // the static position: where it would be on this line
                gal_box *ax = &L->B[it->box];
                L->X[it->box].sx = startx + w;
                L->X[it->box].sy = I.y;
                L->X[it->box].srel = b;
                (void)ax;
                p.k++; p.p = 0;
                continue;
            }
            if (it->kind == GAL_II_BLOCK) {
                if (any) break;   // ends the current line first
                blockline = 1;
                blockk = p.k;
                p.k++; p.p = 0;
                break;
            }
        }
        if (blockline) {
            // a block-level box inside inline content: on its own, full width
            // (the line may start at inline boxes opened before it)
            i32 bb = gal_iat_(L, b, blockk)->box;
            gal_box *bx = &L->B[bb];
            gal_lc bc;
            gal_zero_(&bc, (iz)sizeof(bc));
            bc.cbw = cw;
            bc.cbh = gal_childcbh_(L, b, c->cbh);   // (its anonymous wrapper is skipped)
            bc.bfc = F;
            gal_edges_(bx, cw);
            bx->x = I.cl + bx->margin[3];
            bx->y = I.y + bx->margin[0];
            bc.bx = c->bx + bx->x;
            bc.by = c->by + bx->y;
            gal_lbox_(L, bb, &bc);
            I.y = bx->y + bx->h + bx->margin[2];
            // the inline boxes open around it span it
            L->X[bb].relto = b;
            for (i32 q = 0; q < nopen2; q++) openstk[q] = openst2[q];
            nopen = nopen2;
            pos = p;
            I.first = 0;
            continue;
        }
        gal_ipos e = p;
        b32 atend = !gal_ipos_ok_(L, b, p);
        b32 rewind = !forced && !atend && brk.k >= 0 && (p.k != brk.k || p.p != brk.p);
        if (F && F->n && any) {
            // beside floats the line must fit its band over its whole
            // height; else it moves down to where floats end (Chromium:
            // the next layout opportunity), a wide word or atomic too
            f32 need = rewind ? wbrk : wnohang;
            f32 l2, r2;
            gal_band_(F, c->by + I.y, c->by + I.y + tallest, c->bx + I.cl, c->bx + I.cr, &l2, &r2);
            l2 -= c->bx;
            r2 -= c->bx;
            f32 st2 = l2 + (I.first ? indent : 0);
            if ((l2 > I.cl + 0.01f || r2 < I.cr - 0.01f) && need > r2 - st2 + 0.01f) {
                f32 nb = gal_nextfloatbottom_(F, c->by + I.y, c->by + I.y + tallest);
                if (nb < GAL_INF && nb - c->by > I.y) {
                    I.y = nb - c->by;
                    continue;
                }
            }
            startx = st2;
            avr = r2;
        }
        if (rewind) {
            // break at the last opportunity: rewind the open stack
            e = brk;
            w = wbrk;
            nopen2 = nopen0;
            for (i32 q = 0; q < nopen0; q++) openst2[q] = openstk[q];
            for (i32 k = s.k; k < e.k; k++) {
                gal_iitem *it = gal_iat_(L, b, k);
                if (it->kind == GAL_II_OPEN && nopen2 < GAL_MAX_DEPTH) openst2[nopen2++] = it->box;
                else if (it->kind == GAL_II_CLOSE && nopen2) nopen2--;
            }
        }
        (void)w;
        b32 last = !gal_ipos_ok_(L, b, e) || forced;
        // a line with nothing but collapsed space and empty inlines takes
        // no height (but still carries floats and static positions)
        if (gal_linehascontent_(L, b, s, e) || forced) {
            gal_layoutline_(&I, s, e, startx, avr, last && !forced ? 1 : forced ? 2 : 0, forced, openstk, nopen);
        } else {
            gal_layoutline_(&I, s, e, startx, avr, 3, 0, openstk, nopen);   // empty: fragments only
        }
        for (i32 q = 0; q < nopen2; q++) openstk[q] = openst2[q];
        nopen = nopen2;
        if (iplan < nplan) {
            if (e.k == plan[iplan].k && e.p == plan[iplan].p) iplan++;
            else nplan = iplan = 0;   // the line breaker went its own way
        }
        // floats that did not fit on this line go below it (only those
        // before the break: later ones are met again on the next line)
        for (i32 q = 0; q < npend; q++) {
            i32 fb = pendf[q];
            b32 before = 0;
            for (i32 k = s.k; k < e.k && !before; k++) before = gal_iat_(L, b, k)->box == fb;
            if (!before || (L->X[fb].hasintr & 8)) continue;
            gal_box *fx = &L->B[fb];
            f32 fw = fx->margin[3] + fx->w + fx->margin[1], fh = fx->margin[0] + fx->h + fx->margin[2];
            f32 ox, oy, yy = c->by + I.y, clr = gal_clearance_(F, fx->style->clear);
            if (clr > yy) yy = clr;
            gal_placefloat_(L, F, fw, fh, fx->style->float_ == GAL_FLOAT_RIGHT, yy, c->bx + I.cl, c->bx + I.cr, &ox, &oy);
            fx->x = ox - c->bx + fx->margin[3];
            fx->y = oy - c->by + fx->margin[0];
            L->X[fb].hasintr |= 8;
        }
        pos = e;
        // a line that ended at a float that did not fit: move below it
        if (!(pos.k > s.k || pos.p > s.p)) {
            // no progress: skip one item to guarantee termination
            if (gal_iat_(L, b, pos.k)->kind == GAL_II_TEXT) pos.p++;
            else { pos.k++; pos.p = 0; }
        }
    }
    // floats that did not fit anywhere on a line yet
    for (i32 k = 0; k < X->nit; k++) {
        gal_iitem *it = gal_iat_(L, b, k);
        if (it->kind != GAL_II_FLOAT || (L->X[it->box].hasintr & 8)) continue;
        gal_box *fx = &L->B[it->box];
        f32 fw = fx->margin[3] + fx->w + fx->margin[1], fh = fx->margin[0] + fx->h + fx->margin[2];
        f32 ox, oy;
        f32 yy = c->by + I.y, clr = gal_clearance_(F, fx->style->clear);
        if (clr > yy) yy = clr;
        gal_placefloat_(L, F, fw, fh, fx->style->float_ == GAL_FLOAT_RIGHT, yy, c->bx + I.cl, c->bx + I.cr, &ox, &oy);
        fx->x = ox - c->bx + fx->margin[3];
        fx->y = oy - c->by + fx->margin[0];
        L->X[it->box].hasintr |= 8;
    }
    gal_scratchreset_(L, smark);
    x->nlines = L->nln - x->line;
    x->baseline = I.firstbaseline;
    X->run0 = run0; X->run1 = L->nrn; X->frag0 = frag0; X->frag1 = L->nfr;
    L->X[b].lastbase = I.lastbaseline;   // the last baseline (inline-block alignment)
    *contenth = I.y - y0;
}

// The vertical shift of vertical-align for a box in a parent inline box:
// how far its baseline is below the parent's (CSS 2.1 10.8.1, with the
// sub and super shifts Blink uses).
static f32 gal_vshift_(gal_L *L, gal_cstyle const *s, gal_cstyle const *ps, f32 a, f32 d, f32 lh)
{
    f32 pa, pd, plh;
    switch (s->vertical_align) {
    case GAL_VALIGN_SUB: return ps->font_size / 5 + 1;
    case GAL_VALIGN_SUPER: return -(ps->font_size / 3 + 1);
    case GAL_VALIGN_TEXT_TOP:
        gal_boxmetrics_(L, ps, &pa, &pd, &plh);
        return -pa + a;
    case GAL_VALIGN_TEXT_BOTTOM:
        gal_boxmetrics_(L, ps, &pa, &pd, &plh);
        return pd - d;
    case GAL_VALIGN_MIDDLE: {
        gal_metrics m;
        gal_zero_(&m, (iz)sizeof(m));
        gal_hostmetrics_(L->cx, ps->font, ps->font_size, &m);
        // the box's middle at the parent's baseline + x-height/2
        return -m.xheight / 2 + (a - d) / 2;
    }
    case GAL_VALIGN_LENGTH:
        return -gal_lenpx_(&s->vertical_align_len, lh);
    }
    (void)d;
    return 0;
}

// Lay out one line: items [s, e). startx and avr bound the line (container
// coordinates); mode 1: the last line, 2: ends at a forced break, 3: an
// empty line (no line box). openstk: inline boxes open at the start.
// The leading above the glyphs: half the leading, floored to whole pixels
// as Chromium does (the rest goes below).
static f32 gal_halflead_(f32 lead)
{
    return (f32)gal_floor_(lead / 2);
}

static void gal_layoutline_(gal_ifc *I, gal_ipos s, gal_ipos e, f32 startx, f32 avr, b32 mode, b32 forcedend,
                            i32 *openstk, i32 nopen)
{
    gal_L *L = I->L;
    i32 b = I->b;
    gal_box *x = &L->B[b];
    gal_cstyle const *bs = x->style;
    (void)forcedend;
    // pass A: the content width (no trailing hanging space), spaces
    f32 w = 0, wcontent = 0;
    i32 nspaces = 0, nspacesbefore = 0;
    b32 started = 0;
    {
        b32 st = 0;
        for (i32 k = s.k; k <= e.k && k < L->X[b].nit; k++) {
            gal_iitem *it = gal_iat_(L, b, k);
            if (it->kind == GAL_II_TEXT) {
                gal_lb *TX = &L->X[it->box];
                i32 p0 = k == s.k ? s.p : 0, p1 = k == e.k ? e.p : TX->npc;
                for (i32 p = p0; p < p1; p++) {
                    gal_piece *pc = &L->pc[TX->pc + p];
                    if (pc->kind == GAL_PK_BREAK) continue;
                    if (!st && pc->kind == GAL_PK_SPACE && pc->hang) continue;
                    st = 1;
                    w += pc->w;
                    if (pc->kind == GAL_PK_SPACE) nspacesbefore++;
                    if (!(pc->kind == GAL_PK_SPACE && pc->hang)) { wcontent = w; nspaces = nspacesbefore; }
                    else if (pc->kind == GAL_PK_SPACE) {}
                }
            } else if (k < e.k || (k == e.k && e.p > 0 && it->kind != GAL_II_TEXT)) {
                if (k == e.k) break;
                if (it->kind == GAL_II_OPEN) { w += gal_istart_(&L->B[it->box]); wcontent = w; nspaces = nspacesbefore; }
                else if (it->kind == GAL_II_CLOSE) { w += gal_iend_(&L->B[it->box]); wcontent = w; nspaces = nspacesbefore; }
                else if (it->kind == GAL_II_ATOMIC) {
                    gal_box *y = &L->B[it->box];
                    w += y->margin[3] + y->w + y->margin[1];
                    wcontent = w;
                    nspaces = nspacesbefore;
                    st = 1;
                }
            }
        }
        // the space before trailing content counts only up to the content
        (void)nspaces;
    }
    // alignment
    f32 avail = avr - startx;
    i32 ta = bs->text_align;
    if (mode && bs->text_align_last != GAL_TEXTALIGNLAST_AUTO) {
        static u8 const map[] = {GAL_TEXTALIGN_START, GAL_TEXTALIGN_START, GAL_TEXTALIGN_END, GAL_TEXTALIGN_LEFT,
                                 GAL_TEXTALIGN_RIGHT, GAL_TEXTALIGN_CENTER, GAL_TEXTALIGN_JUSTIFY, GAL_TEXTALIGN_START};
        ta = map[bs->text_align_last];
    } else if (mode && ta == GAL_TEXTALIGN_JUSTIFY) ta = GAL_TEXTALIGN_START;
    b32 rtl = bs->direction == GAL_DIRECTION_RTL;
    f32 slack = avail - wcontent, off = 0, extra = 0;
    switch (ta) {
    case GAL_TEXTALIGN_START: case GAL_TEXTALIGN_MATCH_PARENT: off = rtl ? slack : 0; break;
    case GAL_TEXTALIGN_END: off = rtl ? 0 : slack; break;
    case GAL_TEXTALIGN_LEFT: case GAL_TEXTALIGN_WEBKIT_LEFT: off = 0; break;
    case GAL_TEXTALIGN_RIGHT: case GAL_TEXTALIGN_WEBKIT_RIGHT: off = slack; break;
    case GAL_TEXTALIGN_CENTER: case GAL_TEXTALIGN_WEBKIT_CENTER: off = slack / 2; break;
    case GAL_TEXTALIGN_JUSTIFY: if (nspaces > 0 && slack > 0) extra = slack / (f32)nspaces; break;
    }
    if (off < 0 && ta != GAL_TEXTALIGN_LEFT) off = rtl ? off : 0;   // overflowing lines start at the start edge
    if (slack < 0) off = rtl ? slack : 0;

    // vertical metrics: the root inline box and every inline box met
    // per line scratch: vertical boxes (the root, open boxes, boxes met)
    i32 cnt = nopen + 2;
    for (i32 k = s.k; k <= e.k && k < L->X[b].nit; k++) cnt++;
    gal_mark lmark = gal_scratchmark_(L);
    i32 vcap = cnt + 4;
    gal_vbox *vb = (gal_vbox *)gal_scratch_(L, (iz)sizeof(gal_vbox) * vcap);
    i32 *vstk = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * vcap);
    f32 *fx0 = (f32 *)gal_scratch_(L, (iz)sizeof(f32) * vcap);
    i32 *atom = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * vcap);
    i32 *atomvb = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * vcap);
    i32 *absb = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * vcap);
    i32 nvb = 0;
    f32 ra, rd, rlh;
    gal_boxmetrics_(L, bs, &ra, &rd, &rlh);
    vb[0].box = b;
    vb[0].base = 0;
    vb[0].ctop = -ra;
    vb[0].cbot = rd;
    vb[0].top = -ra - gal_halflead_(rlh - ra - rd);
    vb[0].bot = vb[0].top + rlh;
    vb[0].va = 0;
    vb[0].nom = (u8)gal_lhquirk_(L, 0);
    nvb = 1;
    i32 nv = 1;
    vstk[0] = 0;
    // open boxes continuing from earlier lines
    for (i32 q = 0; q < nopen && nvb < vcap; q++) {
        gal_box *y = &L->B[openstk[q]];
        f32 a, d, lh;
        gal_boxmetrics_(L, y->style, &a, &d, &lh);
        gal_vbox *pv = &vb[vstk[nv - 1]];
        gal_vbox *v = &vb[nvb];
        v->box = openstk[q];
        v->va = y->style->vertical_align;
        v->base = pv->base + gal_vshift_(L, y->style, L->B[pv->box].style, a, d, lh);
        v->ctop = v->base - a;
        v->cbot = v->base + d;
        v->top = v->base - a - gal_halflead_(lh - a - d);
        v->bot = v->top + lh;
        v->nom = (u8)gal_lhquirk_(L, y);
        vstk[nv++] = nvb++;
    }

    // pass B: horizontal placement
    i32 line = L->nln;
    gal_line *ln = PUSH(L->t, L->ln, L->nln, L->cln);
    ln->box = b;
    f32 cx = startx + off;
    for (i32 q = 1; q < nv; q++) fx0[q] = cx;
    i32 run0 = L->nrn, frag0 = L->nfr;
    b32 textseen = 0;   // a word, tab or atomic inline placed so far (a <br>'s line height quirk)
    started = 0;
    i32 lastcontentrun = -1;
    f32 cend = cx;   // the end of the content placed so far (no hanging space)
    (void)lastcontentrun;
    // atomics placed on this line, for the vertical pass
    i32 natom = 0;
    i32 nabsb = 0;   // block-level abs boxes: below this line
    for (i32 k = s.k; k <= e.k && k < L->X[b].nit; k++) {
        gal_iitem *it = gal_iat_(L, b, k);
        if (k == e.k && !(it->kind == GAL_II_TEXT && e.p > 0)) break;
        if (it->kind == GAL_II_TEXT) {
            i32 tb = it->box;
            gal_lb *TX = &L->X[tb];
            i32 p0 = k == s.k ? s.p : 0, p1 = k == e.k ? e.p : TX->npc;
            gal_run *r = 0;
            f32 rx = cx;
            for (i32 p = p0; p < p1; p++) {
                gal_piece *pc = &L->pc[TX->pc + p];
                if (pc->kind == GAL_PK_BREAK) continue;
                if (!started && pc->kind == GAL_PK_SPACE && pc->hang) continue;
                started = 1;
                f32 pw = pc->w + (pc->kind == GAL_PK_SPACE ? extra : 0);
                // tabs are fragments of their own (as Blink makes them)
                if (pc->kind == GAL_PK_TAB || (r && r->hyphen == 2)) r = 0;
                if (!r) {
                    r = PUSH(L->t, L->rn, L->nrn, L->crn);
                    r->box = tb;
                    r->line = line;
                    r->node = L->B[tb].kind == GAL_BOX_TEXT ? L->B[tb].node : -1;
                    r->off = pc->soff;
                    r->text.data = TX->text.data + pc->off;
                    r->x = cx;
                    r->font = L->B[tb].style->font;
                    r->size = L->B[tb].style->font_size;
                    rx = cx;
                }
                r->len = pc->soff + pc->slen - r->off;
                r->text.len = TX->text.data + pc->off + pc->len - r->text.data;
                cx += pw;
                r->w = cx - rx;
                if (!(pc->kind == GAL_PK_SPACE && pc->hang)) cend = cx;
                if (pc->kind == GAL_PK_WORD || pc->kind == GAL_PK_TAB) textseen = 1;
                if (pc->kind == GAL_PK_TAB) r->hyphen = 2;   // (marks the run closed)
                if (p + 1 < TX->npc && L->pc[TX->pc + p + 1].brk == GAL_BRK_HYPHEN && p + 1 == p1) r->hyphen = 1;
            }
            if (r && !r->w && !r->text.len) { L->nrn--; }
            continue;
        }
        if (it->kind == GAL_II_OPEN) {
            gal_box *y = &L->B[it->box];
            started = 1;
            f32 a, d, lh;
            gal_boxmetrics_(L, y->style, &a, &d, &lh);
            if (nvb < vcap && nv < vcap) {
                gal_vbox *pv = &vb[vstk[nv - 1]];
                gal_vbox *v = &vb[nvb];
                v->box = it->box;
                v->va = y->style->vertical_align;
                v->base = pv->base + gal_vshift_(L, y->style, L->B[pv->box].style, a, d, lh);
                v->ctop = v->base - a;
                v->cbot = v->base + d;
                v->top = v->base - a - gal_halflead_(lh - a - d);
                v->bot = v->top + lh;
                v->nom = (u8)gal_lhquirk_(L, y);
                fx0[nv] = cx + y->margin[3];
                vstk[nv++] = nvb++;
            }
            cx += gal_istart_(y);
            if (gal_istart_(y) != 0) cend = cx;   // (an edgeless box leaves spaces before it hanging)
            continue;
        }
        if (it->kind == GAL_II_CLOSE) {
            gal_box *y = &L->B[it->box];
            cx += y->border[1] + y->padding[1];
            // close the fragment
            if (nv > 1) {
                gal_vbox *v = &vb[vstk[nv - 1]];
                gal_frag *f = PUSH(L->t, L->fr, L->nfr, L->cfr);
                f->box = it->box;
                f->line = line;
                f->x = fx0[nv - 1];
                f->w = cx - fx0[nv - 1];
                f->y = v->ctop - y->padding[0] - y->border[0];   // relative to the baseline for now
                f->h = (v->cbot - v->ctop) + y->padding[0] + y->border[0] + y->padding[2] + y->border[2];
                nv--;
            }
            cx += y->margin[1];
            if (gal_iend_(y) != 0) cend = cx;
            continue;
        }
        if (it->kind == GAL_II_ATOMIC) {
            gal_box *y = &L->B[it->box];
            started = 1;
            textseen = 1;
            y->x = cx + y->margin[3];
            cx += y->margin[3] + y->w + y->margin[1];
            cend = cx;
            if (natom < vcap) {
                atom[natom] = it->box;
                atomvb[natom] = vstk[nv - 1];
                natom++;
            }
            continue;
        }
        if (it->kind == GAL_II_BR) {
            gal_box *y = &L->B[it->box];
            // after the content: collapsible spaces before it hang
            y->x = y->style->ws_collapse == GAL_WSCOLLAPSE_PRESERVE ? cx : cend;
            y->w = 0;
            // quirks: a <br> gives its box metrics when nothing came before
            // it on the line
            if (!textseen) vb[vstk[nv - 1]].nom = 0;
            if (natom < vcap) { atom[natom] = it->box; atomvb[natom] = vstk[nv - 1]; natom++; }
            continue;
        }
        if (it->kind == GAL_II_ABS) {
            gal_box *y = &L->B[it->box];
            // an originally inline-level box sits where it is on the line; a
            // block-level one at the start of the next line
            b32 inl = y->style->blockified && y->style->display != GAL_DISPLAY_LIST_ITEM;
            L->X[it->box].sx = inl ? cx : I->cl;
            L->X[it->box].sy = I->y;
            L->X[it->box].srel = b;
            // (with nothing before it on the line, at this line's top)
            if (!inl && textseen && nabsb < vcap) absb[nabsb++] = it->box;
            continue;
        }
    }
    // boxes still open at the line end: their fragments end here
    for (i32 q = nv - 1; q >= 1; q--) {
        gal_vbox *v = &vb[vstk[q]];
        gal_box *y = &L->B[v->box];
        gal_frag *f = PUSH(L->t, L->fr, L->nfr, L->cfr);
        f->box = v->box;
        f->line = line;
        f->x = fx0[q];
        f->w = (cend > fx0[q] ? cend : fx0[q]) - fx0[q];
        f->y = v->ctop - y->padding[0] - y->border[0];
        f->h = (v->cbot - v->ctop) + y->padding[0] + y->border[0] + y->padding[2] + y->border[2];
    }
    // inline boxes closed on this line end at its content (collapsible
    // spaces hanging at the end are not in them)
    for (i32 f = frag0; f < L->nfr; f++) {
        gal_frag *fr = &L->fr[f];
        if (fr->x + fr->w <= cend + 0.001f || L->B[fr->box].style->ws_collapse == GAL_WSCOLLAPSE_PRESERVE) continue;
        fr->w = cend > fr->x ? cend - fr->x : 0;
    }
    // trailing hanging spaces at the end of the line take no room; when
    // preserved (pre-wrap) they keep their width as a fragment of their own
    i32 nrn = L->nrn;
    for (i32 r = run0; r < nrn; r++) {
        gal_run *rn = &L->rn[r];
        if (rn->hyphen == 2) rn->hyphen = 0;
        if (rn->x + rn->w <= cend + 0.001f) continue;
        b32 keep = L->B[rn->box].style->ws_collapse == GAL_WSCOLLAPSE_PRESERVE;
        f32 tail = rn->x + rn->w - (cend > rn->x ? cend : rn->x);
        if (!keep) { rn->w -= tail; continue; }
        if (rn->x >= cend - 0.001f) continue;   // all trailing space: keep as is
        // split: content, then the spaces
        i32 cut = 0;
        {
            // bytes of trailing spaces in the run's text
            iz k = rn->text.len;
            while (k > 0 && rn->text.data[k-1] == ' ') k--;
            cut = (i32)k;
        }
        gal_run sp = *rn;
        sp.x = cend;
        sp.w = tail;
        sp.text.data = rn->text.data + cut;
        sp.text.len = rn->text.len - cut;
        sp.off = rn->off + (rn->len - (i32)sp.text.len > 0 ? rn->len - (i32)sp.text.len : rn->len);
        sp.len = (i32)sp.text.len;
        rn->w -= tail;
        rn->text.len = cut;
        rn->len -= sp.len;
        *PUSH(L->t, L->rn, L->nrn, L->crn) = sp;
    }
    // the line height quirk: boxes with text placed on this line count
    if (L->d->mode != GAL_NO_QUIRKS) {
        for (i32 r = run0; r < L->nrn; r++) {
            gal_run *rn = &L->rn[r];
            if (rn->w <= 0) continue;
            gal_box *tb = &L->B[rn->box];
            i32 owner = tb->kind == GAL_BOX_MARKER ? b : tb->parent;
            for (i32 q = 0; q < nvb; q++) if (vb[q].box == owner) { vb[q].nom = 0; break; }
        }
    }
    // atomic inlines: their extents around their baselines
    for (i32 q = 0; q < natom; q++) {
        gal_box *y = &L->B[atom[q]];
        gal_vbox *pv = &vb[atomvb[q]];
        if (y->kind == GAL_BOX_BR) {
            // a <br> is as tall as its font's content area, on the baseline
            f32 a, d, lh;
            gal_boxmetrics_(L, y->style, &a, &d, &lh);
            y->y = pv->base - a;   // relative to the baseline for now
            y->h = a + d;
            if (pv->nom) { y->y = pv->base; y->h = 0; }   // (the line height quirk: no metrics)
            continue;
        }
        f32 mh = y->margin[0] + y->h + y->margin[2];
        // the baseline: the last line's (inline-block with visible
        // overflow), else the bottom margin edge
        f32 asc;
        gal_lb *YX = &L->X[atom[q]];
        b32 hasbase = y->kind == GAL_BOX_BLOCK && !(y->flags & GAL_BF_SCROLL) && YX->lastbase >= 0;
        if (y->kind == GAL_BOX_FLEX || y->kind == GAL_BOX_GRID || (y->kind == GAL_BOX_REPLACED && YX->ctlbase != -1))
            hasbase = y->baseline >= 0, asc = y->margin[0] + y->baseline;   // (form controls: their text's)
        if (hasbase && y->kind == GAL_BOX_BLOCK) asc = y->margin[0] + YX->lastbase;
        else if (!hasbase) asc = mh;
        else asc = y->margin[0] + y->baseline;
        f32 a, d, lh;
        gal_boxmetrics_(L, y->style, &a, &d, &lh);
        f32 shift = 0;
        i32 va = y->style->vertical_align;
        if (va == GAL_VALIGN_MIDDLE) {
            gal_metrics m;
            gal_zero_(&m, (iz)sizeof(m));
            gal_hostmetrics_(L->cx, L->B[pv->box].style->font, L->B[pv->box].style->font_size, &m);
            shift = -m.xheight / 2 + mh / 2 - asc + asc;   // center at baseline - xheight/2
            f32 top = pv->base - m.xheight / 2 - mh / 2;
            if (nvb < vcap) {
                gal_vbox *v = &vb[nvb++];
                v->box = atom[q];
                v->va = va;
                v->top = top;
                v->bot = top + mh;
                v->base = top + asc;
                v->ctop = v->top;
                v->cbot = v->bot;
                v->nom = 0;
            }
            y->y = top + y->margin[0];
            continue;
        } else if (va == GAL_VALIGN_TEXT_TOP) {
            f32 pa, pd, plh;
            gal_boxmetrics_(L, L->B[pv->box].style, &pa, &pd, &plh);
            shift = -pa + asc;
        } else if (va == GAL_VALIGN_TEXT_BOTTOM) {
            f32 pa, pd, plh;
            gal_boxmetrics_(L, L->B[pv->box].style, &pa, &pd, &plh);
            shift = pd - (mh - asc);
        } else if (va == GAL_VALIGN_LENGTH) shift = -gal_lenpx_(&y->style->vertical_align_len, lh);
        else if (va == GAL_VALIGN_SUB || va == GAL_VALIGN_SUPER) shift = gal_vshift_(L, y->style, L->B[pv->box].style, a, d, lh);
        f32 base = pv->base + shift;
        if (nvb < vcap) {
            gal_vbox *v = &vb[nvb++];
            v->box = atom[q];
            v->va = va;
            v->base = base;
            v->top = base - asc;
            v->bot = v->top + mh;
            v->ctop = v->top;
            v->cbot = v->bot;
            v->nom = 0;
        }
        y->y = base - asc + y->margin[0];
    }
    // the line box: from the highest top to the lowest bottom (top- and
    // bottom-aligned boxes are placed after)
    f32 top = 0, bot = 0;
    b32 have = 0;
    for (i32 q = 0; q < nvb; q++) {
        if (vb[q].va == GAL_VALIGN_TOP || vb[q].va == GAL_VALIGN_BOTTOM || vb[q].nom) continue;
        if (!have || vb[q].top < top) top = vb[q].top;
        if (!have || vb[q].bot > bot) bot = vb[q].bot;
        have = 1;
    }
    for (i32 q = 0; q < nvb; q++) {
        if (vb[q].va != GAL_VALIGN_TOP && vb[q].va != GAL_VALIGN_BOTTOM) continue;
        f32 h = vb[q].bot - vb[q].top;
        if (h > bot - top && !vb[q].nom) {
            if (vb[q].va == GAL_VALIGN_TOP) bot = top + h; else top = bot - h;
        }
        f32 nt = vb[q].va == GAL_VALIGN_TOP ? top : bot - h;
        f32 dy = nt - vb[q].top;
        vb[q].top += dy; vb[q].bot += dy; vb[q].base += dy; vb[q].ctop += dy; vb[q].cbot += dy;
        gal_box *y = &L->B[vb[q].box];
        if (vb[q].box != b && (y->kind != GAL_BOX_INLINE)) y->y += dy;
        // fragments of a top/bottom-aligned inline box move with it
        for (i32 f = frag0; f < L->nfr; f++) if (L->fr[f].box == vb[q].box) L->fr[f].y += dy;
    }
    f32 lineh = bot - top;
    if (mode == 3) lineh = 0;
    f32 basey = I->y - top;   // the root baseline, container coordinates
    if (mode == 3) basey = I->y;
    ln->x = startx;
    ln->y = I->y;
    ln->w = avr - startx;
    ln->h = lineh;
    ln->baseline = basey;
    // make vertical positions container-relative
    for (i32 r = run0; r < L->nrn; r++) {
        gal_run *rn = &L->rn[r];
        gal_box *tb = &L->B[rn->box];
        // the text's inline box: its parent (or the container)
        i32 owner = tb->kind == GAL_BOX_MARKER ? b : tb->parent;
        f32 base = 0;
        for (i32 q = 0; q < nvb; q++) if (vb[q].box == owner) { base = vb[q].base; break; }
        f32 a, d, lh;
        gal_boxmetrics_(L, tb->style, &a, &d, &lh);
        rn->y = basey + base - a;
        rn->h = a + d;
        rn->baseline = basey + base;
    }
    for (i32 f = frag0; f < L->nfr; f++) {
        if (mode == 3) { L->fr[f].y = 0; L->fr[f].h = 0; L->fr[f].w = 0; }   // an empty line: nothing has extent
        L->fr[f].y += basey;
    }
    for (i32 q = 0; q < natom; q++) L->B[atom[q]].y += basey;
    for (i32 q = 0; q < nabsb; q++) L->X[absb[q]].sy = I->y + (mode == 3 ? 0 : lineh);
    if (mode != 3) {
        if (I->firstbaseline < 0) I->firstbaseline = basey;
        I->lastbaseline = basey;
        I->y += lineh;
    }
    if (mode == 3 && L->nrn == run0 && L->nfr == frag0) L->nln--;   // nothing on it
    else if (mode == 3) ln->h = 0;
    I->first = 0;
    gal_scratchreset_(L, lmark);
}

// ---- block layout ----

static b32 gal_ismulticol_(gal_L *L, i32 b);
static b32 gal_isbfc_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    if (x->parent < 0) return 1;
    if (x->flags & (GAL_BF_FLOAT | GAL_BF_ABS | GAL_BF_INLINE | GAL_BF_SCROLL)) return 1;
    if (x->kind != GAL_BOX_BLOCK) return 1;
    if (s->container_type != GAL_CONTAINER_NORMAL || (s->contain & (GAL_CONTAIN_LAYOUT | GAL_CONTAIN_PAINT))) return 1;   // layout containment
    if (s->display == GAL_DISPLAY_FLOW_ROOT || s->display == GAL_DISPLAY_TABLE_CELL ||
        s->display == GAL_DISPLAY_TABLE_CAPTION || s->display == GAL_DISPLAY_INLINE_BLOCK ||
        s->display == GAL_DISPLAY_TABLE || s->display == GAL_DISPLAY_INLINE_TABLE) return 1;
    i32 p = x->parent;
    if (p >= 0 && (L->B[p].kind == GAL_BOX_FLEX || L->B[p].kind == GAL_BOX_GRID)) return 1;
    // multicol containers and their spanners
    if (gal_ismulticol_(L, b) || (s->column_span == GAL_COLUMNSPAN_ALL && p >= 0 && gal_ismulticol_(L, p))) return 1;
    if (s->overflow_x == GAL_OVERFLOW_CLIP || s->overflow_y == GAL_OVERFLOW_CLIP) return 0;
    return 0;
}

// The content width a block will get from a containing block width
// (for margin look-ahead: percentages in its children's margins).
static f32 gal_estcontentw_(gal_box *x, f32 cbw)
{
    f32 w = gal_boxsize_(x, &x->style->width, cbw, 1);
    if (w < 0) w = cbw - x->margin[1] - x->margin[3];
    w -= gal_pbh_(x);
    return w < 0 ? 0 : w;
}

static b32 gal_isempty_(gal_L *L, i32 b, f32 cbw);

// Margins collapsing at the top of in-flow block b (its own and, through
// it, its first children's), and whether it is empty (margins collapse
// through it). fl: floats come before b in its formatting context; a
// box with clear after floats keeps its margin out of its parents' (it
// gets clearance, Chromium does not wait to see whether it needs it).
static gal_strut gal_topstrut_(gal_L *L, i32 b, f32 cbw, i32 depth, b32 fl)
{
    gal_box *x = &L->B[b];
    gal_edges_(x, cbw);
    gal_strut s = {0, 0};
    gal_sadd_(&s, x->margin[0]);
    if (depth > 64 || gal_isbfc_(L, b) || x->border[0] || x->padding[0] || L->X[b].ifc || x->kind != GAL_BOX_BLOCK) return s;
    f32 inner = gal_estcontentw_(x, cbw);
    for (i32 c = x->first; c >= 0; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        if (y->flags & GAL_BF_FLOAT) fl = 1;
        if (gal_isoof_(y) || y->kind == GAL_BOX_MARKER) continue;
        if (y->style->clear != GAL_CLEAR_NONE && fl) break;
        gal_sjoin_(&s, gal_topstrut_(L, c, inner, depth + 1, fl));
        if (y->style->clear != GAL_CLEAR_NONE) break;
        if (!gal_isempty_(L, c, inner)) break;
        // an empty child: its bottom margin joins too, then the next child
        gal_sadd_(&s, y->margin[2]);
    }
    gal_edges_(x, cbw);
    return s;
}

static b32 gal_isempty_(gal_L *L, i32 b, f32 cbw)
{
    gal_lb *X = &L->X[b];
    if (X->emptydone) return X->empty;
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    b32 e = x->kind == GAL_BOX_BLOCK && !gal_isbfc_(L, b) && !x->border[0] && !x->border[2] &&
            !x->padding[0] && !x->padding[2];
    if (e) {
        gal_len const *h = &s->height, *mh = &s->min_height;
        if (h->kind == GAL_L_LEN && (h->px != 0 || (h->haspct && h->pct != 0))) e = 0;
        if (mh->kind == GAL_L_LEN && (mh->px != 0 || (mh->haspct && mh->pct != 0))) e = 0;
    }
    if (e && X->ifc) {
        for (i32 k = 0; k < X->nit && e; k++) {
            gal_iitem *it = gal_iat_(L, b, k);
            if (it->kind == GAL_II_TEXT) {
                gal_lb *TX = &L->X[it->box];
                for (i32 p = 0; p < TX->npc; p++) {
                    gal_piece *pc = &L->pc[TX->pc + p];
                    if (pc->kind != GAL_PK_SPACE || !pc->hang) { e = 0; break; }
                }
            } else if (it->kind == GAL_II_ATOMIC || it->kind == GAL_II_BR || it->kind == GAL_II_BLOCK) e = 0;
            else if (it->kind == GAL_II_OPEN) {
                gal_box *y = &L->B[it->box];
                gal_edges_(y, cbw);
                if (y->margin[1] || y->margin[3] || y->border[1] || y->border[3] || y->padding[1] || y->padding[3]) e = 0;
            }
        }
    } else if (e) {
        f32 inner = gal_estcontentw_(x, cbw);
        for (i32 c = x->first; c >= 0 && e; c = L->B[c].next) {
            gal_box *y = &L->B[c];
            if (gal_isoof_(y)) continue;
            if (y->kind == GAL_BOX_MARKER) { e = 0; break; }
            gal_edges_(y, inner);
            if (!gal_isempty_(L, c, inner)) e = 0;
        }
    }
    X->empty = (u8)e;
    X->emptydone = 1;
    return e;
}

// The used width of an in-flow block-level box in a block container
// (CSS 2.1 10.3.3), and its horizontal margins. avail is the width of the
// space it goes in (the containing block, or less beside floats).
static f32 gal_replratio_(gal_L *L, i32 b);

static void gal_blockwidth_(gal_L *L, i32 b, f32 cbw, f32 avail)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    gal_edges_(x, cbw);
    b32 ml = s->margin[3].kind == GAL_L_AUTO, mr = s->margin[1].kind == GAL_L_AUTO;
    f32 w = gal_wsize_(L, b, &s->width, cbw, avail);
    b32 shrink = s->display == GAL_DISPLAY_TABLE || L->X[b].replaced;
    // a replaced box with a ratio and no natural width fills, as a
    // block does (an svg with only a viewBox)
    if (L->X[b].replaced && !L->X[b].hasiw && !L->X[b].hasih && gal_replratio_(L, b) > 0) shrink = 0;
    b32 fill = 0;
    if (w < 0) {
        if (shrink) {
            f32 mn, mx;
            gal_intrinsic_(L, b, &mn, &mx);
            f32 av = avail - x->margin[1] - x->margin[3];
            w = mx < av ? mx : av;
            if (w < mn) w = mn;
        } else {
            w = avail - x->margin[1] - x->margin[3];
            if (w < gal_pbh_(x)) w = gal_pbh_(x);
            fill = 1;
        }
    }
    {
        // auto margins with an auto width are 0, unless min- or max-width
        // changed the width: then they take the rest (CSS 2 10.4)
        f32 w0 = w;
        w = gal_clampw_(L, b, w, cbw);
        if (fill && w == w0) ml = mr = 0;
    }
    f32 rest = avail - w - (ml ? 0 : x->margin[3]) - (mr ? 0 : x->margin[1]);
    if (ml && mr) { x->margin[3] = rest > 0 ? rest / 2 : 0; x->margin[1] = rest > 0 ? rest - x->margin[3] : rest; }
    else if (ml) x->margin[3] = rest;
    else if (mr) x->margin[1] = rest;
    else {
        // the parent's text-align: -webkit-center/-left/-right (<center>,
        // <div align>) aligns block children too, as in Chromium; the
        // over-constrained margin follows the containing block's direction
        i32 ta = x->parent >= 0 && L->B[x->parent].style ? L->B[x->parent].style->text_align : -1;
        b32 rtl = (x->parent >= 0 ? L->B[x->parent].style->direction : s->direction) == GAL_DIRECTION_RTL;
        if (ta == GAL_TEXTALIGN_WEBKIT_CENTER && rest > 0) x->margin[3] += rest / 2;
        else if (ta == GAL_TEXTALIGN_WEBKIT_RIGHT && rest > 0 && !rtl) x->margin[3] += rest;
        else if (ta == GAL_TEXTALIGN_WEBKIT_LEFT && rest > 0 && rtl) x->margin[1] += rest;
        if (rtl) x->margin[3] = avail - w - x->margin[1];
        else x->margin[1] = avail - w - x->margin[3];
    }
    x->w = w;
    L->X[b].wset = 1;
}

// min-width and max-width applied to a border-box width.
static f32 gal_clampw_(gal_L *L, i32 b, f32 w, f32 cbw)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    f32 mx = gal_wsize_(L, b, &s->max_width, cbw, cbw);
    if (mx >= 0 && w > mx) w = mx;
    f32 mn = gal_wsize_(L, b, &s->min_width, cbw, cbw);
    if (mn >= 0 && w < mn) w = mn;
    if (w < gal_pbh_(x)) w = gal_pbh_(x);
    return w;
}

static f32 gal_clamph_(gal_box const *x, f32 h, f32 cbh)
{
    gal_cstyle const *s = x->style;
    f32 mx = gal_boxsize_(x, &s->max_height, cbh, 0);
    if (mx >= 0 && h > mx) h = mx;
    f32 mn = gal_boxsize_(x, &s->min_height, cbh, 0);
    if (mn >= 0 && h < mn) h = mn;
    if (h < gal_pbv_(x)) h = gal_pbv_(x);
    return h;
}

// Shrink-to-fit width (floats, absolutely positioned boxes, inline
// blocks): min(max(min-content, available), max-content), clamped.
static void gal_shrinkwidth_(gal_L *L, i32 b, f32 cbw, f32 avail)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    gal_edges_(x, cbw);
    f32 w = gal_wsize_(L, b, &s->width, cbw, avail);
    if (w < 0) {
        f32 mn, mx;
        gal_intrinsic_(L, b, &mn, &mx);
        f32 av = avail - x->margin[1] - x->margin[3];
        w = mx < av ? mx : av;
        if (w < mn) w = mn;
    }
    x->w = gal_clampw_(L, b, w, cbw);
    L->X[b].wset = 1;
}

// The preferred aspect ratio of a replaced box (width over height), or 0.
static f32 gal_replratio_(gal_L *L, i32 b)
{
    gal_cstyle const *s = L->B[b].style;
    f32 ratio = L->X[b].ir;
    if (!s->aspect_auto && s->aspect_ratio > 0) ratio = s->aspect_ratio;
    else if (s->aspect_ratio > 0 && ratio <= 0) ratio = s->aspect_ratio;
    return ratio;
}

// Replaced elements: CSS 2.1 10.3.2 and 10.6.2 with min and max.
static void gal_replacedsizes_(gal_L *L, i32 b, f32 cbw, f32 cbh, f32 *ow, f32 *oh)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_cstyle const *s = x->style;
    f32 pbh = gal_pbh_(x), pbv = gal_pbv_(x);
    f32 w = gal_boxsize_(x, &s->width, cbw, 1), h = gal_boxsize_(x, &s->height, cbh, 0);
    if (w >= 0) w -= pbh;
    if (h >= 0) h -= pbv;
    f32 ratio = gal_replratio_(L, b);
    if (w < 0 && h < 0) {
        if (X->hasiw) w = X->iw;
        if (X->hasih) h = X->ih;
        if (w < 0 && h >= 0 && ratio > 0) w = h * ratio;
        if (h < 0 && w >= 0 && ratio > 0) h = w / ratio;
        if (w < 0 && ratio > 0 && cbw >= 0) {
            // a ratio and no natural size (an svg with only a viewBox):
            // the width fills the containing block (as Chromium does)
            f32 m = (s->margin[1].kind == GAL_L_AUTO ? 0 : x->margin[1]) + (s->margin[3].kind == GAL_L_AUTO ? 0 : x->margin[3]);
            w = cbw - pbh - m;
            if (w < 0) w = 0;
        }
        if (w < 0) w = 300;
        if (h < 0) h = ratio > 0 ? w / ratio : 150;
        // min and max with the ratio kept (CSS 2.1 10.4 table, simplified)
        f32 mxw = gal_boxsize_(x, &s->max_width, cbw, 1), mnw = gal_boxsize_(x, &s->min_width, cbw, 1);
        f32 mxh = gal_boxsize_(x, &s->max_height, cbh, 0), mnh = gal_boxsize_(x, &s->min_height, cbh, 0);
        if (mxw >= 0) mxw -= pbh;
        if (mnw >= 0) mnw -= pbh;
        if (mxh >= 0) mxh -= pbv;
        if (mnh >= 0) mnh -= pbv;
        if (mxw >= 0 && w > mxw) { if (ratio > 0) h = mxw / ratio; w = mxw; }
        if (mxh >= 0 && h > mxh) { if (ratio > 0) w = mxh * ratio; h = mxh; }
        if (mnw > 0 && w < mnw) { if (ratio > 0) h = mnw / ratio; w = mnw; }
        if (mnh > 0 && h < mnh) { if (ratio > 0) w = mnh * ratio; h = mnh; }
    } else if (w < 0) {
        w = ratio > 0 ? h * ratio : X->hasiw ? X->iw : 300;
    } else if (h < 0) {
        // the used width (min and max applied), then the height from it
        f32 mxw = gal_boxsize_(x, &s->max_width, cbw, 1), mnw = gal_boxsize_(x, &s->min_width, cbw, 1);
        if (mxw >= 0 && w > mxw - pbh) w = mxw - pbh;
        if (mnw > 0 && w < mnw - pbh) w = mnw - pbh;
        if (w < 0) w = 0;
        h = ratio > 0 ? w / ratio : X->hasih ? X->ih : 150;
    }
    *ow = w + pbh;
    *oh = h + pbv;
}

// ---- intrinsic sizes ----

static void gal_ifcintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc)
{
    gal_lb *X = &L->X[b];
    f32 mn = 0, mx = 0, line = 0, word = 0, tail = 0;   // tail: hanging spaces at the line's end
    b32 started = 0;
    for (i32 k = 0; k < X->nit; k++) {
        gal_iitem *it = gal_iat_(L, b, k);
        if (it->kind == GAL_II_TEXT) {
            gal_lb *TX = &L->X[it->box];
            // a space under nowrap is no break opportunity (a nowrap
            // inline in a wrapping block keeps its words together)
            b32 twrap = L->B[it->box].style->text_wrap != GAL_TEXTWRAP_NOWRAP;
            for (i32 p = 0; p < TX->npc; p++) {
                gal_piece *pc = &L->pc[TX->pc + p];
                if (pc->kind == GAL_PK_BREAK) {
                    if (line - tail > mx) mx = line - tail;
                    if (word > mn) mn = word;
                    line = word = tail = 0;
                    started = 0;
                    continue;
                }
                if (pc->kind == GAL_PK_SPACE && pc->hang && twrap) {
                    if (word > mn) mn = word;
                    word = 0;
                    if (started) {
                        line += pc->w;
                        // collapsible spaces at a line's end take no room (preserved ones hang)
                        if (L->B[it->box].style->ws_collapse != GAL_WSCOLLAPSE_PRESERVE) tail += pc->w;
                    }
                    continue;
                }
                if (pc->brk && word > mn) { mn = word; word = 0; }
                if (pc->brk) word = 0;
                word += pc->w;
                line += pc->w;
                tail = 0;
                started = 1;
            }
        } else if (it->kind == GAL_II_OPEN || it->kind == GAL_II_CLOSE) {
            gal_box *y = &L->B[it->box];
            gal_edges_(y, 0);
            f32 e = it->kind == GAL_II_OPEN ? gal_istart_(y) : gal_iend_(y);
            line += e;
            word += e;
            if (e != 0) tail = 0;
        } else if (it->kind == GAL_II_ATOMIC || it->kind == GAL_II_FLOAT || it->kind == GAL_II_BLOCK) {
            f32 a, c;
            gal_intrinsic_(L, it->box, &a, &c);
            gal_box *y = &L->B[it->box];
            gal_edges_(y, 0);
            f32 m = y->margin[1] + y->margin[3];
            if (word > mn) mn = word;
            word = 0;
            if (a + m > mn) mn = a + m;
            if (it->kind == GAL_II_BLOCK) { if (line - tail > mx) mx = line - tail; if (c + m > mx) mx = c + m; line = tail = 0; started = 0; }
            else { line += c + m; tail = 0; started = 1; }
        } else if (it->kind == GAL_II_BR) {
            if (line - tail > mx) mx = line - tail;
            if (word > mn) mn = word;
            line = word = tail = 0;
            started = 0;
        }
    }
    if (line - tail > mx) mx = line - tail;
    if (word > mn) mn = word;
    // trailing spaces do not count
    *minc = mn;
    *maxc = mx < mn ? mn : mx;
}

static void gal_flexintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc);
static void gal_tableintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc);
static void gal_gridintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc);
static void gal_mcintrinsic_(gal_L *L, i32 b, f32 *mn, f32 *mx);

// The min-content and max-content border-box widths of a box. Memoized;
// recursion is bounded by the tree depth.
static void gal_intrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc)
{
    gal_lb *X = &L->X[b];
    if (X->hasintr & 1) { *minc = X->minc; *maxc = X->maxc; return; }
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    gal_edges_(x, 0);
    f32 pb = gal_pbh_(x), mn = 0, mx = 0;
    if ((s->container_type != GAL_CONTAINER_NORMAL || (s->contain & (GAL_CONTAIN_SIZE | GAL_CONTAIN_INLINE_SIZE))) &&
        !X->replaced) {
        // a query container has inline-size containment: its content
        // does not size it
    } else if (X->replaced) {
        f32 w, h;
        // a percentage width is auto here: an image's natural width (an
        // unloaded one has none: zero, as Chromium does); a percentage
        // max-width is ignored here (min-content is zeroed below)
        gal_replacedsizes_(L, b, s->width.haspct && !X->loaded ? 0 : -1, -1, &w, &h);
        mn = mx = w - pb;
        if (s->width.haspct || s->max_width.haspct) mn = 0;   // percentages: compressible
        // a ratio with no natural size and no width (an svg with only a
        // viewBox): it fills where it can, and contributes nothing to a
        // shrink-to-fit size (as Chromium does)
        if (!X->hasiw && !X->hasih && s->width.kind == GAL_L_AUTO && gal_replratio_(L, b) > 0) mn = mx = 0;
    } else if (x->kind == GAL_BOX_FLEX) {
        gal_flexintrinsic_(L, b, &mn, &mx);
    } else if (x->kind == GAL_BOX_GRID) {
        gal_gridintrinsic_(L, b, &mn, &mx);
    } else if (x->kind == GAL_BOX_TABLE) {
        gal_tableintrinsic_(L, b, &mn, &mx);

    } else if (X->ifc) {
        gal_ifcintrinsic_(L, b, &mn, &mx);
    } else {
        f32 fl = 0;   // floats side by side add up
        for (i32 c = x->first; c >= 0; c = L->B[c].next) {
            gal_box *y = &L->B[c];
            if ((y->flags & GAL_BF_ABS) || y->kind == GAL_BOX_MARKER) continue;
            f32 a, cc;
            gal_intrinsic_(L, c, &a, &cc);
            gal_edges_(y, 0);
            f32 m = (y->style->margin[1].kind == GAL_L_AUTO ? 0 : y->margin[1]) + (y->style->margin[3].kind == GAL_L_AUTO ? 0 : y->margin[3]);
            if (y->style->margin[1].haspct) m -= y->margin[1];
            if (y->style->margin[3].haspct) m -= y->margin[3];
            if (a + m > mn) mn = a + m;
            if (y->flags & GAL_BF_FLOAT) {
                if (y->style->clear != GAL_CLEAR_NONE) fl = 0;
                fl += cc + m;
                if (fl > mx) mx = fl;
            } else {
                fl = 0;
                if (cc + m > mx) mx = cc + m;
            }
        }
    }
    if (gal_ismulticol_(L, b)) gal_mcintrinsic_(L, b, &mn, &mx);
    X->cminc = mn + pb;
    X->cmaxc = mx + pb;
    // a definite width is the intrinsic size
    gal_len const *w = &s->width;
    if (w->kind == GAL_L_LEN && !w->haspct) {
        f32 v = w->px - (s->box_sizing == GAL_BOXSIZING_BORDER_BOX ? pb : 0);
        if (v < 0) v = 0;
        mn = mx = v;
    }
    // compressible replaced elements (css-sizing-3 5.2.2): a percentage
    // width or max-width counts as zero for the min-content contribution
    if (X->replaced && ((w->kind == GAL_L_LEN && w->haspct) || (s->max_width.kind == GAL_L_LEN && s->max_width.haspct))) mn = 0;
    mn += pb;
    mx += pb;
    // min-width and max-width (lengths only)
    gal_len const *mw = &s->max_width, *nw = &s->min_width;
    if (mw->kind == GAL_L_LEN && !mw->haspct) {
        f32 v = mw->px + (s->box_sizing == GAL_BOXSIZING_CONTENT_BOX ? pb : 0);
        if (mx > v) mx = v;
        if (mn > v) mn = v;
    }
    if (nw->kind == GAL_L_LEN && !nw->haspct) {
        f32 v = nw->px + (s->box_sizing == GAL_BOXSIZING_CONTENT_BOX ? pb : 0);
        if (mx < v) mx = v;
        if (mn < v) mn = v;
    }
    if (mx < mn) mx = mn;
    X->minc = mn;
    X->maxc = mx;
    X->hasintr |= 1;
    *minc = mn;
    *maxc = mx;
}

// ---- flow layout ----

// Lay out the children of block container b (block children, or inline
// content). Returns the content height; sets the box's bottom strut.
// The static position of a block-level absolutely positioned child at
// its sy: the start of the band beside floats there, as in Chromium (the
// right end in rtl: gal_labs_ puts the box's right edge there).
static void gal_absbeside_(gal_L *L, gal_lc const *c, i32 ch, f32 cl, f32 cw)
{
    gal_lb *A = &L->X[ch];
    b32 rtl = L->B[L->B[ch].parent].style->direction == GAL_DIRECTION_RTL;
    f32 l = c->bx + cl, r = c->bx + cl + cw;
    if (c->bfc && c->bfc->n) gal_band_(c->bfc, c->by + A->sy, c->by + A->sy + 0.001f, l, r, &l, &r);
    A->sx = (rtl ? r : l) - c->bx;
}

static f32 gal_lflow_(gal_L *L, i32 b, gal_lc const *c, b32 *collapsebottom)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    f32 cw = x->w - gal_pbh_(x);
    f32 top = x->border[0] + x->padding[0];
    f32 cl = x->border[3] + x->padding[3];
    if (X->ifc) {
        f32 h;
        gal_lifc_(L, b, c, &h);
        *collapsebottom = 0;
        X->bstrut.pos = X->bstrut.neg = 0;
        if (X->nit && L->B[b].nlines == 0 && h == 0) *collapsebottom = 1;
        return h;
    }
    b32 bfc = gal_isbfc_(L, b);
    b32 collapsetop = !bfc && !x->border[0] && !x->padding[0];
    b32 seen = 0;
    f32 cursor = top;
    gal_strut pend = {0, 0};
    i32 pendfloats[64], npf = 0, pendabs[64], npa = 0;
    f32 lastbase = -1;
    f32 cbh = c->cbh;
    // the content box height, for percentages of children
    f32 ccbh = gal_childcbh_(L, b, cbh);
    for (i32 ch = x->first; ch >= 0; ch = L->B[ch].next) {
        gal_box *y = &L->B[ch];
        if (y->kind == GAL_BOX_MARKER) continue;
        if (y->flags & GAL_BF_ABS) {
            L->X[ch].sx = cl;
            L->X[ch].sy = cursor + gal_sres_(pend);
            L->X[ch].srel = b;
            // its static position goes beside floats (once the waiting
            // ones are placed)
            if (npf && npa < 64) pendabs[npa++] = ch;
            else gal_absbeside_(L, c, ch, cl, cw);
            // an originally inline one: where text-align puts an empty
            // line's start (Blink)
            if (y->style->blockified && y->style->display != GAL_DISPLAY_LIST_ITEM) {
                i32 ta = x->style->text_align;
                b32 rtl = x->style->direction == GAL_DIRECTION_RTL;
                f32 sh = 0;
                if (ta == GAL_TEXTALIGN_CENTER || ta == GAL_TEXTALIGN_WEBKIT_CENTER) sh = cw / 2;
                else if (ta == GAL_TEXTALIGN_RIGHT || ta == GAL_TEXTALIGN_WEBKIT_RIGHT) sh = rtl ? 0 : cw;
                else if (ta == GAL_TEXTALIGN_LEFT || ta == GAL_TEXTALIGN_WEBKIT_LEFT) sh = rtl ? -cw : 0;
                else if (ta == GAL_TEXTALIGN_END) sh = rtl ? -cw : cw;
                L->X[ch].sx += sh;
            }
            continue;
        }
        if (y->flags & GAL_BF_FLOAT) {
            gal_lc fc;
            gal_zero_(&fc, (iz)sizeof(fc));
            fc.cbw = cw;
            fc.cbh = ccbh;
            gal_lbox_(L, ch, &fc);
            if (npf < 64) pendfloats[npf++] = ch;
            else {
                // too many waiting: place now
                f32 fw = y->margin[3] + y->w + y->margin[1], fh = y->margin[0] + y->h + y->margin[2];
                f32 ox, oy, yy = c->by + cursor + gal_sres_(pend), clr = gal_clearance_(c->bfc, y->style->clear);
                if (clr > yy) yy = clr;
                gal_placefloat_(L, c->bfc, fw, fh, y->style->float_ == GAL_FLOAT_RIGHT, yy, c->bx + cl, c->bx + cl + cw, &ox, &oy);
                y->x = ox - c->bx + y->margin[3];
                y->y = oy - c->by + y->margin[0];
            }
            continue;
        }
        // an in-flow block-level child
        gal_strut ts = gal_topstrut_(L, ch, cw, 0, 0);
        {
            // a clear inside it that will get clearance past floats here
            // (placed, or waiting: estimated where they will go) keeps its
            // margin out of the chain
            gal_strut s0 = pend;
            gal_sjoin_(&s0, ts);
            f32 hyp = c->by + cursor + gal_sres_(s0), fb = gal_clearance_(c->bfc, GAL_CLEAR_BOTH);
            for (i32 q = 0; q < npf; q++) {
                gal_box *f = &L->B[pendfloats[q]];
                f32 b1 = c->by + cursor + gal_sres_(pend) + f->margin[0] + f->h + f->margin[2];
                if (b1 > fb) fb = b1;
            }
            if (fb > hyp) ts = gal_topstrut_(L, ch, cw, 0, 1);
        }
        gal_strut s = pend;
        if (!(collapsetop && !seen)) gal_sjoin_(&s, ts);
        f32 yy = cursor + gal_sres_(s);
        // floats waiting for this position
        // (where the margins before them end: the next box's top margin
        // only counts while it still joins the parent's, as in Chromium)
        f32 fy0 = collapsetop && !seen ? yy : cursor + gal_sres_(pend);
        for (i32 q = 0; q < npf; q++) {
            gal_box *f = &L->B[pendfloats[q]];
            f32 fw = f->margin[3] + f->w + f->margin[1], fh = f->margin[0] + f->h + f->margin[2];
            f32 ox, oy, fy = c->by + fy0, clr = gal_clearance_(c->bfc, f->style->clear);
            if (clr > fy) fy = clr;
            gal_placefloat_(L, c->bfc, fw, fh, f->style->float_ == GAL_FLOAT_RIGHT, fy, c->bx + cl, c->bx + cl + cw, &ox, &oy);
            f->x = ox - c->bx + f->margin[3];
            f->y = oy - c->by + f->margin[0];
        }
        npf = 0;
        for (i32 q = 0; q < npa; q++) gal_absbeside_(L, c, pendabs[q], cl, cw);
        npa = 0;
        // clearance
        b32 cleared = 0;
        if (y->style->clear != GAL_CLEAR_NONE) {
            f32 clr = gal_clearance_(c->bfc, y->style->clear) - c->by;
            // the hypothetical position (top border edge) is below the floats?
            if (clr > yy) {
                // clearance: no collapsing with what comes before
                yy = clr;
                seen = 1;
                cleared = 1;
            }
        }
        b32 cbfc = gal_isbfc_(L, ch) || L->X[ch].replaced;
        f32 avail = cw;
        f32 xoff = 0;
        if (cbfc && c->bfc && c->bfc->n) {
            // a BFC root (or replaced box) goes beside floats, moving down
            // until it fits. Its margins may overlap the floats (as in
            // Chromium): its border box goes in the band intersected with
            // the container's content box less its margins.
            gal_blockwidth_(L, ch, cw, cw);
            f32 need = y->w;
            f32 ml = y->style->margin[3].kind != GAL_L_AUTO ? gal_lenpx_(&y->style->margin[3], cw) : 0;
            f32 mr = y->style->margin[1].kind != GAL_L_AUTO ? gal_lenpx_(&y->style->margin[1], cw) : 0;
            b32 autow = y->style->width.kind == GAL_L_AUTO;
            f32 c0 = c->bx + cl, c1 = c->bx + cl + cw;
            for (i32 guard = 0; guard < 10000; guard++) {
                f32 l, r;
                gal_band_(c->bfc, c->by + yy, c->by + yy + 0.01f, c0, c1, &l, &r);
                f32 x0 = c0 + ml, x1 = c1 - mr;
                if (l > c0 && l > x0) x0 = l;
                if (r < c1 && r < x1) x1 = r;
                if (x1 - x0 >= need - 0.01f || (autow && x1 - x0 > 0) || (l <= c0 && r >= c1)) {
                    // the width gal_blockwidth_ takes the margins from
                    avail = x1 - x0 + ml + mr;
                    xoff = x0 - ml - c0;
                    break;
                }
                f32 nb = gal_nextfloatbottom_(c->bfc, c->by + yy, c->by + yy + 0.01f);
                if (nb >= GAL_INF) break;
                yy = nb - c->by;
            }
        }
        gal_blockwidth_(L, ch, cw, avail);
        y->x = cl + xoff + y->margin[3];
        y->y = yy;
        gal_lc cc;
        gal_zero_(&cc, (iz)sizeof(cc));
        cc.cbw = cw;
        cc.cbh = ccbh;
        cc.bfc = c->bfc;
        cc.bx = c->bx + y->x;
        cc.by = c->by + y->y;
        gal_lbox_(L, ch, &cc);
        y = &L->B[ch];
        if (!cbfc && y->h == 0 && gal_isempty_(L, ch, cw)) {
            // margins collapse through it; at the top of a parent whose
            // top margin they join, they are already in the parent's (see
            // gal_topstrut_), so nothing is pending
            if (collapsetop && !seen) { y->y = cursor; continue; }
            if (cleared) {
                // placed by its clearance: its own margins collapse with
                // what follows, counted from above its top margin (as
                // Chromium does)
                cursor = yy - y->margin[0];
                pend.pos = pend.neg = 0;
                gal_sadd_(&pend, y->margin[0]);
                gal_sadd_(&pend, y->margin[2]);
                continue;
            }
            pend = s;
            gal_sjoin_(&pend, ts);
            gal_sadd_(&pend, y->margin[2]);
            continue;
        }
        if (y->baseline >= 0 && y->kind == GAL_BOX_BLOCK) {
            if (x->baseline < 0) x->baseline = y->y + y->baseline;
            if (L->X[ch].lastbase >= 0) lastbase = y->y + L->X[ch].lastbase;
        } else if (y->baseline >= 0 && x->baseline < 0) x->baseline = y->y + y->baseline;
        seen = 1;
        cursor = y->y + y->h;
        pend = L->X[ch].bstrut;
    }
    // floats still waiting
    for (i32 q = 0; q < npf; q++) {
        gal_box *f = &L->B[pendfloats[q]];
        f32 fw = f->margin[3] + f->w + f->margin[1], fh = f->margin[0] + f->h + f->margin[2];
        f32 ox, oy, fy = c->by + cursor + gal_sres_(pend), clr = gal_clearance_(c->bfc, f->style->clear);
        if (clr > fy) fy = clr;
        gal_placefloat_(L, c->bfc, fw, fh, f->style->float_ == GAL_FLOAT_RIGHT, fy, c->bx + cl, c->bx + cl + cw, &ox, &oy);
        f->x = ox - c->bx + f->margin[3];
        f->y = oy - c->by + f->margin[0];
    }
    for (i32 q = 0; q < npa; q++) gal_absbeside_(L, c, pendabs[q], cl, cw);
    X->lastbase = lastbase;
    b32 hauto = x->style->height.kind == GAL_L_AUTO || !gal_lendef_(&x->style->height, cbh);
    gal_len const *mnh = &x->style->min_height;
    b32 minh = mnh->kind == GAL_L_LEN && (mnh->px != 0 || (mnh->haspct && mnh->pct != 0));
    // (min-height does not stop it: gal_lbox2_ drops the child's margins
    // when min- or max-height changed the height, as Chromium does)
    (void)minh;
    b32 cb = !bfc && !x->border[2] && !x->padding[2] && hauto && !X->hset;
    *collapsebottom = cb;
    f32 end;
    if (cb && seen) {
        end = cursor;
        X->bstrut = pend;
    } else if (cb && !seen) {
        end = cursor;   // empty: margins collapse through (the parent joins them)
        X->bstrut = pend;
    } else {
        end = cursor + gal_sres_(pend);
        X->bstrut.pos = X->bstrut.neg = 0;
    }
    if (end < top) end = top;
    return end - top;
}
