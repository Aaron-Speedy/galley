// ----------------------------------------------------------------------
// Layout: tables (CSS 2.1 section 17, with the automatic layout most
// browsers share)
// ----------------------------------------------------------------------
static b32 gal_isrowgroup_(i32 d)
{
    return d == GAL_DISPLAY_TABLE_ROW_GROUP || d == GAL_DISPLAY_TABLE_HEADER_GROUP || d == GAL_DISPLAY_TABLE_FOOTER_GROUP;
}

// Wrap the children [r0 .. after) of p in a new anonymous box of display.
static i32 gal_wrapanon_(gal_L *L, i32 p, i32 r0, i32 after, i32 display)
{
    i32 kind = display == GAL_DISPLAY_TABLE_CELL ? GAL_BOX_BLOCK : GAL_BOX_TABLE;
    gal_box *a = gal_bnew_(L, L->B[p].node, kind, gal_anonstyle_(L, L->B[p].style, display), -1);
    i32 ab = L->nb - 1;
    a->flags |= GAL_BF_ANON;
    gal_binsert_(L, p, ab, r0);
    for (i32 q = r0; q != after;) {
        i32 nx = L->B[q].next;
        gal_bmove_(L, q, ab);
        q = nx;
    }
    return ab;
}

// Make a table's children proper: rows in row groups, cells in rows.
static void gal_tablefix_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    i32 d = x->style->display;
    i32 want;   // the display children must have
    if (d == GAL_DISPLAY_TABLE || d == GAL_DISPLAY_INLINE_TABLE) want = GAL_DISPLAY_TABLE_ROW_GROUP;
    else if (gal_isrowgroup_(d)) want = GAL_DISPLAY_TABLE_ROW;
    else if (d == GAL_DISPLAY_TABLE_ROW) want = GAL_DISPLAY_TABLE_CELL;
    else return;
    i32 c = x->first;
    while (c >= 0) {
        gal_box *y = &L->B[c];
        i32 yd = y->style->display;
        b32 ok;
        if (want == GAL_DISPLAY_TABLE_ROW_GROUP)
            ok = gal_isrowgroup_(yd) || yd == GAL_DISPLAY_TABLE_CAPTION || yd == GAL_DISPLAY_TABLE_COLUMN ||
                 yd == GAL_DISPLAY_TABLE_COLUMN_GROUP;
        else ok = yd == want && y->kind != GAL_BOX_TEXT;
        if (y->kind == GAL_BOX_TEXT && gal_allcollapsible_(L->X[c].text, y->style)) {
            // white space between table parts vanishes
            i32 nx = y->next;
            if (y->prev >= 0) L->B[y->prev].next = y->next; else L->B[b].first = y->next;
            if (y->next >= 0) L->B[y->next].prev = y->prev; else L->B[b].last = y->prev;
            y->parent = -1;
            c = nx;
            continue;
        }
        if (ok || (y->flags & GAL_BF_ABS)) { c = y->next; continue; }
        // a run of children that are not what the table part wants
        i32 r1 = c;
        for (i32 q = c; q >= 0; q = L->B[q].next) {
            gal_box *z = &L->B[q];
            i32 zd = z->style->display;
            b32 zok = want == GAL_DISPLAY_TABLE_ROW_GROUP
                ? (gal_isrowgroup_(zd) || zd == GAL_DISPLAY_TABLE_CAPTION || zd == GAL_DISPLAY_TABLE_COLUMN || zd == GAL_DISPLAY_TABLE_COLUMN_GROUP)
                : (zd == want && z->kind != GAL_BOX_TEXT);
            if (zok) break;
            r1 = q;
        }
        i32 after = L->B[r1].next;
        // rows directly in a table go in an anonymous row group; anything
        // else in a row group in an anonymous row; in a row, in a cell
        i32 wd = want;
        if (want == GAL_DISPLAY_TABLE_ROW_GROUP && yd != GAL_DISPLAY_TABLE_ROW && !gal_isrowgroup_(yd)) wd = GAL_DISPLAY_TABLE_ROW_GROUP;
        i32 ab = gal_wrapanon_(L, b, c, after, wd);
        x = &L->B[b];
        gal_tablefix_(L, ab);
        c = after;
    }
    for (c = L->B[b].first; c >= 0; c = L->B[c].next) {
        i32 yd = L->B[c].style->display;
        if (gal_isrowgroup_(yd) || yd == GAL_DISPLAY_TABLE_ROW) gal_tablefix_(L, c);
    }
}

// An HTML integer attribute (colspan, rowspan), or dflt.
static i32 gal_attrint_(gal_doc *d, i32 node, gal_atom a, i32 dflt, i32 lo, i32 hi)
{
    if (node <= 0) return dflt;
    gal_str v = gal_trim_(gal_attr_get(d, node, a));
    if (!v.len || !gal_isdigit_((u8)v.data[0])) return dflt;
    i64 r = 0;
    for (iz i = 0; i < v.len && gal_isdigit_((u8)v.data[i]); i++) if (r < 100000) r = r * 10 + (v.data[i] - '0');
    if (r < lo) r = lo;
    if (r > hi) r = hi;
    return (i32)r;
}

typedef struct { i32 box, row, col, rs, cs; f32 minw, maxw; } gal_tcell;

typedef struct {
    i32 *rows; i32 nrows;            // row boxes in display order
    gal_tcell *cells; i32 ncells;
    i32 ncols;
    f32 *colmin, *colmax, *colfix;   // colfix: a specified width (-1 none)
    f32 *colpct;                     // a percentage width (0 none)
    f32 hs, vs;                      // border spacing
    b32 collapse;
} gal_tgrid;

// The rows of the table in order (header groups, bodies, footer groups),
// and the cell grid.
static void gal_tablegrid_(gal_L *L, i32 b, gal_tgrid *G)
{
    gal_box *x = &L->B[b];
    gal_doc *d = L->d;
    gal_zero_(G, (iz)sizeof(*G));
    G->collapse = x->style->border_collapse == GAL_BORDERCOLLAPSE_COLLAPSE;
    G->hs = G->collapse ? 0 : x->style->border_spacing[0];
    G->vs = G->collapse ? 0 : x->style->border_spacing[1];
    i32 cap = 0;
    for (i32 pass = 0; pass < 3; pass++) {
        for (i32 g = x->first; g >= 0; g = L->B[g].next) {
            i32 gd = L->B[g].style->display;
            if (!gal_isrowgroup_(gd)) continue;
            i32 ord = gd == GAL_DISPLAY_TABLE_HEADER_GROUP ? 0 : gd == GAL_DISPLAY_TABLE_FOOTER_GROUP ? 2 : 1;
            if (ord != pass) continue;
            for (i32 r = L->B[g].first; r >= 0; r = L->B[r].next) {
                if (L->B[r].style->display != GAL_DISPLAY_TABLE_ROW) continue;
                *PUSH(L->t, G->rows, G->nrows, cap) = r;
            }
        }
    }
    // place cells: occupied slots per row (rowspans from rows above)
    i32 ccap = 0;
    i32 *colfill = 0;   // for each column, the row up to which it is taken
    i32 nfill = 0, cfill = 0;
    for (i32 ri = 0; ri < G->nrows; ri++) {
        i32 col = 0;
        // the row's group: rowspan 0 spans to its end
        i32 gend = ri;
        while (gend + 1 < G->nrows && L->B[G->rows[gend + 1]].parent == L->B[G->rows[ri]].parent) gend++;
        for (i32 c = L->B[G->rows[ri]].first; c >= 0; c = L->B[c].next) {
            gal_box *y = &L->B[c];
            if (y->style->display != GAL_DISPLAY_TABLE_CELL) continue;
            while (col < nfill && colfill[col] > ri) col++;
            i32 node = (y->flags & GAL_BF_ANON) ? 0 : y->node;
            i32 cs = gal_attrint_(d, node, GAL_A_colspan, 1, 1, 1000);
            i32 rs = gal_attrint_(d, node, GAL_A_rowspan, 1, 0, 65534);
            if (rs == 0) rs = gend - ri + 1;
            if (ri + rs > G->nrows) rs = G->nrows - ri;
            if (rs < 1) rs = 1;
            if (col + cs > GAL_MAX_TRACKS) cs = GAL_MAX_TRACKS - col > 0 ? GAL_MAX_TRACKS - col : 1;
            gal_tcell *tc = PUSH(L->t, G->cells, G->ncells, ccap);
            tc->box = c; tc->row = ri; tc->col = col; tc->rs = rs; tc->cs = cs;
            while (nfill < col + cs) *PUSH(L->t, colfill, nfill, cfill) = 0;
            for (i32 k = col; k < col + cs; k++) colfill[k] = ri + rs;
            col += cs;
            if (col > G->ncols) G->ncols = col;
        }
    }
    if (nfill > G->ncols) G->ncols = nfill;
}

// Column minimum and maximum widths from the cells (and col elements).
static void gal_tableautodist_(gal_tgrid const *G, f32 *cw, f32 avail);

static void gal_tablecols_(gal_L *L, i32 b, gal_tgrid *G, f32 tablew)
{
    i32 nc = G->ncols;
    G->colmin = NEW(L->t, nc + 1, f32);
    G->colmax = NEW(L->t, nc + 1, f32);
    G->colfix = NEW(L->t, nc + 1, f32);
    G->colpct = NEW(L->t, nc + 1, f32);
    for (i32 k = 0; k < nc; k++) G->colfix[k] = -1;
    // col and colgroup widths
    i32 ci = 0;
    gal_box *x = &L->B[b];
    for (i32 c = x->first; c >= 0 && ci < nc; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        i32 yd = y->style->display;
        if (yd != GAL_DISPLAY_TABLE_COLUMN && yd != GAL_DISPLAY_TABLE_COLUMN_GROUP) continue;
        i32 first = y->first;
        if (yd == GAL_DISPLAY_TABLE_COLUMN_GROUP && first >= 0) {
            for (i32 cc = first; cc >= 0 && ci < nc; cc = L->B[cc].next) {
                gal_box *z = &L->B[cc];
                i32 span = gal_attrint_(L->d, z->node, GAL_A_span, 1, 1, 1000);
                gal_len const *zw = &z->style->width;
                f32 w = zw->kind == GAL_L_LEN && !zw->haspct ? zw->px : -1;
                f32 pc = zw->kind == GAL_L_LEN && zw->haspct && zw->px == 0 && zw->pct > 0 ? zw->pct : 0;
                for (i32 s2 = 0; s2 < span && ci < nc; s2++, ci++) { G->colfix[ci] = w; G->colpct[ci] = pc; }
            }
            continue;
        }
        i32 span = gal_attrint_(L->d, y->node, GAL_A_span, 1, 1, 1000);
        gal_len const *yw = &y->style->width;
        f32 w = yw->kind == GAL_L_LEN && !yw->haspct ? yw->px : -1;
        f32 pc = yw->kind == GAL_L_LEN && yw->haspct && yw->px == 0 && yw->pct > 0 ? yw->pct : 0;
        for (i32 s2 = 0; s2 < span && ci < nc; s2++, ci++) { G->colfix[ci] = w; G->colpct[ci] = pc; }
    }
    // single-column cells first, then spanning cells add what they need
    for (i32 pass = 0; pass < 2; pass++) {
        for (i32 q = 0; q < G->ncells; q++) {
            gal_tcell *tc = &G->cells[q];
            if ((tc->cs == 1) != (pass == 0)) continue;
            gal_box *y = &L->B[tc->box];
            f32 mn, mx;
            gal_intrinsic_(L, tc->box, &mn, &mx);
            f32 spec = -1;
            if (y->style->width.kind == GAL_L_LEN && !y->style->width.haspct) {
                gal_edges_(y, 0);
                spec = y->style->width.px + (y->style->box_sizing == GAL_BOXSIZING_CONTENT_BOX ? gal_pbh_(y) : 0);
                // the column's minimum is still the content's: a specified
                // width gives way when the table is narrower (as Blink)
                if (L->X[tc->box].hasintr & 1) mn = L->X[tc->box].cminc;
                if (spec < mn) spec = mn;
                mx = spec;
            }
            tc->minw = mn;
            tc->maxw = mx;
            gal_len const *yw = &y->style->width;
            if (yw->kind == GAL_L_LEN && yw->haspct && yw->px == 0 && yw->pct > 0) {
                if (tc->cs == 1) { if (yw->pct > G->colpct[tc->col]) G->colpct[tc->col] = yw->pct; }
                else {
                    // a spanning cell's percentage: to its columns without one
                    f32 have = 0;
                    i32 nfree = 0;
                    for (i32 k = tc->col; k < tc->col + tc->cs; k++) { have += G->colpct[k]; nfree += G->colpct[k] <= 0; }
                    if (yw->pct > have && nfree)
                        for (i32 k = tc->col; k < tc->col + tc->cs; k++) if (G->colpct[k] <= 0) G->colpct[k] = (yw->pct - have) / (f32)nfree;
                }
            }
            if (tc->cs == 1) {
                if (mn > G->colmin[tc->col]) G->colmin[tc->col] = mn;
                if (mx > G->colmax[tc->col]) G->colmax[tc->col] = mx;
                if (spec >= 0 && spec > G->colfix[tc->col]) G->colfix[tc->col] = spec;
            } else {
                f32 hmn = G->hs * (f32)(tc->cs - 1), hmx = hmn;
                for (i32 k = tc->col; k < tc->col + tc->cs; k++) { hmn += G->colmin[k]; hmx += G->colmax[k]; }
                if (mn > hmn) {
                    // as Blink: the columns laid out at the cell's minimum
                    // (the automatic distribution over the span) are
                    // their minimums
                    gal_tgrid S = *G;
                    S.ncols = tc->cs;
                    S.colmin += tc->col; S.colmax += tc->col; S.colfix += tc->col; S.colpct += tc->col;
                    f32 *w = NEW(L->t, tc->cs, f32);
                    gal_tableautodist_(&S, w, mn - G->hs * (f32)(tc->cs - 1));
                    for (i32 k = 0; k < tc->cs; k++) if (w[k] > G->colmin[tc->col + k]) G->colmin[tc->col + k] = w[k];
                }
                if (mx > hmx) {
                    // as Blink: to the auto columns, failing those the
                    // fixed ones, failing those all, in proportion to
                    // their max widths
                    for (i32 cls = 0; cls < 3; cls++) {
                        f32 sum = 0;
                        i32 n = 0;
                        for (i32 k = tc->col; k < tc->col + tc->cs; k++) {
                            i32 c2 = G->colpct[k] > 0 ? 2 : G->colfix[k] >= 0 ? 1 : 0;
                            if (cls < 2 && c2 != cls) continue;
                            n++;
                            sum += G->colmax[k];
                        }
                        if (!n) continue;
                        for (i32 k = tc->col; k < tc->col + tc->cs; k++) {
                            i32 c2 = G->colpct[k] > 0 ? 2 : G->colfix[k] >= 0 ? 1 : 0;
                            if (cls < 2 && c2 != cls) continue;
                            G->colmax[k] += sum > 0 ? (mx - hmx) * G->colmax[k] / sum : (mx - hmx) / (f32)n;
                        }
                        break;
                    }
                }
            }
        }
    }
    // percentages add up to at most 100%; they beat fixed widths
    f32 tp = 0;
    for (i32 k = 0; k < nc; k++) {
        if (G->colpct[k] <= 0) continue;
        if (tp + G->colpct[k] > 100) G->colpct[k] = 100 - tp;
        tp += G->colpct[k];
        if (G->colpct[k] > 0) G->colfix[k] = -1;
    }
    for (i32 k = 0; k < nc; k++) {
        if (G->colfix[k] >= 0) {
            if (G->colfix[k] < G->colmin[k]) G->colfix[k] = G->colmin[k];
            G->colmax[k] = G->colfix[k] > G->colmin[k] ? G->colfix[k] : G->colmin[k];
        }
        if (G->colmax[k] < G->colmin[k]) G->colmax[k] = G->colmin[k];
    }
    (void)tablew;
}

// The table's edges in the box: in the collapsing model, half the outer
// cells' borders (approximated by the table's own border).
static f32 gal_tablepbh_(gal_box *x) { return gal_pbh_(x); }

static void gal_tableintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc)
{
    gal_tgrid G;
    gal_tablegrid_(L, b, &G);
    gal_tablecols_(L, b, &G, -1);
    f32 mn = G.hs * (f32)(G.ncols + 1), mx = mn;
    if (!G.ncols) mn = mx = 0;
    for (i32 k = 0; k < G.ncols; k++) { mn += G.colmin[k]; mx += G.colmax[k]; }
    {
        // percentage columns: the width at which each gets its share
        f32 tp = 0, rest = 0, need = 0;
        for (i32 k = 0; k < G.ncols; k++) {
            if (G.colpct[k] > 0) { tp += G.colpct[k]; f32 w = G.colmax[k] * 100 / G.colpct[k]; if (w > need) need = w; }
            else rest += G.colmax[k];
        }
        if (tp > 0) {
            if (tp < 100) { f32 w = rest * 100 / (100 - tp); if (w > need) need = w; }
            need += G.hs * (f32)(G.ncols + 1);
            if (need > mx) mx = need;
            if (mx > GAL_MAX_PX) mx = GAL_MAX_PX;
        }
    }
    // captions widen the table
    for (i32 c = L->B[b].first; c >= 0; c = L->B[c].next) {
        if (L->B[c].style->display != GAL_DISPLAY_TABLE_CAPTION) continue;
        f32 a, cc;
        gal_intrinsic_(L, c, &a, &cc);
        if (a > mn) mn = a;
    }
    *minc = mn;
    *maxc = mx < mn ? mn : mx;
}

// The height a box's content needs: its lines and in-flow children, plus
// its bottom padding and border (what the box would be with height auto).
static f32 gal_contentextent_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    f32 bot = x->border[0] + x->padding[0];
    for (i32 l = x->line; l < x->line + x->nlines && l < L->nln; l++) {
        if (L->ln[l].box == b && L->ln[l].y + L->ln[l].h > bot) bot = L->ln[l].y + L->ln[l].h;
    }
    for (i32 c = x->first; c >= 0; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        if (y->kind == GAL_BOX_INLINE || y->kind == GAL_BOX_TEXT || y->kind == GAL_BOX_BR || (y->flags & (GAL_BF_ABS | GAL_BF_INLINE)) || y->kind == GAL_BOX_MARKER) continue;
        if (y->y + y->h + y->margin[2] > bot) bot = y->y + y->h + y->margin[2];
    }
    return bot + x->padding[2] + x->border[2];
}

// Move the content of a box down by dy (cell vertical alignment).
static void gal_shiftcontent_(gal_L *L, i32 b, f32 dy)
{
    gal_box *x = &L->B[b];
    for (i32 c = x->first; c >= 0; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        if (y->kind == GAL_BOX_INLINE || y->kind == GAL_BOX_TEXT) continue;
        y->y += dy;
    }
    for (i32 l = x->line; l < x->line + x->nlines && l < L->nln; l++) {
        if (L->ln[l].box != b) continue;
        L->ln[l].y += dy;
        L->ln[l].baseline += dy;
    }
    gal_lb *X = &L->X[b];
    for (i32 r = X->run0; r < X->run1 && r < L->nrn; r++) {
        i32 l = L->rn[r].line;
        if (l >= x->line && l < x->line + x->nlines) { L->rn[r].y += dy; L->rn[r].baseline += dy; }
    }
    for (i32 f = X->frag0; f < X->frag1 && f < L->nfr; f++) {
        i32 l = L->fr[f].line;
        if (l >= x->line && l < x->line + x->nlines) L->fr[f].y += dy;
    }
    if (x->baseline >= 0) x->baseline += dy;
    if (L->X[b].lastbase >= 0) L->X[b].lastbase += dy;
    // atomic inlines and floats on its lines are children with y set
}

// Column widths in the automatic layout, as Blink's: from the columns'
// minimums, widen percentage columns to their share of the width, then
// columns with a specified width to it, then the others to their
// maximums, each step in proportion; space beyond every maximum goes to
// the auto columns, failing those the fixed ones, failing those the
// percentage ones.
static void gal_tableautodist_(gal_tgrid const *G, f32 *cw, f32 avail)
{
    i32 nc = G->ncols;
    if (!nc) return;
    f32 *tgt = cw;   // first the targets of the step being taken
    f32 gmin = 0, gpct = 0, gspec = 0, gmax = 0;
    for (i32 k = 0; k < nc; k++) {
        f32 mn = G->colmin[k], mx = G->colmax[k] > mn ? G->colmax[k] : mn;
        gmin += mn;
        if (G->colpct[k] > 0) {
            f32 p = G->colpct[k] * avail / 100;
            if (p < mn) p = mn;
            gpct += p; gspec += p; gmax += p;
        } else if (G->colfix[k] >= 0) { gpct += mn; gspec += mx; gmax += mx; }
        else { gpct += mn; gspec += mn; gmax += mx; }
    }
    // step: 0 to percentages, 1 to specified widths, 2 to maximums
    i32 step = avail <= gmin ? -1 : avail < gpct ? 0 : avail < gspec ? 1 : avail < gmax ? 2 : 3;
    f32 lo = step == 0 ? gmin : step == 1 ? gpct : gspec, hi = step == 0 ? gpct : step == 1 ? gspec : gmax;
    f32 ratio = step >= 0 && step < 3 && hi > lo ? (avail - lo) / (hi - lo) : 0;
    for (i32 k = 0; k < nc; k++) {
        f32 mn = G->colmin[k], mx = G->colmax[k] > mn ? G->colmax[k] : mn;
        b32 pc = G->colpct[k] > 0, fx = !pc && G->colfix[k] >= 0;
        f32 p = pc ? G->colpct[k] * avail / 100 : 0;
        if (p < mn) p = mn;
        // the column's width at the guesses below and above avail
        f32 a = mn, z = mn;
        if (pc) { a = step >= 1 ? p : mn; z = p; }
        else if (fx) { a = step >= 2 ? mx : mn; z = step >= 1 ? mx : mn; }
        else { a = step >= 3 ? mx : mn; z = step >= 2 ? mx : mn; }
        if (step < 0) tgt[k] = mn;
        else tgt[k] = a + (z - a) * ratio;
    }
    if (step < 3) return;
    f32 extra = avail - gmax;
    for (i32 cls = 0; cls < 3; cls++) {
        // 0: auto columns, 1: fixed, 2: percentages
        f32 sum = 0;
        i32 n = 0;
        for (i32 k = 0; k < nc; k++) {
            i32 c2 = G->colpct[k] > 0 ? 2 : G->colfix[k] >= 0 ? 1 : 0;
            if (c2 != cls) continue;
            n++;
            sum += cls == 2 ? G->colpct[k] : cw[k];
        }
        if (!n) continue;
        for (i32 k = 0; k < nc; k++) {
            i32 c2 = G->colpct[k] > 0 ? 2 : G->colfix[k] >= 0 ? 1 : 0;
            if (c2 != cls) continue;
            f32 wgt = cls == 2 ? G->colpct[k] : cw[k];
            cw[k] += sum > 0 ? extra * wgt / sum : extra / (f32)n;
        }
        return;
    }
}

// A table taller than its rows (as Blink): percentage rows take their
// share of the height first; the rest goes to the row groups (bodies
// before headers and footers) in proportion to their heights, and in
// each to its unconstrained rows with a height in proportion to those,
// failing them its unconstrained rows equally, failing those all its
// rows in proportion (or its last row).
static b32 gal_pctrow_(gal_L *L, i32 r)
{
    gal_len const *h = &L->B[r].style->height;
    return h->kind == GAL_L_LEN && h->haspct && h->px == 0 && h->pct > 0;
}

static void gal_tablegrowrows_(gal_L *L, gal_tgrid const *G, f32 *rh, f32 const *rfix, f32 want)
{
    i32 nr = G->nrows;
    f32 have = 0;
    for (i32 r = 0; r < nr; r++) have += rh[r];
    for (i32 r = 0; r < nr && have < want; r++) {
        if (!gal_pctrow_(L, G->rows[r])) continue;
        f32 t = L->B[G->rows[r]].style->height.pct * want / 100;
        if (t <= rh[r]) continue;
        f32 add = t - rh[r];
        if (add > want - have) add = want - have;
        rh[r] += add;
        have += add;
    }
    if (have >= want) return;
    f32 ex = want - have;
    // the row groups: runs of rows with the same parent
    for (i32 pass = 0; pass < 2 && ex > 0; pass++) {
        f32 tot = 0;
        i32 ng = 0;
        for (i32 r = 0; r < nr; r++) {
            i32 gd = L->B[L->B[G->rows[r]].parent].style->display;
            if (pass == 0 && gd != GAL_DISPLAY_TABLE_ROW_GROUP) continue;
            tot += rh[r];
            // a group's height includes the spacing between its rows
            if (r == 0 || L->B[G->rows[r]].parent != L->B[G->rows[r - 1]].parent) ng++;
            else tot += G->vs;
        }
        if (!ng) continue;
        for (i32 r0 = 0; r0 < nr;) {
            i32 r1 = r0;
            while (r1 + 1 < nr && L->B[G->rows[r1 + 1]].parent == L->B[G->rows[r0]].parent) r1++;
            i32 gd = L->B[L->B[G->rows[r0]].parent].style->display;
            if (pass == 1 || gd == GAL_DISPLAY_TABLE_ROW_GROUP) {
                f32 gh = 0;
                for (i32 r = r0; r <= r1; r++) gh += rh[r] + (r > r0 ? G->vs : 0);
                f32 gx = tot > 0 ? ex * gh / tot : ex / (f32)ng;
                f32 su = 0, sa = 0;
                i32 nu = 0;
                for (i32 r = r0; r <= r1; r++) {
                    sa += rh[r];
                    if (rfix[r] < 0 && !gal_pctrow_(L, G->rows[r])) { nu++; su += rh[r]; }
                }
                for (i32 r = r0; r <= r1; r++) {
                    b32 un = rfix[r] < 0 && !gal_pctrow_(L, G->rows[r]);
                    if (su > 0) { if (un) rh[r] += gx * rh[r] / su; }
                    else if (nu) { if (un) rh[r] += gx / (f32)nu; }
                    else if (sa > 0) rh[r] += gx * rh[r] / sa;
                    else if (r == r1) rh[r] += gx;
                }
            }
            r0 = r1 + 1;
        }
        ex = 0;
    }
}

static void gal_ltable_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth)
{
    gal_box *x = &L->B[b];
    gal_tgrid G;
    gal_tablegrid_(L, b, &G);
    f32 tw = x->w - gal_tablepbh_(x);   // the table's content width
    gal_tablecols_(L, b, &G, tw);
    i32 nc = G.ncols;
    f32 *cw = NEW(L->t, nc + 1, f32);
    f32 avail = tw - G.hs * (f32)(nc + 1);
    if (avail < 0) avail = 0;
    b32 fixedlayout = x->style->table_layout == GAL_TABLELAYOUT_FIXED && x->style->width.kind != GAL_L_AUTO;
    if (fixedlayout) {
        // widths from the columns and the first row; the rest share equally
        f32 used = 0;
        i32 nfree = 0;
        for (i32 k = 0; k < nc; k++) cw[k] = -1;
        for (i32 k = 0; k < nc; k++) if (G.colfix[k] >= 0 && !(G.colfix[k] == G.colmin[k] && 0)) cw[k] = G.colfix[k];
        for (i32 q = 0; q < G.ncells; q++) {
            gal_tcell *tc = &G.cells[q];
            if (tc->row != 0 || tc->cs != 1) continue;
            gal_box *y = &L->B[tc->box];
            if (y->style->width.kind == GAL_L_LEN && !y->style->width.haspct) {
                gal_edges_(y, tw);
                cw[tc->col] = y->style->width.px + (y->style->box_sizing == GAL_BOXSIZING_CONTENT_BOX ? gal_pbh_(y) : 0);
            }
        }
        for (i32 k = 0; k < nc; k++) { if (cw[k] >= 0) used += cw[k]; else nfree++; }
        f32 rest = avail - used;
        for (i32 k = 0; k < nc; k++) if (cw[k] < 0) cw[k] = nfree ? (rest > 0 ? rest / (f32)nfree : 0) : 0;
        if (!nfree && rest > 0 && nc) for (i32 k = 0; k < nc; k++) cw[k] += used > 0 ? rest * cw[k] / used : rest / (f32)nc;
    } else gal_tableautodist_(&G, cw, avail);
    f32 *colx = NEW(L->t, nc + 2, f32);
    f32 cl = x->border[3] + x->padding[3];
    f32 px = cl + G.hs;
    for (i32 k = 0; k < nc; k++) { colx[k] = px; px += cw[k] + G.hs; }
    colx[nc] = px;
    // captions on top (and bottom)
    f32 y = x->border[0] + x->padding[0];
    for (i32 cpos = 0; cpos < 1; cpos++) {
        for (i32 cb = x->first; cb >= 0; cb = L->B[cb].next) {
            gal_box *cap = &L->B[cb];
            if (cap->style->display != GAL_DISPLAY_TABLE_CAPTION || cap->style->caption_side != GAL_CAPTIONSIDE_TOP) continue;
            gal_edges_(cap, tw);
            gal_blockwidth_(L, cb, tw, tw);
            gal_lc cc;
            gal_zero_(&cc, (iz)sizeof(cc));
            cc.cbw = tw;
            cc.cbh = -1;
            gal_lbox_(L, cb, &cc);
            cap = &L->B[cb];
            cap->x = cl + cap->margin[3];
            cap->y = y + cap->margin[0];
            y = cap->y + cap->h + cap->margin[2];
        }
    }
    f32 gridtop = y;
    // rows: lay out the cells at their widths; row heights
    i32 nr = G.nrows;
    f32 *rh = NEW(L->t, nr + 1, f32), *rbase = NEW(L->t, nr + 1, f32), *rfix = NEW(L->t, nr + 1, f32);
    for (i32 r = 0; r < nr; r++) {
        gal_box *rb = &L->B[G.rows[r]];
        f32 hs = gal_boxsize_(rb, &rb->style->height, -1, 0);
        rh[r] = hs > 0 ? hs : 0;
        rfix[r] = hs;
    }
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        f32 w = colx[tc->col + tc->cs] - G.hs - colx[tc->col];
        gal_lsized_(L, tc->box, w, -1, tw, -1);
        gal_box *cb = &L->B[tc->box];
        f32 hspec = gal_boxsize_(cb, &cb->style->height, -1, 0);
        if (hspec > cb->h) cb->h = hspec;
        if (hspec >= 0 && tc->rs == 1 && hspec > rfix[tc->row]) rfix[tc->row] = hspec;   // a constrained row
        f32 ext = gal_contentextent_(L, tc->box);   // a cell's height is a minimum
        if (ext > cb->h) cb->h = ext;
        if (cb->style->vertical_align == GAL_VALIGN_BASELINE && tc->rs == 1) {
            f32 bl = cb->baseline >= 0 ? cb->baseline : cb->h - cb->border[2] - cb->padding[2];
            if (bl > rbase[tc->row]) rbase[tc->row] = bl;
        }
    }
    // baseline cells raise their row
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        gal_box *cb = &L->B[tc->box];
        f32 need = cb->h;
        if (cb->style->vertical_align == GAL_VALIGN_BASELINE && tc->rs == 1) {
            f32 bl = cb->baseline >= 0 ? cb->baseline : cb->h - cb->border[2] - cb->padding[2];
            need = cb->h + (rbase[tc->row] - bl);
        }
        if (tc->rs == 1 && need > rh[tc->row]) rh[tc->row] = need;
    }
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        if (tc->rs == 1) continue;
        f32 have = G.vs * (f32)(tc->rs - 1);
        for (i32 r = tc->row; r < tc->row + tc->rs; r++) have += rh[r];
        f32 need = L->B[tc->box].h;
        if (need <= have) continue;
        // as Blink: the excess goes to the spanned rows with a height and
        // no specified height, in proportion to their heights; failing
        // those, to the rows with a height; failing those, the last row
        f32 ex = need - have;
        for (i32 pass = 0; pass < 2 && ex > 0; pass++) {
            f32 sum = 0;
            for (i32 r = tc->row; r < tc->row + tc->rs; r++)
                if (rh[r] > 0 && (pass || rfix[r] < 0)) sum += rh[r];
            if (sum <= 0) continue;
            for (i32 r = tc->row; r < tc->row + tc->rs; r++)
                if (rh[r] > 0 && (pass || rfix[r] < 0)) rh[r] += ex * rh[r] / sum;
            ex = 0;
        }
        if (ex > 0) rh[tc->row + tc->rs - 1] += ex;
    }
    // a table taller than its rows: extra height to the rows
    f32 rowsum = G.vs * (f32)(nr + 1);
    for (i32 r = 0; r < nr; r++) rowsum += rh[r];
    if (!nr) rowsum = 0;
    f32 hspec = gal_boxsize_(x, &x->style->height, c->cbh, 0);
    if (hspec >= 0 && nr) {
        f32 want = hspec - gal_pbv_(x) - (gridtop - x->border[0] - x->padding[0]);
        if (want > rowsum) {
            gal_tablegrowrows_(L, &G, rh, rfix, want - G.vs * (f32)(nr + 1));
            rowsum = want;
        }
    }
    f32 *rowy = NEW(L->t, nr + 2, f32);
    f32 py = gridtop + G.vs;
    for (i32 r = 0; r < nr; r++) { rowy[r] = py; py += rh[r] + G.vs; }
    rowy[nr] = py;
    // place cells; stretch them to their rows; vertical alignment
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        gal_box *cb = &L->B[tc->box];
        f32 h = rowy[tc->row + tc->rs] - G.vs - rowy[tc->row];
        f32 ch = gal_contentextent_(L, tc->box);
        f32 dy = 0;
        switch (cb->style->vertical_align) {
        case GAL_VALIGN_MIDDLE: dy = (h - ch) / 2; break;
        case GAL_VALIGN_BOTTOM: dy = h - ch; break;
        case GAL_VALIGN_BASELINE: case GAL_VALIGN_SUB: case GAL_VALIGN_SUPER: case GAL_VALIGN_LENGTH:
        case GAL_VALIGN_TEXT_TOP: case GAL_VALIGN_TEXT_BOTTOM:
            if (tc->rs == 1) {
                f32 bl = cb->baseline >= 0 ? cb->baseline : cb->h - cb->border[2] - cb->padding[2];
                dy = rbase[tc->row] - bl;
            }
            break;
        }
        if (dy < 0) dy = 0;
        if (dy) gal_shiftcontent_(L, tc->box, dy);
        cb->h = h;
        // the cell's position: relative to its row (rows to their groups)
        cb->x = colx[tc->col];
        cb->y = rowy[tc->row];
    }
    // rows and row groups: they span the columns; cells are relative to
    // the table, so give them the table as their reference
    f32 rx = colx[0], rw = nc ? colx[nc] - G.hs - colx[0] : 0;
    for (i32 r = 0; r < nr; r++) {
        gal_box *rb = &L->B[G.rows[r]];
        rb->x = rx; rb->y = rowy[r]; rb->w = rw; rb->h = rh[r];
        L->X[G.rows[r]].relto = b;
    }
    for (i32 q = 0; q < G.ncells; q++) L->X[G.cells[q].box].relto = b;
    for (i32 g = x->first; g >= 0; g = L->B[g].next) {
        gal_box *gb = &L->B[g];
        if (!gal_isrowgroup_(gb->style->display)) {
            if (gb->style->display == GAL_DISPLAY_TABLE_COLUMN || gb->style->display == GAL_DISPLAY_TABLE_COLUMN_GROUP) {
                gb->x = rx; gb->y = gridtop; gb->w = 0; gb->h = 0;
            }
            continue;
        }
        f32 y0 = GAL_INF, y1 = -GAL_INF;
        for (i32 r = 0; r < nr; r++) {
            if (L->B[G.rows[r]].parent != g) continue;
            if (rowy[r] < y0) y0 = rowy[r];
            if (rowy[r] + rh[r] > y1) y1 = rowy[r] + rh[r];
        }
        if (y0 > y1) { y0 = y1 = gridtop; }
        gb->x = rx; gb->y = y0; gb->w = rw; gb->h = y1 - y0;
        L->X[g].relto = b;
    }
    y = gridtop + rowsum;
    // bottom captions
    for (i32 cb = x->first; cb >= 0; cb = L->B[cb].next) {
        gal_box *cap = &L->B[cb];
        if (cap->style->display != GAL_DISPLAY_TABLE_CAPTION || cap->style->caption_side != GAL_CAPTIONSIDE_BOTTOM) continue;
        gal_blockwidth_(L, cb, tw, tw);
        gal_lc cc;
        gal_zero_(&cc, (iz)sizeof(cc));
        cc.cbw = tw;
        cc.cbh = -1;
        gal_lbox_(L, cb, &cc);
        cap = &L->B[cb];
        cap->x = cl + cap->margin[3];
        cap->y = y + cap->margin[0];
        y = cap->y + cap->h + cap->margin[2];
    }
    // the table's baseline: its first row's
    if (nr) x->baseline = rowy[0] + rbase[0];
    L->X[b].lastbase = x->baseline;
    *contenth = y - (x->border[0] + x->padding[0]);
}

// The collapsing border model, resolved once before layout: every edge
// between cells (and the table's outer edges) takes the winning border of
// those meeting there (CSS 2.1 17.6.2.1: hidden, then the widest, then
// the style's rank, then cell over row over row group over table); each
// cell then has half of each of its edges with the winner's style and
// color, and the table half of its outer ones. Cells and the table get
// adjusted copies of their styles.
typedef struct { f32 w; u8 style, prio, hidden; gal_color color; } gal_cedge;

static i32 gal_bsrank_(i32 st)
{
    switch (st) {
    case GAL_BORDERSTYLE_DOUBLE: return 8; case GAL_BORDERSTYLE_SOLID: return 7;
    case GAL_BORDERSTYLE_DASHED: return 6; case GAL_BORDERSTYLE_DOTTED: return 5;
    case GAL_BORDERSTYLE_RIDGE: return 4; case GAL_BORDERSTYLE_OUTSET: return 3;
    case GAL_BORDERSTYLE_GROOVE: return 2; case GAL_BORDERSTYLE_INSET: return 1;
    }
    return 0;
}

static void gal_cedgeput_(gal_cedge *e, gal_cstyle const *s, i32 side, u8 prio)
{
    if (s->border_style[side] == GAL_BORDERSTYLE_HIDDEN) { e->hidden = 1; return; }
    f32 w = s->border_width[side];
    if (s->border_style[side] == GAL_BORDERSTYLE_NONE || w <= 0) return;
    i32 r = gal_bsrank_(s->border_style[side]), cr = gal_bsrank_(e->style);
    if (w > e->w || (w == e->w && (r > cr || (r == cr && prio > e->prio)))) {
        e->w = w; e->style = s->border_style[side]; e->prio = prio; e->color = s->border_color[side];
    }
}

// Side `side` of style d takes half of edge e.
static void gal_cedgeget_(gal_cstyle *d, i32 side, gal_cedge const *e)
{
    if (e->hidden || e->w <= 0) { d->border_width[side] = 0; d->border_style[side] = GAL_BORDERSTYLE_NONE; return; }
    d->border_width[side] = e->w / 2;
    d->border_style[side] = e->style;
    d->border_color[side] = e->color;
}

static void gal_tablecollapse_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    if (x->style->border_collapse != GAL_BORDERCOLLAPSE_COLLAPSE) return;
    gal_tgrid G;
    gal_tablegrid_(L, b, &G);
    i32 nr = G.nrows, nc = G.ncols;
    if (!nr || !nc || (iz)nr * nc > 1 << 22) return;
    // edges: horizontal (nr+1) x nc, vertical nr x (nc+1)
    gal_cedge *he = NEW(L->t, (iz)(nr + 1) * nc, gal_cedge), *ve = NEW(L->t, (iz)nr * (nc + 1), gal_cedge);
    gal_cstyle const *ts = x->style;
#define HE(r, k) (&he[(iz)(r) * nc + (k)])
#define VE(r, k) (&ve[(iz)(r) * (nc + 1) + (k)])
    for (i32 k = 0; k < nc; k++) { gal_cedgeput_(HE(0, k), ts, 0, 0); gal_cedgeput_(HE(nr, k), ts, 2, 0); }
    for (i32 r = 0; r < nr; r++) { gal_cedgeput_(VE(r, 0), ts, 3, 0); gal_cedgeput_(VE(r, nc), ts, 1, 0); }
    // row groups and rows: their outer edges
    for (i32 r0 = 0; r0 < nr;) {
        i32 r1 = r0, g = L->B[G.rows[r0]].parent;
        while (r1 + 1 < nr && L->B[G.rows[r1 + 1]].parent == g) r1++;
        gal_cstyle const *gs = L->B[g].style;
        for (i32 k = 0; k < nc; k++) { gal_cedgeput_(HE(r0, k), gs, 0, 1); gal_cedgeput_(HE(r1 + 1, k), gs, 2, 1); }
        for (i32 r = r0; r <= r1; r++) { gal_cedgeput_(VE(r, 0), gs, 3, 1); gal_cedgeput_(VE(r, nc), gs, 1, 1); }
        r0 = r1 + 1;
    }
    for (i32 r = 0; r < nr; r++) {
        gal_cstyle const *rs = L->B[G.rows[r]].style;
        for (i32 k = 0; k < nc; k++) { gal_cedgeput_(HE(r, k), rs, 0, 2); gal_cedgeput_(HE(r + 1, k), rs, 2, 2); }
        gal_cedgeput_(VE(r, 0), rs, 3, 2);
        gal_cedgeput_(VE(r, nc), rs, 1, 2);
    }
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        gal_cstyle const *s = L->B[tc->box].style;
        for (i32 k = tc->col; k < tc->col + tc->cs && k < nc; k++) {
            gal_cedgeput_(HE(tc->row, k), s, 0, 3);
            gal_cedgeput_(HE(tc->row + tc->rs, k), s, 2, 3);
        }
        for (i32 r = tc->row; r < tc->row + tc->rs && r < nr; r++) {
            gal_cedgeput_(VE(r, tc->col), s, 3, 3);
            gal_cedgeput_(VE(r, tc->col + tc->cs), s, 1, 3);
        }
    }
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        gal_cstyle *s = NEW(L->t, 1, gal_cstyle);
        *s = *L->B[tc->box].style;
        // a side over several edges: the widest of them
        gal_cedge const *top = HE(tc->row, tc->col), *bot = HE(tc->row + tc->rs, tc->col);
        for (i32 k = tc->col; k < tc->col + tc->cs && k < nc; k++) {
            if (HE(tc->row, k)->w > top->w) top = HE(tc->row, k);
            if (HE(tc->row + tc->rs, k)->w > bot->w) bot = HE(tc->row + tc->rs, k);
        }
        gal_cedge const *left = VE(tc->row, tc->col), *right = VE(tc->row, tc->col + tc->cs);
        for (i32 r = tc->row; r < tc->row + tc->rs && r < nr; r++) {
            if (VE(r, tc->col)->w > left->w) left = VE(r, tc->col);
            if (VE(r, tc->col + tc->cs)->w > right->w) right = VE(r, tc->col + tc->cs);
        }
        gal_cedgeget_(s, 0, top); gal_cedgeget_(s, 2, bot);
        gal_cedgeget_(s, 3, left); gal_cedgeget_(s, 1, right);
        L->B[tc->box].style = s;
    }
    // rows and row groups draw no borders of their own in this model
    for (i32 r = 0; r < nr; r++) {
        gal_box *rb = &L->B[G.rows[r]];
        gal_cstyle *s = NEW(L->t, 1, gal_cstyle);
        *s = *rb->style;
        for (i32 k = 0; k < 4; k++) { s->border_width[k] = 0; s->border_style[k] = GAL_BORDERSTYLE_NONE; }
        rb->style = s;
    }
    for (i32 r0 = 0; r0 < nr;) {
        i32 r1 = r0, g = L->B[G.rows[r0]].parent;
        while (r1 + 1 < nr && L->B[G.rows[r1 + 1]].parent == g) r1++;
        gal_cstyle *s = NEW(L->t, 1, gal_cstyle);
        *s = *L->B[g].style;
        for (i32 k = 0; k < 4; k++) { s->border_width[k] = 0; s->border_style[k] = GAL_BORDERSTYLE_NONE; }
        L->B[g].style = s;
        r0 = r1 + 1;
    }
    // the table: half its outer edges (the first row's and column's)
    gal_cstyle *t2 = NEW(L->t, 1, gal_cstyle);
    *t2 = *ts;
    // each outer side: its widest edge (as Blink)
    gal_cedge const *et = HE(0, 0), *eb = HE(nr, 0), *el = VE(0, 0), *er = VE(0, nc);
    for (i32 k = 0; k < nc; k++) {
        if (HE(0, k)->w > et->w) et = HE(0, k);
        if (HE(nr, k)->w > eb->w) eb = HE(nr, k);
    }
    for (i32 r = 0; r < nr; r++) {
        if (VE(r, 0)->w > el->w) el = VE(r, 0);
        if (VE(r, nc)->w > er->w) er = VE(r, nc);
    }
    gal_cedgeget_(t2, 0, et);
    gal_cedgeget_(t2, 2, eb);
    gal_cedgeget_(t2, 3, el);
    gal_cedgeget_(t2, 1, er);
#undef HE
#undef VE
    t2->padding[0].px = t2->padding[1].px = t2->padding[2].px = t2->padding[3].px = 0;
    t2->padding[0].pct = t2->padding[1].pct = t2->padding[2].pct = t2->padding[3].pct = 0;
    x->style = t2;
}
