// ----------------------------------------------------------------------
// Layout: the dispatcher, positioning, finishing, queries
// ----------------------------------------------------------------------

static void gal_lflex_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth);
static void gal_textall_(gal_L *L);
static void gal_ltable_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth);
static void gal_tablefix_(gal_L *L, i32 b);
static void gal_tablecollapse_(gal_L *L, i32 b);
static void gal_lgrid_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth);
static b32 gal_gridabscb_(gal_L *L, i32 grid, i32 child, f32 *x0, f32 *y0, f32 *w, f32 *h);

// Lay out box b: its width (unless the caller set it), its content, its
// height. Children are positioned relative to b.
static void gal_lbox2_(gal_L *L, i32 b, gal_lc const *c);
static f32 gal_lineclamp_(gal_L *L, i32 b, i32 nln0, f32 contenth);
static void gal_textoverflow_(gal_L *L, i32 b, i32 nln0);
static void gal_relpos_(gal_L *L, i32 b, i32 a, f32 *ox, f32 *oy);

// Lay out box b, reusing an earlier result when the same box was laid out
// under the same sizes. Flex, grid and table layouts measure an item (at
// its width, height auto) and then lay it out for real (at a definite
// height); nested containers would repeat that at every level, doubling
// the work per level. Each formatting context root (which floats outside
// cannot affect) keeps one result for each of the two kinds of call, so
// every box is laid out at most twice per distinct size. The box's
// subtree holds the state of its latest actual layout; a cached measure
// only reports sizes.
static void gal_lbox_(gal_L *L, i32 b, gal_lc const *c)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    if (!X->wset || X->replaced || !gal_isbfc_(L, b)) {
        X->lc[0].valid = X->lc[1].valid = 0;
        gal_lbox2_(L, b, c);
        return;
    }
    i32 slot = X->hset ? 1 : 0;
    gal_lcache *k = &X->lc[slot];
    f32 h = X->hset ? x->h : 0;
    if (k->valid && k->w == x->w && k->h == h && k->cbw == c->cbw && k->cbh == c->cbh) {
        x->h = k->outh;
        x->baseline = k->baseline;
        X->lastbase = k->lastbase;
        X->bstrut = k->bstrut;
        X->line0 = k->line0;
        X->wset = X->hset = 0;
        return;
    }
    f32 w = x->w;
    gal_lbox2_(L, b, c);
    x = &L->B[b];
    // a measure lays the subtree out again: the real layout kept in slot 1
    // no longer describes it (a flex item measured at its line's width
    // kept its children placed for that width)
    if (!slot) L->X[b].lc[1].valid = 0;
    k = &L->X[b].lc[slot];
    k->valid = 1;
    k->w = w;
    k->h = h;
    k->cbw = c->cbw;
    k->cbh = c->cbh;
    k->outh = x->h;
    k->baseline = x->baseline;
    k->lastbase = L->X[b].lastbase;
    k->bstrut = L->X[b].bstrut;
    k->line0 = L->X[b].line0;
}

static void gal_lbox2_(gal_L *L, i32 b, gal_lc const *c)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_cstyle const *s = x->style;
    if (!X->wset) {
        gal_edges_(x, c->cbw);
        if (X->replaced) {}
        else if ((x->flags & (GAL_BF_FLOAT | GAL_BF_ABS | GAL_BF_INLINE)) || x->parent < 0 ||
                 (x->parent >= 0 && (L->B[x->parent].kind == GAL_BOX_FLEX || L->B[x->parent].kind == GAL_BOX_GRID ||
                                     L->B[x->parent].kind == GAL_BOX_CUSTOM))) {
            if (x->parent < 0) gal_blockwidth_(L, b, c->cbw, c->cbw);
            else gal_shrinkwidth_(L, b, c->cbw, c->cbw);
        } else gal_blockwidth_(L, b, c->cbw, c->cbw);
    }
    x = &L->B[b];
    if (X->replaced) {
        f32 w, h;
        gal_replacedsizes_(L, b, c->cbw, c->cbh, &w, &h);
        if (X->wset) w = x->w;
        if (X->hset) h = x->h;
        x->w = w;
        x->h = h;
        x->baseline = -1;
        if (X->ctlbase == -2) x->baseline = h;
        else if (X->ctlbase == -3) x->baseline = h - 6;   // (a color well: its swatch's bottom)
        else if (X->ctlbase >= 0) {
            // a form control's text baseline, its line centred in the content box
            f32 ch = h - gal_pbv_(x);
            gal_metrics fm;
            gal_zero_(&fm, (iz)sizeof(fm));
            gal_hostmetrics_(L->cx, s->font, s->font_size, &fm);
            f32 lh = fm.ascent + fm.descent + fm.linegap;
            f32 off = (ch - lh) / 2;
            x->baseline = x->border[0] + x->padding[0] + off + X->ctlbase;
        }
        X->bstrut.pos = X->bstrut.neg = 0;
        gal_sadd_(&X->bstrut, x->margin[2]);
        X->wset = X->hset = 0;
        return;
    }
    f32 contenth = 0;
    b32 cbottom = 0;
    gal_bfc own;
    gal_zero_(&own, (iz)sizeof(own));
    own.lasttop = -GAL_INF;
    gal_lc cc = *c;
    b32 bfc = gal_isbfc_(L, b);
    if (bfc) {
        cc.bfc = &own;
        cc.bx = cc.by = 0;
    }
    x->baseline = -1;
    X->lastbase = -1;
    i32 nln0 = L->nln;
    switch (x->kind) {
    case GAL_BOX_FLEX: gal_lflex_(L, b, &cc, &contenth); break;
    case GAL_BOX_GRID: gal_lgrid_(L, b, &cc, &contenth); break;
    case GAL_BOX_TABLE: gal_ltable_(L, b, &cc, &contenth); break;
    case GAL_BOX_CUSTOM: {
        struct gal_ctxx *XX = L->cx->x;
        i32 k = s->display - GAL_DISPLAY_CUSTOM;
        f32 h0 = gal_boxsize_(x, &s->height, c->cbh, 0);
        f32 w = x->w - gal_pbh_(x), h = 0;
        if (XX && k >= 0 && k < XX->ndisp) XX->disp[k].fn(XX->disp[k].ctx, L, b, w, h0 >= 0 ? h0 - gal_pbv_(x) : -1, &w, &h);
        contenth = h;
        break;
    }
    default:
        if (gal_ismulticol_(L, b)) gal_lmulticol_(L, b, &cc, &contenth);
        else contenth = gal_lflow_(L, b, &cc, &cbottom);
        break;
    }
    x = &L->B[b];
    if (s->line_clamp > 0 && s->webkit_box && x->kind == GAL_BOX_BLOCK) contenth = gal_lineclamp_(L, b, nln0, contenth);
    if (s->text_overflow == GAL_TEXTOVERFLOW_ELLIPSIS && s->overflow_x != GAL_OVERFLOW_VISIBLE && x->kind == GAL_BOX_BLOCK)
        gal_textoverflow_(L, b, nln0);
    // the first line laid out inside (list markers sit beside it): the
    // first of the new lines still current for its container
    X->line0 = -1;
    for (i32 l = nln0; l < L->nln; l++) {
        gal_box *o = &L->B[L->ln[l].box];
        if (l >= o->line && l < o->line + o->nlines) { X->line0 = l; break; }
    }
    // the height
    f32 h;
    if (X->hset) h = x->h;
    else {
        h = gal_boxsize_(x, &s->height, c->cbh, 0);
        b32 fromratio = 0;
        if (h < 0 && s->aspect_ratio > 0 && !s->aspect_auto) {
            h = (x->w - gal_pbh_(x)) / s->aspect_ratio + gal_pbv_(x);
            if (s->box_sizing == GAL_BOXSIZING_BORDER_BOX) h = x->w / s->aspect_ratio;
            fromratio = 1;
        }
        f32 ch = contenth;
        if (s->contain & GAL_CONTAIN_SIZE) ch = 0;   // size containment: sized as if empty
        if (bfc && x->kind == GAL_BOX_BLOCK) {
            // a BFC root's auto height includes its floats
            f32 top = x->border[0] + x->padding[0];
            for (i32 q = 0; q < own.n; q++) if (own.f[q].y1 - top > ch) ch = own.f[q].y1 - top;
        }
        f32 auto_h = ch + gal_pbv_(x);
        if (s->height.kind == GAL_L_STRETCH && c->cbh >= 0) h = c->cbh - x->margin[0] - x->margin[2];
        if (h < 0) h = auto_h;
        // a height from aspect-ratio grows to the content when min-height
        // is auto and the content is not scrolled (css-sizing-4 5.1)
        if (fromratio && s->min_height.kind == GAL_L_AUTO && !(x->flags & GAL_BF_SCROLL) && h < auto_h) h = auto_h;
        f32 fill = gal_quirkfill_(L, b, c->cbh);
        if (fill > h) h = fill;
        h = gal_clamph_(x, h, c->cbh);
        // min-, max- and fit-content in min/max-height mean the content height
        gal_len const *mx = &s->max_height, *mn = &s->min_height;
        b32 kmx = mx->kind == GAL_L_MIN_CONTENT || mx->kind == GAL_L_MAX_CONTENT || mx->kind == GAL_L_FIT_CONTENT;
        b32 kmn = mn->kind == GAL_L_MIN_CONTENT || mn->kind == GAL_L_MAX_CONTENT || mn->kind == GAL_L_FIT_CONTENT;
        if (kmx && h > auto_h) h = auto_h;
        if (kmn && h < auto_h) h = auto_h;
        if (mx->kind == GAL_L_STRETCH && c->cbh >= 0 && h > c->cbh - x->margin[0] - x->margin[2]) h = c->cbh - x->margin[0] - x->margin[2];
        if (mn->kind == GAL_L_STRETCH && c->cbh >= 0 && h < c->cbh - x->margin[0] - x->margin[2]) h = c->cbh - x->margin[0] - x->margin[2];
        if (h < gal_pbv_(x)) h = gal_pbv_(x);
        if (x->kind == GAL_BOX_TABLE && h < auto_h) h = auto_h;   // a table never clips its rows
        // a height min- or max-height changed keeps its last child's bottom
        // margin from collapsing through it (and that margin is dropped)
        if (cbottom && h != auto_h) cbottom = 0;
    }
    x->h = h;
    if (cbottom) gal_sadd_(&X->bstrut, x->margin[2]);
    else { X->bstrut.pos = X->bstrut.neg = 0; gal_sadd_(&X->bstrut, x->margin[2]); }
    X->wset = X->hset = 0;
}

// An ellipsis at the end of line ln, cutting code points from the end of
// its last run (then whole earlier runs) until it fits before right.
// past: runs starting at or after right stay as they are (text-overflow:
// the host clips them).
static void gal_ellipsize_(gal_L *L, i32 line, f32 right, b32 past)
{
    for (i32 r = L->nrn - 1; r >= 0; r--) {
        gal_run *rn = &L->rn[r];
        if (rn->line != line) continue;
        if (past && rn->x >= right - 0.01f) continue;
        gal_str el = {"\xe2\x80\xa6", 3};
        f32 ew;
        gal_hostmeasure_(L->cx, rn->font, rn->size, &el, 1, &ew);
        while (rn->text.len > 0 && rn->x + rn->w + ew > right + 0.01f) {
            iz k = rn->text.len - 1;
            while (k > 0 && ((u8)rn->text.data[k] & 0xc0) == 0x80) k--;
            rn->text.len = k;
            rn->len = rn->len > (i32)(rn->text.len) ? (i32)rn->text.len : rn->len;
            f32 w;
            gal_hostmeasure_(L->cx, rn->font, rn->size, &rn->text, 1, &w);
            rn->w = w + (rn->text.len ? L->B[rn->box].style->letter_spacing * (f32)gal_cpcount_(rn->text) : 0);
        }
        // trailing spaces left at the cut do not stay before the ellipsis
        while (rn->text.len > 0 && rn->text.data[rn->text.len - 1] == ' ') {
            rn->text.len--;
            gal_hostmeasure_(L->cx, rn->font, rn->size, &rn->text, 1, &rn->w);
        }
        if (rn->text.len == 0 && rn->x + ew > right + 0.01f) { rn->w = 0; continue; }   // keep cutting earlier runs
        rn->ellipsis = 1;
        rn->hyphen = 0;
        break;
    }
}

// text-overflow: ellipsis on a block container that clips: each of its
// lines that overflows the content box ends in an ellipsis.
static void gal_textoverflow_(gal_L *L, i32 b, i32 nln0)
{
    for (i32 l = nln0; l < L->nln; l++) {
        gal_line *ln = &L->ln[l];
        gal_box *o = &L->B[ln->box];
        if (!(l >= o->line && l < o->line + o->nlines) || ln->h <= 0) continue;   // stale or empty
        if (ln->box != b && !((o->flags & GAL_BF_ANON) && o->parent == b)) continue;
        f32 right = ln->x + ln->w, end = right;
        for (i32 r = 0; r < L->nrn; r++) if (L->rn[r].line == l && L->rn[r].x + L->rn[r].w > end) end = L->rn[r].x + L->rn[r].w;
        if (end > right + 0.01f) gal_ellipsize_(L, l, right, 1);
    }
}

// line-clamp (on a vertical -webkit-box, laid out as a block): the
// content height ends after the clamp's last line, which ends in an
// ellipsis when more lines follow. Lines after it stay (they overflow).
// Returns the content height.
static f32 gal_lineclamp_(gal_L *L, i32 b, i32 nln0, f32 contenth)
{
    gal_box *x = &L->B[b];
    i32 want = x->style->line_clamp, n = 0, last = -1;
    b32 more = 0;
    for (i32 l = nln0; l < L->nln; l++) {
        gal_line *ln = &L->ln[l];
        gal_box *o = &L->B[ln->box];
        if (!(l >= o->line && l < o->line + o->nlines) || ln->h <= 0) continue;   // stale or empty
        if (n == want) { more = 1; break; }
        n++;
        last = l;
    }
    if (!more || last < 0) return contenth;
    gal_line *ln = &L->ln[last];
    f32 ox, oy;
    gal_relpos_(L, ln->box, b, &ox, &oy);
    f32 bot = oy + ln->y + ln->h;   // the clamp line's bottom, in b
    f32 ch = bot - x->border[0] - x->padding[0];
    // blocks between it and b end there too; in-flow boxes after them
    // move up by what they lost
    for (i32 a = ln->box; a >= 0 && a != b; a = L->B[a].parent) {
        gal_box *y = &L->B[a];
        f32 ax, ay;
        gal_relpos_(L, a, b, &ax, &ay);
        f32 nh = bot - ay + y->padding[2] + y->border[2];
        if (nh >= y->h) continue;
        f32 dy = y->h - nh;
        y->h = nh;
        for (i32 q = y->next; q >= 0; q = L->B[q].next)
            if (!(L->B[q].flags & (GAL_BF_ABS | GAL_BF_FLOAT)) && L->X[q].relto == y->parent) L->B[q].y -= dy;
    }
    gal_ellipsize_(L, last, ln->x + ln->w, 0);
    return ch < contenth ? ch : contenth;
}

// ---- absolute positioning ----

// Position of box b's border box relative to box a (an ancestor through
// relto links, all already final).
static void gal_relpos_(gal_L *L, i32 b, i32 a, f32 *ox, f32 *oy)
{
    f32 x = 0, y = 0;
    i32 q = b;
    for (i32 guard = 0; q >= 0 && q != a && guard < GAL_MAX_DEPTH * 4; guard++) {
        x += L->B[q].x;
        y += L->B[q].y;
        q = L->X[q].relto;
    }
    *ox = x;
    *oy = y;
}

// The containing block of an absolutely positioned box: the nearest
// positioned ancestor, or transformed one (-1: the initial containing
// block). For fixed boxes, only a transformed ancestor.
static i32 gal_abscb_(gal_L *L, i32 b)
{
    b32 fixed = L->B[b].style->position == GAL_POSITION_FIXED;
    for (i32 p = L->B[b].parent; p >= 0; p = L->B[p].parent) {
        gal_box const *y = &L->B[p];
        if (y->kind == GAL_BOX_TEXT) continue;
        // transforms, filters and layout or paint containment make a
        // containing block for absolute and fixed descendants
        b32 tf = y->kind != GAL_BOX_INLINE && (gal_hastransform_(y->style) || y->style->nfilter || y->style->nbackdrop_filter ||
                                               (y->style->contain & (GAL_CONTAIN_LAYOUT | GAL_CONTAIN_PAINT)));
        if (tf || (!fixed && y->style->position != GAL_POSITION_STATIC)) return p;
    }
    return -1;
}

// Where a value of justify-content or *-self puts a box of size sz in
// free room: 0 start, 1 centre, 2 end (flex reversed: flex-start is the
// far end). For the static position of absolutely positioned children of
// flex and grid containers.
static f32 gal_staticalign_(i32 a, f32 free, b32 rev)
{
    a &= 0x1f;
    switch (a) {
    case GAL_ALIGN_CENTER: case GAL_ALIGN_SPACE_AROUND: case GAL_ALIGN_SPACE_EVENLY: return free / 2;
    case GAL_ALIGN_FLEX_END: return rev ? 0 : free;
    case GAL_ALIGN_FLEX_START: return rev ? free : 0;
    case GAL_ALIGN_END: case GAL_ALIGN_SELF_END: case GAL_ALIGN_RIGHT: return free;
    default: return 0;
    }
}

// The offset of an absolutely positioned child's static position inside
// its flex or grid container p (CSS Flexbox 4.1, Grid 10.2: placed as the
// sole item, aligned), from the start the container's layout recorded:
// its content box for flex, its padding box for grid.
static void gal_staticoff_(gal_L *L, i32 b, i32 p, f32 *dx, f32 *dy)
{
    gal_box const *x = &L->B[b], *y = &L->B[p];
    gal_cstyle const *s = x->style, *ps = y->style;
    f32 mw = x->margin[3] + x->w + x->margin[1], mh = x->margin[0] + x->h + x->margin[2];
    *dx = *dy = 0;
    if (y->kind == GAL_BOX_FLEX) {
        f32 cw = y->w - gal_pbh_(y), ch = y->h - gal_pbv_(y);
        b32 row = ps->flex_direction == GAL_FLEXDIR_ROW || ps->flex_direction == GAL_FLEXDIR_ROW_REVERSE;
        b32 rev = ps->flex_direction == GAL_FLEXDIR_ROW_REVERSE || ps->flex_direction == GAL_FLEXDIR_COLUMN_REVERSE;
        i32 as = s->align_self & 0x1f;
        if (as == GAL_ALIGN_AUTO) as = ps->align_items & 0x1f;
        // normal and stretch act as flex-start (which reversing flips)
        i32 jc = ps->justify_content & 0x1f;
        if (jc == GAL_ALIGN_NORMAL || jc == GAL_ALIGN_STRETCH) jc = GAL_ALIGN_FLEX_START;
        if (as == GAL_ALIGN_NORMAL || as == GAL_ALIGN_STRETCH) as = GAL_ALIGN_FLEX_START;
        f32 m = gal_staticalign_(jc, (row ? cw - mw : ch - mh), rev);
        f32 c = gal_staticalign_(as, (row ? ch - mh : cw - mw), ps->flex_wrap == GAL_FLEXWRAP_WRAP_REVERSE);
        *dx = row ? m : c;
        *dy = row ? c : m;
    } else if (y->kind == GAL_BOX_GRID) {
        f32 pw = y->w - y->border[1] - y->border[3], ph = y->h - y->border[0] - y->border[2];
        i32 js = s->justify_self & 0x1f, as = s->align_self & 0x1f;
        if (js == GAL_ALIGN_AUTO) js = ps->justify_items & 0x1f;
        if (as == GAL_ALIGN_AUTO) as = ps->align_items & 0x1f;
        // the grid recorded its content box start; the area is the padding box
        *dx = gal_staticalign_(js, pw - mw, 0) - y->padding[3];
        *dy = gal_staticalign_(as, ph - mh, 0) - y->padding[0];
    }
}

static void gal_labs_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_cstyle const *s = x->style;
    i32 cb = gal_abscb_(L, b);
    // the containing block: the padding box of cb, or the viewport
    f32 cbx = 0, cby = 0, cbw = L->icbw, cbh = L->icbh;
    i32 root = 0;
    if (cb >= 0) {
        gal_box *y = &L->B[cb];
        if (y->kind == GAL_BOX_INLINE) {
            // an inline containing block: the box around its first and last
            // fragments (enough for the common single-line case)
            // (fragments are counted per box only when layout finishes:
            // find its first and last current ones)
            i32 k0 = -1, k1 = -1;
            for (i32 f = 0; f < L->nfr; f++) {
                if (L->fr[f].box != cb) continue;
                i32 l = L->fr[f].line;
                gal_box const *o = l >= 0 ? &L->B[L->ln[l].box] : 0;
                if (!o || l < o->line || l >= o->line + o->nlines) continue;
                if (k0 < 0) k0 = f;
                k1 = f;
            }
            if (k0 >= 0) {
                gal_frag *f0 = &L->fr[k0], *f1 = &L->fr[k1];
                cbx = f0->x + y->border[3];
                cby = f0->y + y->border[0];
                cbw = f1->x + f1->w - f0->x - y->border[3] - y->border[1];
                cbh = f0->h - y->border[0] - y->border[2];
            }
        } else if (y->kind == GAL_BOX_GRID && gal_gridabscb_(L, cb, b, &cbx, &cby, &cbw, &cbh)) {
            // a grid area
        } else {
            cbx = y->border[3];
            cby = y->border[0];
            cbw = y->w - y->border[1] - y->border[3];
            cbh = y->h - y->border[0] - y->border[2];
        }
    }
    (void)root;
    // the static position in the containing block's coordinates
    f32 sx = X->sx, sy = X->sy;
    i32 srel = X->srel >= 0 ? X->srel : x->parent;
    if (srel >= 0) {
        f32 ax, ay, bx2 = 0, by2 = 0;
        gal_relpos_(L, srel, -1, &ax, &ay);
        if (cb >= 0) gal_relpos_(L, cb, -1, &bx2, &by2);
        sx += ax - bx2;
        sy += ay - by2;
        if (cb >= 0 && L->B[cb].kind == GAL_BOX_INLINE) { sx -= 0; }
    }
    sx -= cbx;
    sy -= cby;
    gal_edges_(x, cbw);
    b32 la = s->inset[3].kind == GAL_L_AUTO, ra = s->inset[1].kind == GAL_L_AUTO;
    b32 ta = s->inset[0].kind == GAL_L_AUTO, ba = s->inset[2].kind == GAL_L_AUTO;
    f32 left = la ? 0 : gal_lenpx_(&s->inset[3], cbw), right = ra ? 0 : gal_lenpx_(&s->inset[1], cbw);
    f32 top = ta ? 0 : gal_lenpx_(&s->inset[0], cbh), bottom = ba ? 0 : gal_lenpx_(&s->inset[2], cbh);
    b32 mla = s->margin[3].kind == GAL_L_AUTO, mra = s->margin[1].kind == GAL_L_AUTO;
    b32 mta = s->margin[0].kind == GAL_L_AUTO, mba = s->margin[2].kind == GAL_L_AUTO;
    // horizontal (CSS 2.1 10.3.7)
    f32 w;
    if (X->replaced) {
        f32 rw, rh;
        gal_replacedsizes_(L, b, cbw, cbh, &rw, &rh);
        w = rw;
    } else {
        w = gal_boxsize_(x, &s->width, cbw, 1);
        if (w < 0 && !la && !ra && s->width.kind == GAL_L_AUTO) {
            w = cbw - left - right - x->margin[1] - x->margin[3];
            w = gal_clampw_(L, b, w, cbw);
        } else if (w < 0) {
            f32 av = cbw - (la ? 0 : left) - (ra ? 0 : right);
            if (la && !ra) av = cbw - right - (sx > 0 ? 0 : 0);
            gal_shrinkwidth_(L, b, cbw, av);
            w = x->w;
        } else w = gal_clampw_(L, b, w, cbw);
    }
    f32 xx;
    if (la && ra) {
        // block flow records an rtl static position as the right edge
        i32 p = x->parent;
        b32 rtlblock = p >= 0 && X->srel == p && L->B[p].kind == GAL_BOX_BLOCK && !L->X[p].ifc &&
                       L->B[p].style->direction == GAL_DIRECTION_RTL;
        xx = rtlblock ? sx - w - x->margin[1] : sx + x->margin[3];
    }
    else if (la) xx = cbw - right - x->margin[1] - w;
    else if (ra || (!mla && !mra)) xx = left + x->margin[3];
    else {
        f32 rest = cbw - left - right - w;
        if (mla && mra) {
            f32 m = rest / 2;
            if (m < 0) m = 0;
            x->margin[3] = m;
            x->margin[1] = rest - m;
        } else if (mla) x->margin[3] = rest - x->margin[1];
        else x->margin[1] = rest - x->margin[3];
        xx = left + x->margin[3];
    }
    x->w = w;
    X->wset = 1;
    // lay out the content at that width, then the vertical placement
    gal_lc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.cbw = cbw;
    c.cbh = cbh;
    f32 hspec = X->replaced ? -1 : gal_boxsize_(x, &s->height, cbh, 0);
    if (hspec < 0 && !ta && !ba && s->height.kind == GAL_L_AUTO && !X->replaced) {
        hspec = cbh - top - bottom - x->margin[0] - x->margin[2];
        hspec = gal_clamph_(x, hspec, cbh);
        x->h = hspec;
        X->hset = 1;
    }
    gal_lbox_(L, b, &c);
    x = &L->B[b];
    if ((la && ra) || (ta && ba)) {
        i32 p = x->parent;
        if (p >= 0 && X->srel == p && (L->B[p].kind == GAL_BOX_FLEX || L->B[p].kind == GAL_BOX_GRID)) {
            f32 dx, dy;
            gal_staticoff_(L, b, p, &dx, &dy);
            if (la && ra) xx += dx;
            if (ta && ba) sy += dy;
        }
    }
    f32 h = x->h, yy;
    if (ta && ba) yy = sy + x->margin[0];
    else if (ta) yy = cbh - bottom - x->margin[2] - h;
    else if (ba || (!mta && !mba)) yy = top + x->margin[0];
    else {
        f32 rest = cbh - top - bottom - h;
        if (mta && mba) { x->margin[0] = rest / 2; x->margin[2] = rest - rest / 2; }
        else if (mta) x->margin[0] = rest - x->margin[2];
        else x->margin[2] = rest - x->margin[0];
        yy = top + x->margin[0];
    }
    x->x = xx + cbx;
    x->y = yy + cby;
    X->relto = cb;
}

// ---- finishing ----

// Sticky offsets at scroll 0: a box whose inset edge starts nearer its
// scrollport's edge than the inset moves away from it, as far as its
// containing block (the parent's content box) lets its margin box go.
static void gal_stickyoffset_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    i32 p = x->parent;
    if (p < 0 || x->kind == GAL_BOX_INLINE) return;
    // the scrollport: the nearest scroll container, or the viewport (the
    // root's and body's overflow belong to the viewport)
    i32 sc = -1;
    for (i32 q = p; q > 0; q = L->B[q].parent)
        if ((L->B[q].flags & GAL_BF_SCROLL) && !(L->B[q].parent == 0 && !(L->B[0].flags & GAL_BF_SCROLL))) { sc = q; break; }
    f32 bx, by, px, py, sx0 = 0, sy0 = 0, sw = L->icbw, sh = L->icbh;
    gal_relpos_(L, b, -1, &bx, &by);
    gal_relpos_(L, p, -1, &px, &py);
    if (sc >= 0) {
        gal_box *y = &L->B[sc];
        gal_relpos_(L, sc, -1, &sx0, &sy0);
        // its content box (Chromium deflates the scrollport by the padding)
        sx0 += y->border[3] + y->padding[3]; sy0 += y->border[0] + y->padding[0];
        sw = y->w - gal_pbh_(y);
        sh = y->h - gal_pbv_(y);
    }
    gal_box *y = &L->B[p];
    // the containing block's content box, in page coordinates
    f32 c0x = px + y->border[3] + y->padding[3], c1x = px + y->w - y->border[1] - y->padding[1];
    f32 c0y = py + y->border[0] + y->padding[0], c1y = py + y->h - y->border[2] - y->padding[2];
    f32 dx = 0, dy = 0;
    if (s->inset[0].kind != GAL_L_AUTO) {
        f32 lim = sy0 + gal_lenpx_(&s->inset[0], sh);
        if (by < lim) dy = lim - by;
        f32 room = c1y - (by + x->h + x->margin[2]);
        if (dy > room) dy = room > 0 ? room : 0;
    } else if (s->inset[2].kind != GAL_L_AUTO) {
        f32 lim = sy0 + sh - gal_lenpx_(&s->inset[2], sh);
        if (by + x->h > lim) dy = lim - (by + x->h);
        f32 room = c0y - (by - x->margin[0]);
        if (dy < room) dy = room < 0 ? room : 0;
    }
    if (s->inset[3].kind != GAL_L_AUTO) {
        f32 lim = sx0 + gal_lenpx_(&s->inset[3], sw);
        if (bx < lim) dx = lim - bx;
        // (the specified right margin: a block's used one fills the line)
        f32 mr = s->margin[1].kind == GAL_L_AUTO ? 0 : gal_lenpx_(&s->margin[1], c1x - c0x);
        f32 room = c1x - (bx + x->w + mr);
        if (dx > room) dx = room > 0 ? room : 0;
    }
    x->x += dx;
    x->y += dy;
}

// Relative and sticky offsets (sticky: as at scroll 0).
static void gal_reloffset_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    if (s->position == GAL_POSITION_STICKY) { gal_stickyoffset_(L, b); return; }
    if (s->position != GAL_POSITION_RELATIVE) return;
    i32 p = x->parent;
    f32 cbw = p >= 0 ? L->B[p].w - gal_pbh_(&L->B[p]) : L->icbw;
    f32 cbh = p >= 0 ? L->B[p].h - gal_pbv_(&L->B[p]) : L->icbh;
    f32 dx = 0, dy = 0;
    if (s->inset[3].kind != GAL_L_AUTO) dx = gal_lenpx_(&s->inset[3], cbw);
    else if (s->inset[1].kind != GAL_L_AUTO) dx = -gal_lenpx_(&s->inset[1], cbw);
    if (s->inset[0].kind != GAL_L_AUTO) {
        if (gal_lendef_(&s->inset[0], p >= 0 && L->B[p].style->height.kind == GAL_L_AUTO ? -1 : cbh)) dy = gal_lenpx_(&s->inset[0], cbh);
    } else if (s->inset[2].kind != GAL_L_AUTO) {
        if (gal_lendef_(&s->inset[2], p >= 0 && L->B[p].style->height.kind == GAL_L_AUTO ? -1 : cbh)) dy = -gal_lenpx_(&s->inset[2], cbh);
    }
    if (x->kind == GAL_BOX_INLINE) {
        for (i32 f = x->frag; f < x->frag + x->nfrags; f++) { L->fr[f].x += dx; L->fr[f].y += dy; }
        // its content moves with it: runs and atomics inside it
        L->X[b].sx = dx;
        L->X[b].sy = dy;
        return;
    }
    x->x += dx;
    x->y += dy;
}

// Make every position absolute (page coordinates), in tree order.
// Whether inline box b holds an in-flow block-level box (through inline
// boxes only).
static b32 gal_spansblock_(gal_L const *L, i32 b)
{
    for (i32 c = L->B[b].first; c >= 0; c = L->B[c].next) {
        gal_box const *y = &L->B[c];
        if (y->kind == GAL_BOX_TEXT || y->kind == GAL_BOX_BR || (y->flags & (GAL_BF_ABS | GAL_BF_FLOAT))) continue;
        if (!(y->flags & GAL_BF_INLINE)) return 1;
        if (y->kind == GAL_BOX_INLINE && gal_spansblock_(L, c)) return 1;
    }
    return 0;
}

static void gal_finish_(gal_L *L)
{
    // drop lines (and their runs and fragments) left by earlier layouts of
    // boxes laid out again (flex and grid measure, then lay out)
    {
        i32 *map = NEW(L->t, L->nln + 1, i32), k = 0;
        for (i32 l = 0; l < L->nln; l++) {
            gal_box *o = &L->B[L->ln[l].box];
            b32 keep = l >= o->line && l < o->line + o->nlines;
            map[l] = keep ? k : -1;
            if (keep) L->ln[k++] = L->ln[l];
        }
        for (i32 b = 0; b < L->nb; b++) {
            gal_box *o = &L->B[b];
            if (o->nlines > 0) o->line = map[o->line];
        }
        L->nln = k;
        k = 0;
        for (i32 r = 0; r < L->nrn; r++) {
            i32 l = L->rn[r].line;
            if (l < 0 || map[l] < 0) continue;
            L->rn[k] = L->rn[r];
            L->rn[k++].line = map[l];
        }
        L->nrn = k;
        k = 0;
        for (i32 f = 0; f < L->nfr; f++) {
            i32 l = L->fr[f].line;
            if (l < 0 || map[l] < 0) continue;
            L->fr[k] = L->fr[f];
            L->fr[k++].line = map[l];
        }
        L->nfr = k;
    }
    // fragments per inline box, runs per text box. An inline-block's
    // content is laid out while its line is built, so its runs land
    // between those of the text around it: group them by box (stable,
    // keeping line order) so each box's are contiguous
    if (L->nrn > 1 || L->nfr > 1) {
        i32 *cnt = NEW(L->t, L->nb + 1, i32);
        gal_run *rt = NEW(L->t, L->nrn + 1, gal_run);
        for (i32 r = 0; r < L->nrn; r++) cnt[L->rn[r].box + 1]++;
        for (i32 b = 0; b < L->nb; b++) cnt[b + 1] += cnt[b];
        for (i32 r = 0; r < L->nrn; r++) rt[cnt[L->rn[r].box]++] = L->rn[r];
        for (i32 r = 0; r < L->nrn; r++) L->rn[r] = rt[r];
        for (i32 b = 0; b <= L->nb; b++) cnt[b] = 0;
        gal_frag *ft = NEW(L->t, L->nfr + 1, gal_frag);
        for (i32 f = 0; f < L->nfr; f++) cnt[L->fr[f].box + 1]++;
        for (i32 b = 0; b < L->nb; b++) cnt[b + 1] += cnt[b];
        for (i32 f = 0; f < L->nfr; f++) ft[cnt[L->fr[f].box]++] = L->fr[f];
        for (i32 f = 0; f < L->nfr; f++) L->fr[f] = ft[f];
    }
    for (i32 f = 0; f < L->nfr; f++) {
        gal_box *y = &L->B[L->fr[f].box];
        if (y->nfrags == 0) y->frag = f;
        y->nfrags++;
    }
    for (i32 r = 0; r < L->nrn; r++) {
        gal_box *y = &L->B[L->rn[r].box];
        if (y->nruns == 0) y->run = r;
        y->nruns++;
    }
    // relative offsets (inline boxes shift their fragments)
    for (i32 b = 0; b < L->nb; b++) {
        L->X[b].sx = L->X[b].sy = 0;
        if (L->B[b].parent >= 0 || b == 0) gal_reloffset_(L, b);
    }
    // absolute positions: preorder walk with an explicit stack
    i32 *stk = NEW(L->t, L->nb + 1, i32);
    f32 *ax = NEW(L->t, L->nb + 1, f32), *ay = NEW(L->t, L->nb + 1, f32);
    u8 *done = NEW(L->t, L->nb + 1, u8);
    // inline boxes' relative shifts apply to everything inside them
    f32 *ix = NEW(L->t, L->nb + 1, f32), *iy = NEW(L->t, L->nb + 1, f32);
    i32 sp = 0;
    if (L->nb) stk[sp++] = 0;
    while (sp) {
        i32 b = stk[--sp];
        gal_box *x = &L->B[b];
        i32 r = L->X[b].relto;
        f32 px = 0, py = 0, sx = 0, sy = 0;
        if (r >= 0) { px = ax[r]; py = ay[r]; }
        if (x->parent >= 0) { sx = ix[x->parent]; sy = iy[x->parent]; }
        if (x->flags & GAL_BF_ABS) { sx = sy = 0; }
        ix[b] = sx + (x->kind == GAL_BOX_INLINE ? L->X[b].sx : 0);
        iy[b] = sy + (x->kind == GAL_BOX_INLINE ? L->X[b].sy : 0);
        if (x->kind == GAL_BOX_INLINE || x->kind == GAL_BOX_TEXT) {
            // positioned by fragments; children are relative to the block
            ax[b] = px;
            ay[b] = py;
        } else {
            x->x += px + sx;
            x->y += py + sy;
            ax[b] = x->x;
            ay[b] = x->y;
        }
        done[b] = 1;
        // children in reverse so they pop in order
        for (i32 c = x->last; c >= 0; c = L->B[c].prev) {
            // inline and text boxes are relative to their block container
            if (L->B[c].kind == GAL_BOX_INLINE || L->B[c].kind == GAL_BOX_TEXT || L->B[c].kind == GAL_BOX_BR ||
                ((L->B[c].flags & GAL_BF_INLINE) && x->kind == GAL_BOX_INLINE)) {
                // relative to the nearest block ancestor
                i32 blk = b;
                while (blk >= 0 && (L->B[blk].kind == GAL_BOX_INLINE)) blk = L->B[blk].parent;
                if (!(L->B[c].flags & GAL_BF_ABS) && !(L->B[c].flags & GAL_BF_FLOAT)) L->X[c].relto = blk;
            }
            if ((L->B[c].flags & GAL_BF_FLOAT) && x->kind == GAL_BOX_INLINE) {
                i32 blk = b;
                while (blk >= 0 && L->B[blk].kind == GAL_BOX_INLINE) blk = L->B[blk].parent;
                L->X[c].relto = blk;
            }
            stk[sp++] = c;
        }
    }
    // lines, fragments, runs: relative to their block container
    for (i32 l = 0; l < L->nln; l++) {
        gal_line *ln = &L->ln[l];
        ln->x += ax[ln->box];
        ln->y += ay[ln->box];
        ln->baseline += ay[ln->box];
    }
    for (i32 f = 0; f < L->nfr; f++) {
        gal_frag *fr = &L->fr[f];
        i32 blk = L->ln[fr->line].box;
        fr->x += ax[blk];
        fr->y += ay[blk];
        // nested relative inline offsets of the box's ancestors
        i32 pb = L->B[fr->box].parent;
        if (pb >= 0) { fr->x += ix[pb]; fr->y += iy[pb]; }
    }
    for (i32 r = 0; r < L->nrn; r++) {
        gal_run *rn = &L->rn[r];
        i32 blk = L->ln[rn->line].box;
        f32 dx = ax[blk], dy = ay[blk];
        i32 pb = L->B[rn->box].parent;
        if (pb >= 0 && L->B[rn->box].kind != GAL_BOX_MARKER) { dx += ix[pb]; dy += iy[pb]; }
        rn->x += dx;
        rn->y += dy;
        rn->baseline += dy;
    }
    for (i32 r = 0; r < L->ncr; r++) {
        L->cr[r].x += ax[L->cr[r].box];
        L->cr[r].y += ay[L->cr[r].box];
    }
    // inline, text and br boxes: the union of their pieces
    for (i32 b = L->nb - 1; b >= 0; b--) {
        gal_box *x = &L->B[b];
        if (x->kind == GAL_BOX_BR) continue;
        if (x->kind != GAL_BOX_INLINE && x->kind != GAL_BOX_TEXT) continue;
        f32 x0 = GAL_INF, y0 = GAL_INF, x1 = -GAL_INF, y1 = -GAL_INF;
        if (x->kind == GAL_BOX_INLINE) {
            // around a block-level box, Chromium leaves out the empty
            // pieces before and after it
            b32 spans = gal_spansblock_(L, b);
            for (i32 f = x->frag; f < x->frag + x->nfrags; f++) {
                gal_frag *fr = &L->fr[f];
                if (spans && fr->w <= 0) continue;
                if (fr->x < x0) x0 = fr->x;
                if (fr->y < y0) y0 = fr->y;
                if (fr->x + fr->w > x1) x1 = fr->x + fr->w;
                if (fr->y + fr->h > y1) y1 = fr->y + fr->h;
            }
            // block-level boxes inside it make it span them
            for (i32 c = x->first; c >= 0; c = L->B[c].next) {
                gal_box *y = &L->B[c];
                b32 blk = !(y->flags & GAL_BF_INLINE) && !(y->flags & (GAL_BF_ABS | GAL_BF_FLOAT)) && y->kind != GAL_BOX_TEXT;
                if (blk || (y->kind == GAL_BOX_INLINE && y->w > 0 && gal_spansblock_(L, c))) {
                    if (y->x - y->margin[3] < x0) x0 = y->x - y->margin[3];
                    if (y->y < y0) y0 = y->y;
                    if (y->x + y->w + y->margin[1] > x1) x1 = y->x + y->w + y->margin[1];
                    if (y->y + y->h > y1) y1 = y->y + y->h;
                }
            }
        } else {
            for (i32 r = x->run; r < x->run + x->nruns; r++) {
                gal_run *rn = &L->rn[r];
                if (rn->x < x0) x0 = rn->x;
                if (rn->y < y0) y0 = rn->y;
                if (rn->x + rn->w > x1) x1 = rn->x + rn->w;
                if (rn->y + rn->h > y1) y1 = rn->y + rn->h;
            }
        }
        if (x0 > x1) { x->x = x->y = x->w = x->h = 0; continue; }
        x->x = x0; x->y = y0; x->w = x1 - x0; x->h = y1 - y0;
    }
    (void)done;
}

// Scrollable overflow: each box's padding box united with its
// descendants' border boxes (in reverse tree order, children first).
static void gal_overflow_(gal_L *L)
{
    for (i32 b = 0; b < L->nb; b++) {
        gal_box *x = &L->B[b];
        x->ox = x->x + x->border[3];
        x->oy = x->y + x->border[0];
        x->ow = x->w - x->border[1] - x->border[3];
        x->oh = x->h - x->border[0] - x->border[2];
    }
    for (i32 b = L->nb - 1; b > 0; b--) {
        gal_box *x = &L->B[b];
        i32 p = x->parent;
        if (p < 0) continue;
        gal_box *y = &L->B[p];
        f32 x0 = x->x, y0 = x->y, x1 = x->x + x->w, y1 = x->y + x->h;
        if (!(x->flags & GAL_BF_SCROLL)) {
            if (x->ox < x0) x0 = x->ox;
            if (x->oy < y0) y0 = x->oy;
            if (x->ox + x->ow > x1) x1 = x->ox + x->ow;
            if (x->oy + x->oh > y1) y1 = x->oy + x->oh;
        }
        if (x0 < y->ox) { y->ow += y->ox - x0; y->ox = x0; }
        if (y0 < y->oy) { y->oh += y->oy - y0; y->oy = y0; }
        if (x1 > y->ox + y->ow) y->ow = x1 - y->ox;
        if (y1 > y->oy + y->oh) y->oh = y1 - y->oy;
    }
}

// Renumber boxes in tree order (preorder), fixing every reference.
static void gal_renumber_(gal_L *L)
{
    i32 n = L->nb;
    i32 *map = NEW(L->t, n + 1, i32), *order = NEW(L->t, n + 1, i32);
    for (i32 q = 0; q < n; q++) map[q] = -1;
    i32 k = 0;
    // preorder via links
    i32 c = n ? 0 : -1;
    while (c >= 0) {
        map[c] = k;
        order[k++] = c;
        if (L->B[c].first >= 0) { c = L->B[c].first; continue; }
        while (c >= 0 && L->B[c].next < 0) c = L->B[c].parent;
        if (c >= 0) c = L->B[c].next;
    }
    gal_box *nb = NEW(L->t, k + 1, gal_box);
    for (i32 q = 0; q < k; q++) {
        gal_box y = L->B[order[q]];
        y.parent = y.parent >= 0 ? map[y.parent] : -1;
        y.first = y.first >= 0 ? map[y.first] : -1;
        y.last = y.last >= 0 ? map[y.last] : -1;
        y.next = y.next >= 0 ? map[y.next] : -1;
        y.prev = y.prev >= 0 ? map[y.prev] : -1;
        nb[q] = y;
    }
    for (i32 q = 0; q < L->nln; q++) L->ln[q].box = map[L->ln[q].box];
    for (i32 q = 0; q < L->nfr; q++) L->fr[q].box = map[L->fr[q].box];
    for (i32 q = 0; q < L->nrn; q++) L->rn[q].box = map[L->rn[q].box];
    for (i32 q = 0; q < L->ncr; q++) L->cr[q].box = map[L->cr[q].box];
    L->B = nb;
    L->nb = k;
}

// ---- the entry point ----

typedef struct { gal_t *t; gal_doc *d; gal_media const *m; gal_L *L; } gal_layoutarg;

// Quirks mode: the UA's default ("quirky") top margins of the first
// blocks in a body or table cell, and bottom margins of the last blocks in
// a cell, are ignored (Chromium's quirky margins). Quirky: p, lists,
// blockquote, headings and pre at their UA values; at the bottom only p
// and pre.
static b32 gal_quirkymargin_(gal_L *L, i32 c, i32 side)
{
    gal_box const *y = &L->B[c];
    if (y->flags & GAL_BF_ANON) return 0;
    gal_node const *n = &L->d->nodes[y->node];
    if (n->type != GAL_ELEMENT || n->ns != GAL_NS_HTML) return 0;
    gal_atom a = n->name;
    f32 k = 0;
    if (a == GAL_A_p || a == GAL_A_pre || a == GAL_A_xmp || a == GAL_A_listing || a == GAL_A_plaintext) k = 1;
    else if (side == 2) return 0;
    else if (a == GAL_A_ul || a == GAL_A_ol || a == GAL_A_dl || a == GAL_A_menu || a == GAL_A_dir ||
             a == GAL_A_blockquote || a == GAL_A_h3) k = 1;
    else if (a == GAL_A_h1) k = 0.67f;
    else if (a == GAL_A_h2) k = 0.83f;
    else if (a == GAL_A_h4) k = 1.33f;
    else if (a == GAL_A_h5) k = 1.67f;
    else if (a == GAL_A_h6) k = 2.33f;
    else return 0;
    gal_len const *m = &y->style->margin[side];
    f32 d = m->px - k * y->style->font_size;
    return m->kind == GAL_L_LEN && !m->haspct && d < 0.01f && d > -0.01f;
}

static void gal_quirkmargins_(gal_L *L, i32 b, b32 bottom)
{
    i32 side = bottom ? 2 : 0;
    for (i32 guard = 0; guard < 64; guard++) {
        i32 c = bottom ? L->B[b].last : L->B[b].first;
        while (c >= 0 && (L->B[c].kind == GAL_BOX_MARKER || gal_isoof_(&L->B[c]))) c = bottom ? L->B[c].prev : L->B[c].next;
        if (c < 0 || L->B[c].kind != GAL_BOX_BLOCK || !gal_isblocklevel_(&L->B[c])) return;
        gal_box *y = &L->B[c];
        if (gal_quirkymargin_(L, c, side)) {
            // a copy of the style without the margin: margins are read from
            // the style throughout layout
            gal_cstyle *s = NEW(L->t, 1, gal_cstyle);
            *s = *y->style;
            s->margin[side].px = 0;
            y->style = s;
        } else if (y->style->margin[side].kind != GAL_L_LEN || y->style->margin[side].px != 0 || y->style->margin[side].haspct) return;
        // the margins of its own first (last) child would join it
        if (y->style->border_width[side] || y->style->padding[side].px || y->style->padding[side].haspct ||
            y->style->overflow_x != GAL_OVERFLOW_VISIBLE || y->style->display != GAL_DISPLAY_BLOCK) return;
        b = c;
    }
}

// Mark block containers with inline content, wrap mixed content in
// anonymous blocks, and collect inline items (processing text).
static void gal_prepare_(gal_L *L)
{
    i32 n = L->nb;
    for (i32 b = 0; b < n; b++) {
        gal_box *x = &L->B[b];
        if (x->kind == GAL_BOX_BLOCK || x->kind == GAL_BOX_FLEX || x->kind == GAL_BOX_GRID || x->kind == GAL_BOX_CUSTOM) gal_fixkids_(L, b);
        else if (x->kind == GAL_BOX_TABLE && (x->style->display == GAL_DISPLAY_TABLE || x->style->display == GAL_DISPLAY_INLINE_TABLE)) {
            gal_tablefix_(L, b);
            gal_tablecollapse_(L, b);
        }
    }
    if (L->d->mode == GAL_QUIRKS) {
        for (i32 b = 0; b < n; b++) {
            gal_box *x = &L->B[b];
            if (x->kind != GAL_BOX_BLOCK || (x->flags & GAL_BF_ANON)) continue;
            gal_node const *nd = &L->d->nodes[x->node];
            if (nd->type != GAL_ELEMENT || nd->ns != GAL_NS_HTML) continue;
            b32 cell = nd->name == GAL_A_td || nd->name == GAL_A_th;
            if (!cell && nd->name != GAL_A_body) continue;
            gal_quirkmargins_(L, b, 0);
            if (cell) gal_quirkmargins_(L, b, 1);
        }
    }
    for (i32 b = 0; b < L->nb; b++) {
        gal_box *x = &L->B[b];
        if (x->kind != GAL_BOX_BLOCK || x->parent < -1) continue;
        if (x->parent < 0 && b != 0) continue;   // dropped boxes
        b32 inl = 0;
        for (i32 c = x->first; c >= 0; c = L->B[c].next) {
            gal_box *y = &L->B[c];
            if (y->kind == GAL_BOX_MARKER) continue;
            if ((y->flags & GAL_BF_INLINE) || y->kind == GAL_BOX_TEXT || y->kind == GAL_BOX_BR) { inl = 1; break; }
        }
        if (!inl) {
            // block containers with only floats and abs boxes, or inside
            // marker only: no inline content
            b32 onlyoof = 1, any = 0;
            for (i32 c = x->first; c >= 0; c = L->B[c].next) {
                if (L->B[c].kind == GAL_BOX_MARKER) continue;
                any = 1;
                if (!gal_isoof_(&L->B[c])) onlyoof = 0;
            }
            if (!(any && onlyoof)) {
                // an inside marker alone still makes a line
                b32 im = 0;
                for (i32 c = x->first; c >= 0; c = L->B[c].next)
                    if (L->B[c].kind == GAL_BOX_MARKER && L->B[c].style->list_style_position == GAL_LISTPOS_INSIDE) im = 1;
                if (!im) continue;
            }
        }
        L->X[b].ifc = 1;
        gal_ifcitems_(L, b);
    }
    gal_textall_(L);
}

// Text processing (white space, transforms, break opportunities) for
// every inline formatting context and outside list marker: independent of
// each other, so they run as jobs of 128 contexts, each filling its own
// piece array; the arrays are then joined in job order (indices rebased),
// so the result does not depend on scheduling.
typedef struct {
    gal_L *L;
    i32 *ctx; i32 n;          // block containers with inline content, then markers
    i32 nifc;                 // the first nifc entries are containers
    gal_wsstate *W;           // per job
    gal_arena *ar;            // per job (threads)
    gal_t *t;                 // per job
    b32 *failed;
    b32 threads;
} gal_textrun;

typedef struct { gal_textrun *R; i32 job; } gal_textjobarg;

static void gal_textchunk_(void *arg)
{
    gal_textjobarg *a = (gal_textjobarg *)arg;
    gal_textrun *R = a->R;
    gal_wsstate *W = &R->W[a->job];
    i32 b0 = a->job * 128, b1 = b0 + 128 < R->n ? b0 + 128 : R->n;
    for (i32 q = b0; q < b1; q++) {
        i32 b = R->ctx[q];
        if (q < R->nifc) gal_ifctext_(R->L, b, W);
        else {
            // an outside marker: its text alone, kept as written
            W->prevspace = 0; W->prevword = 0; W->capnext = 1;
            gal_textpieces_(R->L, b, W);
        }
    }
}

static void gal_textjob_(void *arg, i32 i, i32 w)
{
    gal_textrun *R = (gal_textrun *)arg;
    gal_textjobarg a = {R, i};
    (void)w;
    if (!gal_run_(&R->t[i], &R->L->cx->host, gal_textchunk_, &a)) R->failed[i] = 1;
}

static void gal_textall_(gal_L *L)
{
    gal_t *t = L->t;
    gal_textrun R;
    gal_zero_(&R, (iz)sizeof(R));
    R.L = L;
    R.ctx = NEW(t, L->nb + 1, i32);
    for (i32 b = 0; b < L->nb; b++) if (L->X[b].ifc && L->X[b].nit) R.ctx[R.n++] = b;
    R.nifc = R.n;
    for (i32 b = 0; b < L->nb; b++) {
        gal_box *x = &L->B[b];
        if (x->kind == GAL_BOX_MARKER && x->parent >= 0 && x->style->list_style_position != GAL_LISTPOS_INSIDE) R.ctx[R.n++] = b;
    }
    i32 nj = (R.n + 127) / 128;
    if (!nj) return;
    gal_ctx *cx = L->cx;
    R.threads = cx->workers.run && nj > 1 && L->d->arena->grow;
    R.W = NEW(t, nj, gal_wsstate);
    R.t = NEW(t, nj, gal_t);
    R.ar = NEW(t, nj, gal_arena);
    R.failed = NEW(t, nj, b32);
    for (i32 j = 0; j < nj; j++) {
        R.t[j].cx = cx;
        R.t[j].doc = L->d;
        if (R.threads) {
            R.ar[j].grow = L->d->arena->grow;
            R.ar[j].drop = L->d->arena->drop;
            R.ar[j].ctx = L->d->arena->ctx;
            R.t[j].arena = &R.ar[j];
            R.t[j].worker = 1;
        } else R.t[j].arena = t->arena;
        R.W[j].t = &R.t[j];
    }
    if (R.threads) cx->workers.run(cx->workers.ctx, nj, gal_textjob_, &R);
    else for (i32 j = 0; j < nj; j++) gal_textjob_(&R, j, 0);
    // join the pieces in job order
    for (i32 j = 0; j < nj; j++) {
        if (R.threads) gal_splice_(t->arena, &R.ar[j]);
        if (R.failed[j]) gal_oom_(t);
    }
    for (i32 j = 0; j < nj; j++) {
        gal_wsstate *W = &R.W[j];
        i32 base = L->npc;
        if (W->npc) {
            GROW(t, L->pc, L->cpc, (iz)L->npc + W->npc);
            gal_cpy_(L->pc + L->npc, W->pc, (iz)W->npc * (iz)sizeof(gal_piece));
            L->npc += W->npc;
        }
        i32 b0 = j * 128, b1 = b0 + 128 < R.n ? b0 + 128 : R.n;
        for (i32 q = b0; q < b1; q++) {
            i32 b = R.ctx[q];
            if (q < R.nifc) {
                gal_lb *X = &L->X[b];
                for (i32 k = 0; k < X->nit; k++) {
                    gal_iitem *it = &L->it[X->it + k];
                    if (it->kind == GAL_II_TEXT) L->X[it->box].pc += base;
                }
            } else L->X[b].pc += base;
        }
    }
}

// Measure all text: one job per 256 text boxes, in parallel.
static void gal_measureall_(gal_L *L)
{
    i32 *list = NEW(L->t, L->nb + 1, i32), n = 0;
    for (i32 b = 0; b < L->nb; b++) if (L->X[b].npc && (L->B[b].kind == GAL_BOX_TEXT || L->B[b].kind == GAL_BOX_MARKER)) list[n++] = b;
    gal_measurejob J = {L, list, n, 0};
    i32 nj = (n + 255) / 256;
    gal_ctx *cx = L->cx;
    if (cx->workers.run && nj > 1) cx->workers.run(cx->workers.ctx, nj, gal_measurejob_, &J);
    else for (i32 q = 0; q < nj; q++) gal_measurejob_(&J, q, 0);
}

// Outside list markers: beside the first line of the list item.
static void gal_markers_(gal_L *L, i32 b, i32 lines0, i32 lines1)
{
    gal_box *li = &L->B[b];
    i32 m = -1;
    for (i32 c = li->first; c >= 0; c = L->B[c].next) if (L->B[c].kind == GAL_BOX_MARKER) { m = c; break; }
    if (m < 0 || L->B[m].style->list_style_position == GAL_LISTPOS_INSIDE) return;
    gal_box *mk = &L->B[m];
    gal_lb *MX = &L->X[m];
    f32 w = 0;
    for (i32 p = 0; p < MX->npc; p++) w += L->pc[MX->pc + p].w;
    f32 a, d, lh;
    gal_boxmetrics_(L, mk->style, &a, &d, &lh);
    // the first line inside the item, in the item's coordinates
    f32 basey = li->border[0] + li->padding[0] + a, lx = li->border[3] + li->padding[3];
    i32 line = -1;
    if (lines1 > lines0) {
        line = lines0;
        gal_line *ln = &L->ln[line];
        f32 ox, oy;
        gal_relpos_(L, ln->box, b, &ox, &oy);
        basey = ln->baseline + oy;
        (void)ox;
    }
    mk->x = lx - w;
    mk->y = basey - a;
    mk->w = w;
    mk->h = a + d;
    if (line < 0) return;
    // a run for its text, relative to the first line's container
    gal_run *r = PUSH(L->t, L->rn, L->nrn, L->crn);
    f32 ox, oy;
    gal_relpos_(L, L->ln[line].box, b, &ox, &oy);
    r->box = m;
    r->line = line;
    r->node = -1;
    r->text = MX->text;
    r->x = mk->x - ox;
    r->y = mk->y - oy;
    r->w = w;
    r->h = a + d;
    r->baseline = basey - oy;
    r->font = mk->style->font;
    r->size = mk->style->font_size;
}

static void gal_layout_job_(void *arg)
{
    gal_layoutarg *A = (gal_layoutarg *)arg;
    gal_doc *d = A->d;
    gal_L *L = NEW(A->t, 1, gal_L);
    A->L = L;
    L->t = A->t;
    L->d = d;
    L->cx = d->cx;
    L->m = A->m;
    L->icbw = A->m->width;
    L->icbh = A->m->height;
    if (d->arena->grow) {
        L->scratch.grow = d->arena->grow;
        L->scratch.drop = d->arena->drop;
        L->scratch.ctx = d->arena->ctx;
        L->hasscratch = 1;
    }
    gal_buildboxes_(L);
    if (!L->nb) {
        d->boxes = 0; d->nboxes = 0; d->lines = 0; d->nlines = 0; d->runs = 0; d->nruns = 0; d->frags = 0; d->nfrags = 0;
        d->colrules = 0; d->ncolrules = 0;
        return;
    }
    gal_prepare_(L);
    gal_measureall_(L);
    // the root: the initial containing block is the viewport
    gal_lc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.cbw = L->icbw;
    c.cbh = L->icbh;
    gal_box *root = &L->B[0];
    gal_edges_(root, L->icbw);
    root->x = root->margin[3];
    root->y = root->margin[0];
    gal_lbox_(L, 0, &c);
    L->X[0].relto = -1;
    // markers after their items are laid out: find each item's lines
    for (i32 b = 0; b < L->nb; b++) {
        gal_box *x = &L->B[b];
        if (x->style && (x->style->display == GAL_DISPLAY_LIST_ITEM) && x->kind != GAL_BOX_MARKER && x->kind != GAL_BOX_TEXT) {
            i32 first = L->X[b].line0;
            gal_markers_(L, b, first, first >= 0 ? first + 1 : first);
        }
    }
    // absolutely positioned boxes, outermost first (tree order)
    for (i32 b = 0; b < L->nb; b++) {
        gal_box *x = &L->B[b];
        if (!(x->flags & GAL_BF_ABS)) continue;
        b32 attached = 1;
        for (i32 q = b; q > 0; q = L->B[q].parent) if (L->B[q].parent < 0) { attached = 0; break; }
        if (!attached) continue;
        gal_labs_(L, b);
    }
    gal_finish_(L);
    gal_overflow_(L);
    gal_renumber_(L);
    d->boxes = L->B; d->nboxes = L->nb;
    d->lines = L->ln; d->nlines = L->nln;
    d->runs = L->rn; d->nruns = L->nrn;
    d->frags = L->fr; d->nfrags = L->nfr;
    d->colrules = L->cr; d->ncolrules = L->ncr;
}

static int32_t gal_layout1_(gal_doc *d, gal_media const *m);

// Query containers' content box sizes from the layout just made, into
// d->x->cq; whether any changed.
static b32 gal_cqsizes_(gal_doc *d)
{
    struct gal_docx *X = d->x;
    b32 changed = 0;
    if (!X->cq) {
        X->cq = (f32 *)gal_alloc(d->arena, (iz)sizeof(f32) * 2 * ((iz)d->nelems + 1), (iz)sizeof(f32));
        if (!X->cq) return 0;
        for (i32 q = 0; q < 2 * d->nelems; q++) X->cq[q] = -1;
    }
    for (i32 b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        if ((x->flags & GAL_BF_ANON) || x->pseudo || x->node <= 0 || !x->style) continue;
        if (x->style->container_type == GAL_CONTAINER_NORMAL) continue;
        i32 e = d->nodes[x->node].elem;
        if (e < 0 || e >= d->nelems) continue;
        f32 w = x->w - x->border[1] - x->border[3] - x->padding[1] - x->padding[3];
        f32 h = x->h - x->border[0] - x->border[2] - x->padding[0] - x->padding[2];
        if (w < 0) w = 0;
        if (h < 0) h = 0;
        if (X->cq[2 * e] != w || X->cq[2 * e + 1] != h) changed = 1;
        X->cq[2 * e] = w;
        X->cq[2 * e + 1] = h;
    }
    return changed;
}

// With query containers (container-type), @container rules and cq units
// depend on layout: lay out, record the containers' sizes, style again
// with them and lay out again, while sizes change (at most 3 rounds;
// size containment makes one enough unless containers nest).
int32_t gal_layout(gal_doc *d, gal_media const *m)
{
    if (!d || d->failed || !m || !d->styles) return 0;
    if (!gal_layout1_(d, m)) return 0;
    for (i32 round = 0; round < 3 && d->x->hascq && gal_cqsizes_(d); round++) {
        gal_media sm = d->x->smedia;
        d->x->restyle = 1;
        b32 ok = gal_style(d, &sm);
        d->x->restyle = 0;
        if (!ok || !gal_layout1_(d, m)) return 0;
    }
    return 1;
}

static int32_t gal_layout1_(gal_doc *d, gal_media const *m)
{
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = d->cx;
    t.arena = d->arena;
    t.doc = d;
    gal_layoutarg a = {&t, d, m, 0};
    b32 ok = gal_run_(&t, &d->cx->host, gal_layout_job_, &a);
    if (a.L && a.L->hasscratch) gal_freechain(&a.L->scratch);
    if (!ok) {
        d->failed = 1;
        d->boxes = 0;
        d->nboxes = 0;
        gal_diag_(&t, GAL_D_OOM, S("gal_layout"), S(""), -1);
        return 0;
    }
    return 1;
}

int32_t gal_box_of(gal_doc *d, int32_t node)
{
    if (!d || !d->boxes) return -1;
    for (i32 b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        if (x->node == node && !(x->flags & GAL_BF_ANON) && !x->pseudo) return b;
    }
    return -1;
}

int32_t gal_hit(gal_doc *d, float px, float py)
{
    if (!d || !d->boxes) return 0;
    // later boxes in tree order paint over earlier ones; positioned boxes
    // over in-flow ones (z-index orders positioned boxes among themselves)
    i32 best = -1, bestz = -2147483647 - 1;
    b32 bestpos = 0;
    b32 anytf = 0;
    for (i32 b = 0; b < d->nboxes && !anytf; b++) anytf = d->boxes[b].style && gal_hastransform_(d->boxes[b].style);
    f32 qx = px, qy = py;
    for (i32 b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        if (x->style && x->style->visibility != GAL_VISIBILITY_VISIBLE) continue;
        if (x->style && x->style->pointer_events == GAL_POINTEREVENTS_NONE) continue;
        b32 in = 0;
        px = qx; py = qy;
        if (anytf) {
            // the point in the box's own space: through the inverse of its
            // and its ancestors' transforms
            f32 a[6] = {1, 0, 0, 1, 0, 0}, m[6];
            i32 guard = 0;
            for (i32 p = b; p >= 0 && guard < GAL_MAX_DEPTH * 4; p = d->boxes[p].parent, guard++) {
                if (!gal_box_transform(d, p, m)) continue;
                f32 r[6] = {m[0] * a[0] + m[2] * a[1], m[1] * a[0] + m[3] * a[1], m[0] * a[2] + m[2] * a[3],
                            m[1] * a[2] + m[3] * a[3], m[0] * a[4] + m[2] * a[5] + m[4], m[1] * a[4] + m[3] * a[5] + m[5]};
                for (i32 q = 0; q < 6; q++) a[q] = r[q];
            }
            f32 det = a[0] * a[3] - a[1] * a[2];
            if (det > -1e-12f && det < 1e-12f) continue;   // flattened to nothing
            f32 dx = qx - a[4], dy = qy - a[5];
            px = (a[3] * dx - a[2] * dy) / det;
            py = (a[0] * dy - a[1] * dx) / det;
        }
        if (x->kind == GAL_BOX_INLINE) {
            for (i32 f = x->frag; f < x->frag + x->nfrags && !in; f++) {
                gal_frag const *fr = &d->frags[f];
                in = px >= fr->x && px < fr->x + fr->w && py >= fr->y && py < fr->y + fr->h;
            }
        } else if (x->kind == GAL_BOX_TEXT) {
            for (i32 r = x->run; r < x->run + x->nruns && !in; r++) {
                gal_run const *rn = &d->runs[r];
                in = px >= rn->x && px < rn->x + rn->w && py >= rn->y && py < rn->y + rn->h;
            }
        } else {
            in = px >= x->x && px < x->x + x->w && py >= x->y && py < x->y + x->h;
        }
        if (!in) continue;
        b32 pos = x->style && x->style->position != GAL_POSITION_STATIC;
        i32 z = pos && x->style && !x->style->z_auto ? x->style->z_index : 0;
        if (best < 0 || (pos && (!bestpos || z >= bestz)) || (!pos && !bestpos) || (!pos && bestpos && 0)) {
            best = b;
            bestpos = pos;
            bestz = z;
        }
    }
    if (best < 0) return 0;
    gal_box const *x = &d->boxes[best];
    // anonymous boxes answer with their element; text with its node
    return x->node > 0 ? x->node : 0;
}

int32_t gal_box_transform(gal_doc const *d, int32_t b, float out[6])
{
    out[0] = 1; out[1] = 0; out[2] = 0; out[3] = 1; out[4] = 0; out[5] = 0;
    if (!d || !d->boxes || b < 0 || b >= d->nboxes) return 0;
    gal_box const *x = &d->boxes[b];
    gal_cstyle const *s = x->style;
    if (!s || x->kind == GAL_BOX_INLINE || x->kind == GAL_BOX_TEXT || ((x->flags & GAL_BF_ANON) && !x->pseudo) || !gal_hastransform_(s)) return 0;
    // the reference box
    f32 rx = x->x, ry = x->y, rw = x->w, rh = x->h;
    if (s->transform_box == GAL_TRANSFORMBOX_CONTENT_BOX || s->transform_box == GAL_TRANSFORMBOX_FILL_BOX) {
        rx += x->border[3] + x->padding[3];
        ry += x->border[0] + x->padding[0];
        rw -= x->border[1] + x->border[3] + x->padding[1] + x->padding[3];
        rh -= x->border[0] + x->border[2] + x->padding[0] + x->padding[2];
    }
#define TL_(l, base) ((l).kind == GAL_L_CALC ? (f32)gal_calceval_((l).calc, 0, (base)) : (l).px + (l).pct * (base) / 100)
    f32 ox = rx + TL_(s->transform_origin[0], rw), oy = ry + TL_(s->transform_origin[1], rh), oz = s->transform_origin_z;
    f32 m[16], t[16];
    gal_m4id_(m);
    m[12] = ox; m[13] = oy; m[14] = oz;
    if (s->translate[0].kind != GAL_L_NONE) {
        gal_m4id_(t);
        t[12] = TL_(s->translate[0], rw); t[13] = TL_(s->translate[1], rh); t[14] = s->translate_z;
        gal_m4mul_(m, m, t);
    }
    if (s->rotate[4]) { gal_m4rot_(t, s->rotate[0], s->rotate[1], s->rotate[2], s->rotate[3]); gal_m4mul_(m, m, t); }
    if (s->scale[3]) { gal_m4id_(t); t[0] = s->scale[0]; t[5] = s->scale[1]; t[10] = s->scale[2]; gal_m4mul_(m, m, t); }
    for (i32 q = 0; q < s->ntransform; q++) {
        gal_transformfn const *f = &s->transform[q];
        if (f->kind == GAL_TF_TRANSLATE) { gal_m4id_(t); t[12] = TL_(f->x, rw); t[13] = TL_(f->y, rh); t[14] = f->z; gal_m4mul_(m, m, t); }
        else gal_m4mul_(m, m, f->m);
    }
#undef TL_
    gal_m4id_(t);
    t[12] = -ox; t[13] = -oy; t[14] = -oz;
    gal_m4mul_(m, m, t);
    // flattened to 2D (z dropped, as Chromium flattens)
    out[0] = m[0]; out[1] = m[1]; out[2] = m[4]; out[3] = m[5]; out[4] = m[12]; out[5] = m[13];
    for (i32 q = 0; q < 6; q++) if (!(out[q] == out[q])) out[q] = q == 0 || q == 3 ? 1 : 0;   // NaN
    return !(out[0] == 1 && out[1] == 0 && out[2] == 0 && out[3] == 1 && out[4] == 0 && out[5] == 0) ? 1 : 2;
}

int32_t gal_box_clip(gal_doc const *d, int32_t b, gal_clipshape *out, float *pts, int32_t cap)
{
    gal_zero_(out, (iz)sizeof(*out));
    if (!d || !d->boxes || b < 0 || b >= d->nboxes) return 0;
    gal_box const *x = &d->boxes[b];
    gal_clippath const *c = x->style ? x->style->clip_path : 0;
    if (!c && x->style && !(x->style->clip_auto & 0x10) && (x->flags & GAL_BF_ABS) && x->kind != GAL_BOX_TEXT) {
        // clip: rect() on an absolutely positioned box, from its border
        // box's top left; auto sides are the border box's edges
        gal_cstyle const *s = x->style;
        f32 e[4];
        for (i32 q = 0; q < 4; q++) e[q] = (s->clip_auto >> q & 1) ? (q == 1 ? x->w : q == 2 ? x->h : 0) : s->clip_rect[q].px;
        out->x = x->x + e[3]; out->y = x->y + e[0];
        out->w = e[1] - e[3]; out->h = e[2] - e[0];
        if (out->w < 0) out->w = 0;
        if (out->h < 0) out->h = 0;
        return GAL_CLIP_INSET;
    }
    if (!c || c->kind == GAL_CLIP_URL || x->kind == GAL_BOX_TEXT || ((x->flags & GAL_BF_ANON) && !x->pseudo)) return 0;
    // the reference box
    f32 rx = x->x, ry = x->y, rw = x->w, rh = x->h;
    i32 bx = c->box;
    if (bx == GAL_CLIPBOX_MARGIN_BOX) {
        rx -= x->margin[3]; ry -= x->margin[0];
        rw += x->margin[1] + x->margin[3]; rh += x->margin[0] + x->margin[2];
    } else if (bx == GAL_CLIPBOX_PADDING_BOX || bx == GAL_CLIPBOX_CONTENT_BOX || bx == GAL_CLIPBOX_FILL_BOX) {
        rx += x->border[3]; ry += x->border[0];
        rw -= x->border[1] + x->border[3]; rh -= x->border[0] + x->border[2];
        if (bx != GAL_CLIPBOX_PADDING_BOX) {
            rx += x->padding[3]; ry += x->padding[0];
            rw -= x->padding[1] + x->padding[3]; rh -= x->padding[0] + x->padding[2];
        }
    }
    if (rw < 0) rw = 0;
    if (rh < 0) rh = 0;
#define CL_(l, base) ((l).kind == GAL_L_CALC ? (f32)gal_calceval_((l).calc, 0, (base)) : (l).px + (l).pct * (base) / 100)
    switch (c->kind) {
    case GAL_CLIP_BOX:
        out->x = rx; out->y = ry; out->w = rw; out->h = rh;
        if (bx == GAL_CLIPBOX_BORDER_BOX || bx == GAL_CLIPBOX_STROKE_BOX || bx == GAL_CLIPBOX_VIEW_BOX) {
            for (i32 q = 0; q < 4; q++) {
                out->radii[q][0] = CL_(x->style->border_radius[q][0], x->w);
                out->radii[q][1] = CL_(x->style->border_radius[q][1], x->h);
            }
        }
        break;
    case GAL_CLIP_INSET: {
        f32 t = CL_(c->a[0], rh), r = CL_(c->a[1], rw), bo = CL_(c->a[2], rh), l = CL_(c->a[3], rw);
        out->x = rx + l; out->y = ry + t;
        out->w = rw - l - r; out->h = rh - t - bo;
        if (out->w < 0) { out->x += out->w / 2; out->w = 0; }
        if (out->h < 0) { out->y += out->h / 2; out->h = 0; }
        for (i32 q = 0; q < 4; q++) {
            out->radii[q][0] = CL_(c->radius[q][0], out->w);
            out->radii[q][1] = CL_(c->radius[q][1], out->h);
        }
        // overlapping radii scale down together (CSS Backgrounds 5.5)
        f32 f = 1, sw = out->radii[0][0] + out->radii[1][0], sb = out->radii[3][0] + out->radii[2][0];
        f32 sl = out->radii[0][1] + out->radii[3][1], sr = out->radii[1][1] + out->radii[2][1];
        if (sw > out->w && sw > 0) f = f < out->w / sw ? f : out->w / sw;
        if (sb > out->w && sb > 0) f = f < out->w / sb ? f : out->w / sb;
        if (sl > out->h && sl > 0) f = f < out->h / sl ? f : out->h / sl;
        if (sr > out->h && sr > 0) f = f < out->h / sr ? f : out->h / sr;
        if (f < 1) for (i32 q = 0; q < 4; q++) { out->radii[q][0] *= f; out->radii[q][1] *= f; }
        break;
    }
    case GAL_CLIP_CIRCLE: case GAL_CLIP_ELLIPSE: {
        f32 cx = CL_(c->center[0], rw), cy = CL_(c->center[1], rh);
        out->cx = rx + cx; out->cy = ry + cy;
        f32 dx0 = cx < 0 ? -cx : cx, dx1 = rw - cx < 0 ? cx - rw : rw - cx;
        f32 dy0 = cy < 0 ? -cy : cy, dy1 = rh - cy < 0 ? cy - rh : rh - cy;
        f32 cxs = dx0 < dx1 ? dx0 : dx1, fxs = dx0 > dx1 ? dx0 : dx1, cys = dy0 < dy1 ? dy0 : dy1, fys = dy0 > dy1 ? dy0 : dy1;
        if (c->kind == GAL_CLIP_CIRCLE) {
            f32 r;
            if (c->rkind[0] == GAL_SHAPER_CLOSEST_SIDE) r = cxs < cys ? cxs : cys;
            else if (c->rkind[0] == GAL_SHAPER_FARTHEST_SIDE) r = fxs > fys ? fxs : fys;
            else r = CL_(c->a[0], (f32)gal_sqrt_((f64)rw * rw + (f64)rh * rh) / 1.41421356f);
            out->rx = out->ry = r;
        } else {
            out->rx = c->rkind[0] == GAL_SHAPER_CLOSEST_SIDE ? cxs : c->rkind[0] == GAL_SHAPER_FARTHEST_SIDE ? fxs : CL_(c->a[0], rw);
            out->ry = c->rkind[1] == GAL_SHAPER_CLOSEST_SIDE ? cys : c->rkind[1] == GAL_SHAPER_FARTHEST_SIDE ? fys : CL_(c->a[1], rh);
        }
        out->x = out->cx - out->rx; out->y = out->cy - out->ry; out->w = 2 * out->rx; out->h = 2 * out->ry;
        break;
    }
    case GAL_CLIP_POLYGON: {
        out->npts = c->npts;
        out->evenodd = c->evenodd;
        f32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        for (i32 q = 0; q < c->npts; q++) {
            f32 px = rx + CL_(c->pts[2*q], rw), py = ry + CL_(c->pts[2*q+1], rh);
            if (pts && q < cap) { pts[2*q] = px; pts[2*q+1] = py; }
            if (!q || px < x0) x0 = px;
            if (!q || px > x1) x1 = px;
            if (!q || py < y0) y0 = py;
            if (!q || py > y1) y1 = py;
        }
        out->x = x0; out->y = y0; out->w = x1 - x0; out->h = y1 - y0;
        break;
    }
    }
#undef CL_
    return c->kind;
}

ptrdiff_t gal_dump_layout(gal_doc *d, char *buf, ptrdiff_t cap)
{
    gal_out o = {buf, cap < 0 ? 0 : cap, 0};
    if (!d || !d->boxes) return 0;
    static char const *const kinds[] = {"block", "inline", "text", "flex", "grid", "table", "replaced", "br", "marker", "custom"};
    for (i32 b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        i32 depth = 0;
        for (i32 p = x->parent; p >= 0; p = d->boxes[p].parent) depth++;
        for (i32 q = 0; q < depth; q++) gal_out_(&o, "  ", 2);
        gal_outz_(&o, kinds[x->kind < 10 ? x->kind : 0]);
        if (x->node > 0 && d->nodes[x->node].type == GAL_ELEMENT) {
            gal_outz_(&o, " <");
            gal_outs_(&o, gal_atom_name(d, d->nodes[x->node].name));
            gal_outz_(&o, ">");
        }
        if (x->flags & GAL_BF_ANON) gal_outz_(&o, " anon");
        if (x->pseudo == GAL_PSEUDO_BEFORE) gal_outz_(&o, " ::before");
        if (x->pseudo == GAL_PSEUDO_AFTER) gal_outz_(&o, " ::after");
        gal_outz_(&o, " ");
        gal_outnum_(&o, x->x); gal_outz_(&o, ","); gal_outnum_(&o, x->y); gal_outz_(&o, " ");
        gal_outnum_(&o, x->w); gal_outz_(&o, "x"); gal_outnum_(&o, x->h);
        gal_outz_(&o, "\n");
        for (i32 r = x->run; r < x->run + x->nruns; r++) {
            gal_run const *rn = &d->runs[r];
            for (i32 q = 0; q <= depth; q++) gal_out_(&o, "  ", 2);
            gal_outz_(&o, "run \"");
            gal_outs_(&o, rn->text);
            gal_outz_(&o, "\" ");
            gal_outnum_(&o, rn->x); gal_outz_(&o, ","); gal_outnum_(&o, rn->y); gal_outz_(&o, " ");
            gal_outnum_(&o, rn->w); gal_outz_(&o, "x"); gal_outnum_(&o, rn->h);
            if (rn->ellipsis) gal_outz_(&o, " ellipsis");
            if (rn->smallcaps) gal_outz_(&o, " smallcaps");
            gal_outz_(&o, "\n");
        }
    }
    return o.len;
}

// ---- custom display types ----

void gal_lctx_layout(gal_lctx *L, int32_t box, float availw, float availh, float *w, float *h)
{
    if (!L || box < 0 || box >= L->nb) return;
    gal_lc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.cbw = availw;
    c.cbh = availh;
    gal_lbox_(L, box, &c);
    gal_box *x = &L->B[box];
    if (w) *w = x->margin[3] + x->w + x->margin[1];
    if (h) *h = x->margin[0] + x->h + x->margin[2];
}

int32_t gal_lctx_first(gal_lctx *L, int32_t box)
{
    if (!L || box < 0 || box >= L->nb) return -1;
    i32 c = L->B[box].first;
    while (c >= 0 && L->B[c].kind == GAL_BOX_MARKER) c = L->B[c].next;
    return c;
}

int32_t gal_lctx_next(gal_lctx *L, int32_t box)
{
    if (!L || box < 0 || box >= L->nb) return -1;
    i32 c = L->B[box].next;
    while (c >= 0 && L->B[c].kind == GAL_BOX_MARKER) c = L->B[c].next;
    return c;
}

gal_cstyle const *gal_lctx_style(gal_lctx *L, int32_t box)
{
    if (!L || box < 0 || box >= L->nb) return 0;
    return L->B[box].style;
}

void gal_lctx_place(gal_lctx *L, int32_t box, float x, float y)
{
    if (!L || box < 0 || box >= L->nb) return;
    gal_box *b = &L->B[box], *p = b->parent >= 0 ? &L->B[b->parent] : 0;
    b->x = x + b->margin[3] + (p ? p->border[3] + p->padding[3] : 0);
    b->y = y + b->margin[0] + (p ? p->border[0] + p->padding[0] : 0);
}

// ---- flex and grid (first versions: laid out as blocks) ----

static void gal_flexintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc)
{
    gal_box *x = &L->B[b];
    f32 mn = 0, mx = 0;
    b32 row = x->style->flex_direction == GAL_FLEXDIR_ROW || x->style->flex_direction == GAL_FLEXDIR_ROW_REVERSE;
    // the main-axis gap between items (a percentage gap counts as zero)
    gal_len const *gl = &x->style->column_gap;
    f32 gap = row && gl->kind != GAL_L_NORMAL && !gl->haspct ? gal_lenpx_(gl, 0) : 0;
    i32 nitems = 0;
    for (i32 c = x->first; c >= 0; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        if (y->flags & GAL_BF_ABS) continue;
        if (row && nitems++) { mx += gap; if (x->style->flex_wrap == GAL_FLEXWRAP_NOWRAP) mn += gap; }
        f32 a, cc;
        gal_intrinsic_(L, c, &a, &cc);
        gal_edges_(y, 0);
        f32 m = y->margin[1] + y->margin[3];
        if (row) { mx += cc + m; if (x->style->flex_wrap == GAL_FLEXWRAP_NOWRAP) mn += a + m; else if (a + m > mn) mn = a + m; }
        else { if (cc + m > mx) mx = cc + m; if (a + m > mn) mn = a + m; }
    }
    *minc = mn;
    *maxc = mx;
}


