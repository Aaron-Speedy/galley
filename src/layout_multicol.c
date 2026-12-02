// ----------------------------------------------------------------------
// Layout: multi-column containers (css-multicol-1)
// ----------------------------------------------------------------------

// A multicol container's content is laid out once as a single column of
// the column width (the "flow thread"), then cut into columns: the cut
// points are found on a list of pieces that may not split (lines, and
// boxes that move whole), and each piece moves to its column. Balancing
// is a search over column heights on that list, with no further layout.
// A block box that spans columns keeps its first fragment as its box;
// its later content moves to the next columns.

#define GAL_MAX_COLUMNS 1000

static b32 gal_ismulticol_(gal_L *L, i32 b)
{
    gal_box const *x = &L->B[b];
    gal_cstyle const *s = x->style;
    return x->kind == GAL_BOX_BLOCK && s && !L->X[b].replaced &&
           (s->column_count > 0 || s->column_width.kind != GAL_L_AUTO);
}

static f32 gal_mcgap_(gal_cstyle const *s, f32 cw)
{
    // normal is 1em in multicol
    if (s->column_gap.kind == GAL_L_NORMAL) return s->font_size;
    f32 g = gal_lenpx_(&s->column_gap, cw > 0 ? cw : 0);
    return g > 0 ? g : 0;
}

// The used column count and width for an available width (css-multicol-1
// 3.4).
static void gal_mccols_(gal_cstyle const *s, f32 avail, f32 gap, i32 *n, f32 *w)
{
    i32 N = s->column_count;
    if (avail < 0) avail = 0;
    if (s->column_width.kind != GAL_L_AUTO) {
        f32 cw = gal_lenpx_(&s->column_width, 0);
        if (cw < 0) cw = 0;
        f64 fit = cw + gap > 0 ? gal_floor_((avail + gap) / (cw + gap)) : GAL_MAX_COLUMNS;
        i32 k = fit < 1 ? 1 : fit > GAL_MAX_COLUMNS ? GAL_MAX_COLUMNS : (i32)fit;
        if (N <= 0 || k < N) N = k;
    }
    if (N < 1) N = 1;
    if (N > GAL_MAX_COLUMNS) N = GAL_MAX_COLUMNS;
    f32 W = (avail + gap) / N - gap;
    *n = N;
    *w = W > 0 ? W : 0;
}

// Intrinsic widths: the content's, at least the column width, times the
// column count, plus the gaps (as Chromium does).
static void gal_mcintrinsic_(gal_L *L, i32 b, f32 *mn, f32 *mx)
{
    gal_cstyle const *s = L->B[b].style;
    i32 n = s->column_count > 0 ? s->column_count : 1;
    if (n > GAL_MAX_COLUMNS) n = GAL_MAX_COLUMNS;
    f32 gap = s->column_gap.kind == GAL_L_NORMAL ? s->font_size
            : s->column_gap.haspct ? 0 : gal_lenpx_(&s->column_gap, 0);
    if (s->column_width.kind != GAL_L_AUTO) {
        f32 cw = gal_lenpx_(&s->column_width, 0);
        if (*mn < cw) *mn = cw;
        if (*mx < cw) *mx = cw;
    }
    *mn = *mn * n + gap * (n - 1);
    *mx = *mx * n + gap * (n - 1);
}

// A piece that may not split (except GAL_MCA_SPACE): its top and bottom in
// the flow thread (from the container's border box top), the margin after
// it, and for lines their index in their block, the block's line count
// and its orphans and widows.
enum {
    GAL_MCA_FORCE = 1,   // a forced break before it (break-before/-after)
    GAL_MCA_AVOID = 2,   // no break before it if avoidable
    GAL_MCA_SPACE = 4,   // empty space (of a block with a set height): it
                         // may break anywhere
};
typedef struct { f32 y0, y1, m; i32 li, nl; u16 orph, wid; u8 fl, pad[3]; } gal_mcatom;

// Is box c cut between its children or lines (else it moves whole)?
static b32 gal_mcsplits_(gal_L *L, i32 c)
{
    gal_box const *y = &L->B[c];
    gal_cstyle const *s = y->style;
    if (L->X[c].replaced || !s) return 0;
    if (y->flags & (GAL_BF_INLINE | GAL_BF_FLOAT | GAL_BF_ABS | GAL_BF_SCROLL)) return 0;
    if (s->ntransform) return 0;
    i32 bi = s->break_inside;
    if (bi == GAL_BREAK_AVOID || bi == GAL_BREAK_AVOID_COLUMN || bi == GAL_BREAK_AVOID_PAGE) return 0;
    if (y->kind == GAL_BOX_BLOCK) return !gal_ismulticol_(L, c);
    // tables break between rows; flex and grid containers between items
    // (a single-line row flex container has one row: it moves whole)
    if (y->kind == GAL_BOX_TABLE) return s->display == GAL_DISPLAY_TABLE;
    if (y->kind == GAL_BOX_FLEX) {
        b32 col = s->flex_direction == GAL_FLEXDIR_COLUMN || s->flex_direction == GAL_FLEXDIR_COLUMN_REVERSE;
        return col || s->flex_wrap != GAL_FLEXWRAP_NOWRAP;
    }
    return y->kind == GAL_BOX_GRID;
}

// Flex and grid items move whole: only their containers are cut.
static b32 gal_mcleaf_(gal_L *L, i32 c)
{
    i32 p = L->B[c].parent;
    return p >= 0 && (L->B[p].kind == GAL_BOX_FLEX || L->B[p].kind == GAL_BOX_GRID);
}

// A table's row groups, rows and cells are all placed relative to the
// table box: its pieces are its captions and rows.
static b32 gal_mcrowgroup_(gal_box const *g)
{
    i32 d = g->style->display;
    return g->kind == GAL_BOX_TABLE && (d == GAL_DISPLAY_TABLE_ROW_GROUP || d == GAL_DISPLAY_TABLE_HEADER_GROUP ||
                                        d == GAL_DISPLAY_TABLE_FOOTER_GROUP);
}

// Is child c of a multicol container a spanner (column-span: all)?
static b32 gal_mcspanner_(gal_L *L, i32 c)
{
    gal_box const *y = &L->B[c];
    return y->style->column_span == GAL_COLUMNSPAN_ALL && y->kind != GAL_BOX_TEXT &&
           !(y->flags & (GAL_BF_INLINE | GAL_BF_FLOAT | GAL_BF_ABS));
}

// A break-before/-after value as piece flags.
static u8 gal_mcbreak_(i32 v)
{
    if (v == GAL_BREAK_AVOID || v == GAL_BREAK_AVOID_COLUMN || v == GAL_BREAK_AVOID_PAGE) return GAL_MCA_AVOID;
    if (v == GAL_BREAK_AUTO || v == GAL_BREAK_AVOID_REGION || v == GAL_BREAK_REGION) return 0;
    return GAL_MCA_FORCE;   // column, page (and its kinds), always, all
}

static u8 gal_mcatoms_(gal_L *L, i32 b, f32 ty, b32 outer, gal_mcatom *A, i32 *n);

static void gal_mcput_(gal_mcatom *A, i32 *n, f32 y0, f32 y1, f32 m, u8 fl)
{
    if (A) {
        gal_mcatom *a = &A[*n];
        gal_zero_(a, (iz)sizeof(*a));
        a->y0 = y0; a->y1 = y1; a->m = m > 0 ? m : 0; a->nl = 1; a->fl = fl;
    }
    (*n)++;
}

// The pieces of child c, its top at cy in the flow thread, with the
// flags pend (from the break-after of the box before) on its first one.
// Returns the flags for the box after it.
static u8 gal_mcchild_(gal_L *L, i32 c, f32 cy, u8 pend, gal_mcatom *A, i32 *n)
{
    gal_box const *y = &L->B[c];
    if (y->kind == GAL_BOX_MARKER || (y->flags & (GAL_BF_ABS | GAL_BF_FLOAT))) return pend;
    i32 m = *n;
    u8 after = 0;
    if (gal_mcsplits_(L, c) && !gal_mcleaf_(L, c)) after = gal_mcatoms_(L, c, cy, 0, A, n);
    if (*n == m) {
        // an empty block with a set height breaks anywhere in it
        u8 sp = y->kind == GAL_BOX_BLOCK && gal_mcsplits_(L, c) && !gal_mcleaf_(L, c) && y->h > 0 ? GAL_MCA_SPACE : 0;
        gal_mcput_(A, n, cy, cy + y->h, y->margin[2], sp);
    }
    if (A) {
        u8 f = pend | gal_mcbreak_(y->style->break_before);
        if (f & GAL_MCA_FORCE) f &= (u8)~GAL_MCA_AVOID;
        A[m].fl |= f;
    }
    after |= gal_mcbreak_(y->style->break_after);
    return after;
}

// The pieces of box b's content, b's border box top at ty in the flow
// thread; counts them in *n, stores them when A is given. A box's first
// piece starts at its top, so a break never leaves only its top border
// and padding behind (except the container's own, outer); what follows
// its content (bottom padding and border, the rest of a set height) is a
// piece of its own, which may go to the next column alone (as in
// Chromium). Returns the break-after flags of its last child.
static u8 gal_mcatoms_(gal_L *L, i32 b, f32 ty, b32 outer, gal_mcatom *A, i32 *n)
{
    gal_box const *x = &L->B[b];
    i32 n0 = *n;
    u8 pend = 0;
    if (L->X[b].ifc) {
        i32 nl = 0, k = 0;
        for (i32 l = x->line; l < x->line + x->nlines; l++) if (L->ln[l].box == b) nl++;
        for (i32 l = x->line; l < x->line + x->nlines; l++) {
            gal_line const *ln = &L->ln[l];
            if (ln->box != b) continue;
            if (A) {
                gal_mcput_(A, n, ty + ln->y, ty + ln->y + ln->h, 0, 0);
                gal_mcatom *a = &A[*n - 1];
                a->li = k; a->nl = nl;
                a->orph = (u16)(x->style->orphans < 1000 ? x->style->orphans : 1000);
                a->wid = (u16)(x->style->widows < 1000 ? x->style->widows : 1000);
            } else (*n)++;
            k++;
        }
    } else if (x->kind == GAL_BOX_TABLE) {
        for (i32 g = x->first; g >= 0; g = L->B[g].next) {
            if (!gal_mcrowgroup_(&L->B[g])) { pend = gal_mcchild_(L, g, ty + L->B[g].y, pend, A, n); continue; }
            for (i32 r = L->B[g].first; r >= 0; r = L->B[r].next) pend = gal_mcchild_(L, r, ty + L->B[r].y, pend, A, n);
        }
    } else {
        for (i32 c = x->first; c >= 0; c = L->B[c].next) {
            u8 f = pend & (GAL_MCA_FORCE | GAL_MCA_AVOID);
            pend = gal_mcchild_(L, c, ty + L->B[c].y, f, A, n);
            if (outer && gal_mcspanner_(L, c)) pend = 0;
        }
    }
    if (!outer && *n > n0) {
        f32 end = A ? A[*n - 1].y1 : 0;
        if (A && A[n0].y0 > ty) A[n0].y0 = ty;
        f32 mb = x->margin[2] > 0 ? x->margin[2] : 0;
        if (!A || end < ty + x->h - 0.01f) {
            // after the content: space to break in when the height is set
            u8 sp = x->kind == GAL_BOX_BLOCK && ty + x->h - end > x->padding[2] + x->border[2] + 0.01f ? GAL_MCA_SPACE : 0;
            gal_mcput_(A, n, end, ty + x->h, mb, sp | (pend & GAL_MCA_AVOID));
        } else if (A[*n - 1].m < mb) A[*n - 1].m = mb;
    }
    return pend;
}

// A column's content height: its pieces [q0, q1) from cur; margins after
// the column's last piece are truncated at the break (keep: the set ends
// there, before a spanner, and they count).
static f32 gal_mcused_(gal_mcatom const *A, i32 q0, i32 q1, f32 cur, b32 keep)
{
    f32 u = 0;
    for (i32 q = q0; q < q1; q++) {
        f32 e = A[q].y1 + (q + 1 < q1 || keep ? A[q].m : 0) - cur;
        if (e > u) u = e;
    }
    return u;
}

// Fill columns of height H from o0 with pieces A[0..n): the column count;
// column tops in o (up to maxo of them), the tallest column's content
// height in *used. Strict (balancing): a break that would leave fewer
// lines than orphans or widows allow, or a piece taller than H, fails the
// height (a huge count).
static i32 gal_mcfill_(gal_mcatom const *A, i32 n, f32 o0, f32 H, f32 *o, i32 maxo, f32 *used, b32 strict)
{
    i32 k = 0, start = 0;
    f32 cur = o0, u = 0, e = 0.01f;
    if (o && maxo > 0) o[0] = o0;
    for (i32 i = 0; i < n; i++) {
        i32 j = i;
        b32 forced = (A[i].fl & GAL_MCA_FORCE) && i != start;
        if (!forced) {
            // a piece fits with the margin after it (as in Chromium)
            if (A[i].y1 + A[i].m - cur <= H + e) continue;
            if ((A[i].fl & GAL_MCA_SPACE) && H > 1 && cur + H > A[i].y0 + e && (A[i].y1 - cur > H + e || i + 1 == n)) {
                // empty space: the column ends inside it
                f32 cu = gal_mcused_(A, start, i, cur, 0);
                if (H > cu) cu = H;
                if (cu > u) u = cu;
                start = i;
                cur += H;
                k++;
                if (o && k < maxo) o[k] = cur;
                i--;
                continue;
            }
            b32 bare = A[i].y1 - cur <= H + e && i + 1 < n;   // fits if the margin goes
            b32 ok = i != start;
            if (ok && A[i].nl > 1) {
                // orphans and widows
                i32 li = A[i].li, nl = A[i].nl, orph = A[i].orph, wid = A[i].wid;
                if (li < orph) j = i - li;
                else if (nl - li < wid) j = nl - wid >= orph ? i - (li - (nl - wid)) : i - li;
            }
            // break-before/-after: avoid
            while (ok && j > start && (A[j].fl & GAL_MCA_AVOID)) j--;
            if (j <= start) ok = 0;
            if (!ok) {
                // no break before it: it stays (its margin is truncated at
                // the next break), or overflows; balancing then tries taller
                if (bare) continue;
                if (strict && !(A[i].fl & GAL_MCA_SPACE)) return 0x7fffffff;
                if (i == start) continue;
                j = i;
            }
        }
        f32 cu = gal_mcused_(A, start, j, cur, 0);
        if (cu > u) u = cu;
        i = start = j;
        cur = A[i].y0;
        k++;
        if (o && k < maxo) o[k] = cur;
        i--;   // the piece starts the new column: test it there
    }
    f32 cu = gal_mcused_(A, start, n, cur, 1);
    if (cu > u) u = cu;
    *used = u;
    return k + 1;
}

// One column set: where its columns start in the flow thread, and how
// they are moved.
typedef struct {
    f32 *o; i32 n;      // column tops in the flow thread
    f32 W, gap, cw;     // column width, gap, content box width
    f32 y, h;           // the set's top (in the container) and height
    b32 rtl;
    i32 mc;             // the container
} gal_mcset;

static i32 gal_mccol_(gal_mcset const *S, f32 t)
{
    i32 lo = 0, hi = S->n - 1;
    while (lo < hi) {
        i32 mid = (lo + hi + 1) / 2;
        if (S->o[mid] <= t + 0.01f) lo = mid; else hi = mid - 1;
    }
    return lo;
}
static f32 gal_mcdx_(gal_mcset const *S, i32 k)
{
    f32 d = k * (S->W + S->gap);
    return S->rtl ? S->cw - S->W - d : d;
}
static f32 gal_mcdy_(gal_mcset const *S, i32 k) { return S->y - S->o[k]; }

// Move line l of block b (with its runs, fragments) by dx, dy.
static void gal_mcmoveline_(gal_L *L, i32 b, i32 l, f32 dx, f32 dy)
{
    gal_lb const *X = &L->X[b];
    gal_line *ln = &L->ln[l];
    ln->x += dx; ln->y += dy; ln->baseline += dy;
    for (i32 r = X->run0; r < X->run1 && r < L->nrn; r++)
        if (L->rn[r].line == l) { L->rn[r].x += dx; L->rn[r].y += dy; L->rn[r].baseline += dy; }
    for (i32 f = X->frag0; f < X->frag1 && f < L->nfr; f++)
        if (L->fr[f].line == l) { L->fr[f].x += dx; L->fr[f].y += dy; }
}

static void gal_mcplace_(gal_L *L, i32 b, f32 ty, f32 fx, f32 fy, gal_mcset const *S);

// Move child c to its column (and its content, if it spans columns); its
// parent's top is at ty in the flow thread, moved by (fx, fy).
static void gal_mcplacechild_(gal_L *L, i32 c, f32 ty, f32 fx, f32 fy, gal_mcset const *S)
{
    gal_box *y = &L->B[c];
    if (y->kind == GAL_BOX_MARKER || (y->flags & GAL_BF_ABS)) return;
    f32 cy = ty + y->y;
    i32 k0 = gal_mccol_(S, cy), k1 = k0;
    b32 split = !(y->flags & GAL_BF_FLOAT) && gal_mcsplits_(L, c) && !gal_mcleaf_(L, c);
    if (split) k1 = gal_mccol_(S, cy + y->h - 0.02f);
    f32 ax = gal_mcdx_(S, k0), ay = gal_mcdy_(S, k0);
    y->x += ax - fx;
    y->y += ay - fy;
    if (k1 > k0) {
        gal_mcplace_(L, c, cy, ax, ay, S);
        y = &L->B[c];
        // one piece per column, relative to the first (its box until
        // gal_finish_ makes the box their union)
        f32 top0 = cy + ay, bot = cy + y->h;
        for (i32 k = k0; k <= k1; k++) {
            f32 t = k == k0 ? top0 : S->y;
            f32 e = k == k1 ? bot + gal_mcdy_(S, k) : S->y + S->h;
            gal_bpiece *q = PUSH(L->t, L->bp, L->nbp, L->cbp);
            q->mc = S->mc;
            q->box = c;
            q->dx = gal_mcdx_(S, k) - ax;
            q->dy = t - top0;
            q->w = y->w;
            q->h = e > t ? e - t : 0;
        }
        f32 h = S->y + S->h - top0;
        if (h < y->h) y->h = h > 0 ? h : 0;
    }
}

// Move box b's content to its columns: b's border box top is at ty in
// the flow thread, and b has been moved by (fx, fy).
static void gal_mcplace_(gal_L *L, i32 b, f32 ty, f32 fx, f32 fy, gal_mcset const *S)
{
    gal_box *x = &L->B[b];
    gal_lb const *X = &L->X[b];
    if (x->kind == GAL_BOX_TABLE) {
        // rows with their cells (all relative to the table), groups and
        // captions by where they start
        for (i32 g = x->first; g >= 0; g = L->B[g].next) {
            if (!gal_mcrowgroup_(&L->B[g])) { gal_mcplacechild_(L, g, ty, fx, fy, S); continue; }
            for (i32 r = L->B[g].first; r >= 0; r = L->B[r].next) {
                f32 rx = L->B[r].x, ry = L->B[r].y;
                gal_mcplacechild_(L, r, ty, fx, fy, S);
                f32 dx = L->B[r].x - rx, dy = L->B[r].y - ry;
                for (i32 c = L->B[r].first; c >= 0; c = L->B[c].next) { L->B[c].x += dx; L->B[c].y += dy; }
            }
            gal_mcplacechild_(L, g, ty, fx, fy, S);
        }
        return;
    }
    if (!X->ifc) {
        for (i32 c = x->first; c >= 0; c = L->B[c].next) gal_mcplacechild_(L, c, ty, fx, fy, S);
        return;
    }
    for (i32 l = x->line; l < x->line + x->nlines; l++) {
        if (L->ln[l].box != b) continue;
        i32 k = gal_mccol_(S, ty + L->ln[l].y);
        f32 dx = gal_mcdx_(S, k) - fx, dy = gal_mcdy_(S, k) - fy;
        if (dx != 0 || dy != 0) gal_mcmoveline_(L, b, l, dx, dy);
    }
    // atomic inlines, floats and blocks inside inlines are in the
    // block's coordinates: they go with their line
    for (i32 q = 0; q < X->nit; q++) {
        gal_iitem const *it = gal_iat_(L, b, q);
        if (it->kind != GAL_II_ATOMIC && it->kind != GAL_II_FLOAT && it->kind != GAL_II_BLOCK) continue;
        gal_box *y = &L->B[it->box];
        i32 k = gal_mccol_(S, ty + y->y + (it->kind == GAL_II_ATOMIC ? y->h / 2 : 0));
        y->x += gal_mcdx_(S, k) - fx;
        y->y += gal_mcdy_(S, k) - fy;
    }
}

// The column height for pieces P[0..n) from o0: balanced into N columns,
// or the limit (column-fill: auto), at most the limit (-1: none).
static f32 gal_mcheight_(gal_mcatom const *P, i32 n, f32 o0, i32 N, f32 limit, b32 fillauto)
{
    f32 used;
    if (fillauto) return limit;
    f32 hi = 0, lo = 0;
    for (i32 q = 0; q < n; q++) if (P[q].y1 + P[q].m - o0 > hi) hi = P[q].y1 + P[q].m - o0;
    if (N > 1) {
        // the least height that needs at most N columns
        for (i32 it = 0; it < 40 && hi - lo > 0.01f; it++) {
            f32 mid = (lo + hi) / 2;
            if (gal_mcfill_(P, n, o0, mid, 0, 0, &used, 1) <= N) hi = mid; else lo = mid;
        }
    }
    gal_mcfill_(P, n, o0, hi, 0, 0, &used, 0);
    f32 H = used;
    if (limit >= 0 && H > limit) H = limit;
    return H > 0 ? H : 0;
}

// Lay out multicol container b's content into columns; *contenth gets
// the content height.
static void gal_lmulticol_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    f32 pbh = gal_pbh_(x);
    f32 U = x->w - pbh;
    f32 gap = gal_mcgap_(s, U);
    i32 N;
    f32 W;
    gal_mccols_(s, U, gap, &N, &W);
    f32 top = x->border[0] + x->padding[0], cl = x->border[3] + x->padding[3];
    // the flow thread: one column of the column width
    f32 w0 = x->w;
    x->w = W + pbh;
    b32 cbottom = 0;
    gal_lflow_(L, b, c, &cbottom);
    x = &L->B[b];
    x->w = w0;
    // the height columns may take: a definite height, or max-height
    f32 limit = -1;
    {
        f32 h0 = L->X[b].hset ? x->h : gal_boxsize_(x, &s->height, c->cbh, 0);
        if (h0 >= 0) limit = h0 - gal_pbv_(x);
        f32 mh = gal_boxsize_(x, &s->max_height, c->cbh, 0);
        if (mh >= 0 && (limit < 0 || mh - gal_pbv_(x) < limit)) limit = mh - gal_pbv_(x);
        if (h0 >= 0 || mh >= 0) { if (limit < 0) limit = 0; }
    }
    b32 fillauto = s->column_fill == GAL_COLUMNFILL_AUTO && limit >= 0;
    // drop this box's column rules and pieces from earlier layouts
    {
        i32 k = 0;
        for (i32 r = 0; r < L->ncr; r++) if (L->cr[r].box != b) L->cr[k++] = L->cr[r];
        L->ncr = k;
        k = 0;
        for (i32 r = 0; r < L->nbp; r++) if (L->bp[r].mc != b) L->bp[k++] = L->bp[r];
        L->nbp = k;
    }
    gal_mark mark = gal_scratchmark_(L);
    gal_mcset S;
    gal_zero_(&S, (iz)sizeof(S));
    S.W = W; S.gap = gap; S.cw = U;
    S.rtl = s->direction == GAL_DIRECTION_RTL;
    S.mc = b;
    f32 cury = top;       // where the next column set or spanner goes
    f32 o0 = top;         // where the next set starts in the flow thread
    b32 ifc = L->X[b].ifc;
    i32 ch = ifc ? -1 : L->B[b].first;
    f32 pendm = 0;        // a margin collapsing with the next spanner's
    for (;;) {
        // a column set: the children up to the next spanner
        i32 from = ch, n = 0;
        if (ifc) gal_mcatoms_(L, b, 0, 1, 0, &n);
        else {
            u8 pend = 0;
            for (; ch >= 0 && !gal_mcspanner_(L, ch); ch = L->B[ch].next) pend = gal_mcchild_(L, ch, L->B[ch].y, pend, 0, &n);
        }
        pendm = 0;
        if (n > 0) {
            gal_mcatom *P = (gal_mcatom *)gal_scratch_(L, (iz)sizeof(gal_mcatom) * n);
            i32 m = 0;
            if (ifc) gal_mcatoms_(L, b, 0, 1, P, &m);
            else {
                u8 pend = 0;
                for (i32 q = from; q != ch; q = L->B[q].next) pend = gal_mcchild_(L, q, L->B[q].y, pend, P, &m);
            }
            n = m;
            // at the end of the container the last margin is truncated;
            // before a spanner it counts (as in Chromium)
            f32 lastm = P[n - 1].m;
            if (ch < 0) P[n - 1].m = 0;
            f32 H = gal_mcheight_(P, n, o0, N, limit, fillauto), used;
            i32 ncol = gal_mcfill_(P, n, o0, H, 0, 0, &used, 0);
            S.o = (f32 *)gal_scratch_(L, (iz)sizeof(f32) * ncol);
            S.n = gal_mcfill_(P, n, o0, H, S.o, ncol, &used, 0);
            S.y = cury;
            S.h = H;
            if (S.n == 1 && ch >= 0 && lastm > 0 && limit < 0) {
                // one column: its last margin joins the spanner's
                S.h = H - lastm > 0 ? H - lastm : 0;
                pendm = lastm;
            }
            if (ifc) gal_mcplace_(L, b, 0, 0, 0, &S);
            else for (i32 q = from; q != ch; q = L->B[q].next) gal_mcplacechild_(L, q, 0, 0, 0, &S);
            // rules between columns that have content
            if (s->column_rule_width > 0) {
                f32 rw = s->column_rule_width;
                for (i32 k = 0; k + 1 < S.n; k++) {
                    f32 gx = gal_mcdx_(&S, k) + (S.rtl ? -gap / 2 : W + gap / 2);
                    gal_colrule *r = PUSH(L->t, L->cr, L->ncr, L->ccr);
                    r->box = b;
                    r->x = cl + gx - rw / 2;
                    r->y = S.y;
                    r->w = rw;
                    r->h = S.h;
                }
            }
            cury += S.h;
        } else if (!ifc) {
            // floats and positioned boxes only
            for (i32 q = from; q != ch; q = L->B[q].next) {
                gal_box *y = &L->B[q];
                if (y->flags & GAL_BF_FLOAT) y->y += cury - o0;
            }
        }
        if (ifc || ch < 0) break;
        // the spanner: laid out again across the whole width, below
        gal_box *y = &L->B[ch];
        o0 = y->y + y->h + y->margin[2];
        gal_blockwidth_(L, ch, U, U);
        gal_lc cc;
        gal_zero_(&cc, (iz)sizeof(cc));
        cc.cbw = U;
        cc.cbh = gal_childcbh_(L, b, c->cbh);
        cc.bfc = c->bfc;
        y = &L->B[ch];
        y->x = cl + y->margin[3];
        y->y = cury + (y->margin[0] > pendm ? y->margin[0] : pendm);
        gal_lbox_(L, ch, &cc);
        y = &L->B[ch];
        cury = y->y + y->h + y->margin[2];
        ch = y->next;
    }
    gal_scratchreset_(L, mark);
    *contenth = cury - top;
}
