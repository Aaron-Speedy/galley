// ----------------------------------------------------------------------
// Layout: flexbox (CSS Flexible Box Layout 1, section 9)
// ----------------------------------------------------------------------

static f32 gal_contentextent_(gal_L *L, i32 b);

typedef struct {
    i32 box;
    f32 base;            // flex base size (border box, main axis)
    f32 hypo;            // hypothetical main size (base clamped)
    f32 minm, maxm;      // min and max main sizes (border box)
    f32 target;          // the resolved main size
    f32 mstart, mend;    // main-axis margins (auto: 0 until aligned)
    f32 cstart, cend;    // cross-axis margins
    u8  amstart, amend, acstart, acend;   // auto margins
    u8  frozen;
    f32 cross;           // the cross size (border box)
    f32 base_line;       // baseline offset from the item's margin-box top (cross axis = vertical)
    i32 align;           // the used align-self
    i32 order;
} gal_fitem;

// Lay a box out at a given border-box size (h < 0: auto height); the
// result is cached for BFC roots laid out again under the same sizes.
static void gal_lsized_(gal_L *L, i32 b, f32 w, f32 h, f32 cbw, f32 cbh)
{
    gal_box *x = &L->B[b];
    x->w = w;
    L->X[b].wset = 1;
    if (h >= 0) { x->h = h; L->X[b].hset = 1; }
    gal_lc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.cbw = cbw;
    c.cbh = cbh;
    gal_lbox_(L, b, &c);
}

// The item's preferred cross size (border box) for a row container when
// its height is auto: laid out at its main size.
static void gal_flexitems_order_(gal_fitem *v, i32 n)
{
    // stable insertion sort by order (few items reorder)
    for (i32 i = 1; i < n; i++) {
        gal_fitem t = v[i];
        i32 j = i;
        while (j > 0 && v[j-1].order > t.order) { v[j] = v[j-1]; j--; }
        v[j] = t;
    }
}

static i32 gal_flexalign_(gal_cstyle const *cs, gal_cstyle const *is)
{
    i32 a = is->align_self & 0x1f;
    if (a == GAL_ALIGN_AUTO) a = cs->align_items & 0x1f;
    if (a == GAL_ALIGN_NORMAL) a = GAL_ALIGN_STRETCH;
    return a;
}

static void gal_lflex_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    b32 row = s->flex_direction == GAL_FLEXDIR_ROW || s->flex_direction == GAL_FLEXDIR_ROW_REVERSE;
    b32 rev = s->flex_direction == GAL_FLEXDIR_ROW_REVERSE || s->flex_direction == GAL_FLEXDIR_COLUMN_REVERSE;
    b32 wrap = s->flex_wrap != GAL_FLEXWRAP_NOWRAP, wraprev = s->flex_wrap == GAL_FLEXWRAP_WRAP_REVERSE;
    if (row && s->direction == GAL_DIRECTION_RTL) rev = !rev;
    f32 cw = x->w - gal_pbh_(x);
    f32 hdef = L->X[b].hset ? x->h : gal_boxsize_(x, &s->height, c->cbh, 0);
    f32 ch = hdef >= 0 ? hdef - gal_pbv_(x) : -1;   // definite content height, or -1
    if (ch >= 0) {
        f32 mn = gal_boxsize_(x, &s->min_height, c->cbh, 0), mx = gal_boxsize_(x, &s->max_height, c->cbh, 0);
        f32 hh = ch + gal_pbv_(x);
        if (mx >= 0 && hh > mx) hh = mx;
        if (mn >= 0 && hh < mn) hh = mn;
        ch = hh - gal_pbv_(x);
    }
    f32 cl = x->border[3] + x->padding[3], ct = x->border[0] + x->padding[0];
    f32 mainsize = row ? cw : ch;               // -1: indefinite
    f32 crosssize = row ? ch : cw;
    f32 rowgap = s->row_gap.kind == GAL_L_NORMAL ? 0 : gal_lenpx_(&s->row_gap, ch >= 0 ? ch : 0);
    f32 colgap = s->column_gap.kind == GAL_L_NORMAL ? 0 : gal_lenpx_(&s->column_gap, cw);
    f32 maingap = row ? colgap : rowgap, crossgap = row ? rowgap : colgap;
    // items
    i32 n = 0;
    for (i32 q = x->first; q >= 0; q = L->B[q].next) if (!(L->B[q].flags & GAL_BF_ABS)) n++;
    gal_fitem *it = NEW(L->t, n + 1, gal_fitem);
    n = 0;
    for (i32 q = x->first; q >= 0; q = L->B[q].next) {
        gal_box *y = &L->B[q];
        if (y->flags & GAL_BF_ABS) {
            L->X[q].sx = cl;
            L->X[q].sy = ct;
            L->X[q].srel = b;
            continue;
        }
        it[n].box = q;
        it[n].order = y->style->order;
        n++;
    }
    gal_flexitems_order_(it, n);
    // per item: margins, base size, min and max
    for (i32 k = 0; k < n; k++) {
        gal_fitem *f = &it[k];
        gal_box *y = &L->B[f->box];
        gal_cstyle const *ys = y->style;
        gal_edges_(y, cw);
        // margins in main and cross terms (top right bottom left)
        // (main-start is the physical end when the direction is reversed)
        i32 ms = row ? 3 : 0, me = row ? 1 : 2, cs0 = row ? 0 : 3, ce = row ? 2 : 1;
        if (rev) { i32 tmp = ms; ms = me; me = tmp; }
        f->mstart = y->margin[ms]; f->mend = y->margin[me];
        f->cstart = y->margin[cs0]; f->cend = y->margin[ce];
        f->amstart = ys->margin[ms].kind == GAL_L_AUTO;
        f->amend = ys->margin[me].kind == GAL_L_AUTO;
        f->acstart = ys->margin[cs0].kind == GAL_L_AUTO;
        f->acend = ys->margin[ce].kind == GAL_L_AUTO;
        f->align = gal_flexalign_(s, ys);
        f32 pbm = row ? gal_pbh_(y) : gal_pbv_(y);
        f32 mbasis = row ? cw : ch;
        // flex basis
        gal_len const *fb = &ys->flex_basis;
        f32 base = -1;
        if (fb->kind != GAL_L_AUTO && fb->kind != GAL_L_CONTENT) base = gal_boxsize_(y, fb, mbasis, row);
        if (base < 0 && fb->kind == GAL_L_AUTO) base = row ? gal_wsize_(L, f->box, &ys->width, cw, cw) : gal_boxsize_(y, &ys->height, mbasis, 0);
        if (base < 0 && !row && fb->kind == GAL_L_AUTO && ys->aspect_ratio > 0 && !ys->aspect_auto) {
            f32 wv = gal_boxsize_(y, &ys->width, cw, 1);
            if (wv >= 0) base = wv / ys->aspect_ratio;
        }
        if (base < 0 && row && fb->kind == GAL_L_AUTO && ys->aspect_ratio > 0 && !ys->aspect_auto) {
            // a definite cross size and a ratio give the main size
            f32 hv = gal_boxsize_(y, &ys->height, ch, 0);
            if (hv >= 0) base = hv * ys->aspect_ratio;
        }
        if (base < 0) {
            // content: max-content (rows) or the laid-out height (columns)
            if (row) {
                f32 mn, mx;
                gal_intrinsic_(L, f->box, &mn, &mx);
                // the content's max-content size: the item's own min and
                // max sizes apply later, to the hypothetical size
                (void)mx;
                base = L->X[f->box].cmaxc;
                if (L->X[f->box].replaced) {
                    f32 rw, rh;
                    gal_replacedsizes_(L, f->box, cw, ch, &rw, &rh);
                    base = rw;
                }
            } else {
                f32 iw = gal_boxsize_(y, &ys->width, cw, 1);
                if (iw < 0) {
                    if (f->align == GAL_ALIGN_STRETCH && !f->acstart && !f->acend) iw = cw - f->cstart - f->cend;
                    else {
                        f32 mn, mx;
                        gal_intrinsic_(L, f->box, &mn, &mx);
                        f32 av = cw - f->cstart - f->cend;
                        iw = mx < av ? mx : av;
                        if (iw < mn) iw = mn;
                    }
                    iw = gal_clampw_(L, f->box, iw, cw);
                }
                gal_lsized_(L, f->box, iw, -1, cw, -1);
                base = L->B[f->box].h;
            }
        }
        if (base < pbm) base = pbm;
        f->base = base;
        // min and max main sizes; min auto is the content-based minimum
        gal_len const *mnl = row ? &ys->min_width : &ys->min_height;
        gal_len const *mxl = row ? &ys->max_width : &ys->max_height;
        f32 mx = row ? gal_wsize_(L, f->box, mxl, cw, cw) : gal_boxsize_(y, mxl, mbasis, 0);
        f32 mn = row ? gal_wsize_(L, f->box, mnl, cw, cw) : gal_boxsize_(y, mnl, mbasis, 0);
        if (mnl->kind == GAL_L_AUTO && !(y->flags & GAL_BF_SCROLL)) {
            f32 content;
            if (row) {
                f32 a, cc;
                gal_intrinsic_(L, f->box, &a, &cc);
                content = L->X[f->box].cminc;
                if (L->X[f->box].replaced) {
                    f32 rw, rh;
                    gal_replacedsizes_(L, f->box, cw, ch, &rw, &rh);
                    content = rw;
                    // an <svg> has no content-based minimum in Chromium
                    if (L->d->nodes[y->node].ns == GAL_NS_SVG) content = 0;
                }
            } else {
                content = f->base;
                {
                    // the content height at its width
                    f32 iw = gal_boxsize_(y, &ys->width, cw, 1);
                    if (iw < 0) iw = cw - f->cstart - f->cend;
                    gal_lsized_(L, f->box, iw, -1, cw, -1);
                    // the content's own extent, not its height property
                    content = gal_contentextent_(L, f->box);
                }
            }
            f32 spec = row ? gal_wsize_(L, f->box, &ys->width, cw, cw) : gal_boxsize_(y, &ys->height, mbasis, 0);
            if (spec >= 0 && spec < content) content = spec;
            if (mx >= 0 && content > mx) content = mx;
            mn = content;
        }
        if (mn < pbm) mn = pbm;
        f->minm = mn;
        f->maxm = mx >= 0 ? mx : GAL_INF;
        f32 h = base;
        if (h > f->maxm) h = f->maxm;
        if (h < f->minm) h = f->minm;
        f->hypo = h;
    }
    // lines
    i32 *lstart = NEW(L->t, n + 2, i32), nl = 0;
    f32 avail = mainsize >= 0 ? mainsize : GAL_INF;
    if (!row && mainsize < 0) {
        // a column with an indefinite height: its max-height bounds lines
        f32 mx = gal_boxsize_(x, &s->max_height, c->cbh, 0);
        if (mx >= 0 && wrap) avail = mx - gal_pbv_(x);
    }
    {
        i32 k = 0;
        while (k < n) {
            lstart[nl++] = k;
            f32 used = 0;
            i32 cnt = 0;
            while (k < n) {
                f32 outer = it[k].hypo + it[k].mstart + it[k].mend;
                if (wrap && cnt && used + maingap + outer > avail + 0.01f) break;
                used += (cnt ? maingap : 0) + outer;
                cnt++;
                k++;
            }
        }
        lstart[nl] = n;
        if (!n) { lstart[0] = 0; nl = 0; }
    }
    // a column with an indefinite height: its main size is its content's
    // (the longest line of hypothetical sizes) clamped by min-height and
    // max-height, and the items flex into that (9.2 step 4 with 9.3)
    f32 colspace = -1;
    if (!row && mainsize < 0) {
        f32 longest = 0;
        for (i32 l = 0; l < nl; l++) {
            f32 u = maingap * (f32)(lstart[l + 1] - lstart[l] - 1);
            for (i32 k = lstart[l]; k < lstart[l + 1]; k++) u += it[k].hypo + it[k].mstart + it[k].mend;
            if (u > longest) longest = u;
        }
        colspace = gal_clamph_(x, longest + gal_pbv_(x), c->cbh) - gal_pbv_(x);
    }
    // resolve flexible lengths, per line (9.7)
    f32 usedmain = 0;
    for (i32 l = 0; l < nl; l++) {
        i32 a = lstart[l], e = lstart[l + 1];
        f32 sumhypo = 0;
        for (i32 k = a; k < e; k++) sumhypo += it[k].hypo + it[k].mstart + it[k].mend;
        sumhypo += maingap * (f32)(e - a - 1);
        f32 space = mainsize >= 0 ? mainsize : colspace;
        b32 grow;
        if (space < 0) {
            // indefinite: items take their hypothetical sizes
            for (i32 k = a; k < e; k++) it[k].target = it[k].hypo;
        } else {
            grow = sumhypo < space;
            for (i32 k = a; k < e; k++) {
                gal_fitem *f = &it[k];
                gal_cstyle const *ys = L->B[f->box].style;
                f32 fac = grow ? ys->flex_grow : ys->flex_shrink;
                f->frozen = fac == 0 || (grow && f->base > f->hypo) || (!grow && f->base < f->hypo);
                f->target = f->frozen ? f->hypo : f->base;
            }
            f32 gaps = maingap * (f32)(e - a - 1);
            f32 initfree = space - gaps;
            for (i32 k = a; k < e; k++) {
                gal_fitem *f = &it[k];
                initfree -= f->mstart + f->mend + (f->frozen ? f->target : f->base);
            }
            for (i32 guard = 0; guard < e - a + 2; guard++) {
                b32 any = 0;
                for (i32 k = a; k < e; k++) any |= !it[k].frozen;
                if (!any) break;
                f32 freesp = space - gaps, sumfac = 0, sumscaled = 0;
                for (i32 k = a; k < e; k++) {
                    gal_fitem *f = &it[k];
                    gal_cstyle const *ys = L->B[f->box].style;
                    freesp -= f->mstart + f->mend + (f->frozen ? f->target : f->base);
                    if (f->frozen) continue;
                    sumfac += grow ? ys->flex_grow : ys->flex_shrink;
                    sumscaled += ys->flex_shrink * f->base;
                }
                if (sumfac < 1) {
                    f32 lim = initfree * sumfac;
                    if ((lim < 0 ? -lim : lim) < (freesp < 0 ? -freesp : freesp)) freesp = lim;
                }
                f32 totalviol = 0;
                for (i32 k = a; k < e; k++) {
                    gal_fitem *f = &it[k];
                    if (f->frozen) continue;
                    gal_cstyle const *ys = L->B[f->box].style;
                    f32 t = f->base;
                    if (freesp != 0) {
                        if (grow && sumfac > 0) t = f->base + freesp * ys->flex_grow / sumfac;
                        else if (!grow && sumscaled > 0) t = f->base + freesp * (ys->flex_shrink * f->base) / sumscaled;
                    }
                    f32 cl2 = t;
                    if (cl2 > f->maxm) cl2 = f->maxm;
                    if (cl2 < f->minm) cl2 = f->minm;
                    f->target = cl2;
                    totalviol += cl2 - t;
                }
                // freeze: all if no violation; min violations if positive; max if negative
                for (i32 k = a; k < e; k++) {
                    gal_fitem *f = &it[k];
                    if (f->frozen) continue;
                    gal_cstyle const *ys = L->B[f->box].style;
                    f32 t = f->base;
                    if (grow && sumfac > 0) t = f->base + freesp * ys->flex_grow / sumfac;
                    else if (!grow && sumscaled > 0) t = f->base + freesp * (ys->flex_shrink * f->base) / sumscaled;
                    b32 minv = f->target > t + 0.001f, maxv = f->target < t - 0.001f;
                    if (totalviol > 0.001f ? minv : totalviol < -0.001f ? maxv : 1) f->frozen = 1;
                }
            }
        }
        f32 lm = maingap * (f32)(e - a - 1);
        for (i32 k = a; k < e; k++) lm += it[k].target + it[k].mstart + it[k].mend;
        if (lm > usedmain) usedmain = lm;
    }
    // cross sizes: lay each item out at its main size
    for (i32 k = 0; k < n; k++) {
        gal_fitem *f = &it[k];
        gal_box *y = &L->B[f->box];
        gal_cstyle const *ys = y->style;
        if (row) {
            f32 hs = gal_boxsize_(y, &ys->height, ch, 0);
            if (hs < 0 && ys->aspect_ratio > 0 && !ys->aspect_auto) hs = f->target / ys->aspect_ratio;
            if (L->X[f->box].replaced) {
                f32 rw, rh;
                gal_replacedsizes_(L, f->box, cw, ch, &rw, &rh);
                if (hs < 0 && L->X[f->box].ir > 0) hs = (f->target - gal_pbh_(y)) / L->X[f->box].ir + gal_pbv_(y);
                if (hs < 0) hs = rh;
            }
            gal_lsized_(L, f->box, f->target, hs >= 0 ? gal_clamph_(y, hs, ch) : -1, cw, ch);
            f->cross = L->B[f->box].h;
            f->base_line = L->B[f->box].baseline >= 0 ? f->cstart + L->B[f->box].baseline : f->cstart + f->cross + f->cend;
        } else {
            f32 iw = gal_wsize_(L, f->box, &ys->width, cw, cw);
            if (iw < 0) {
                // stretched items in a single line take the container's
                // width; in several lines they fit their content first and
                // stretch to their line below
                if (f->align == GAL_ALIGN_STRETCH && !f->acstart && !f->acend && !wrap) iw = cw - f->cstart - f->cend;
                else {
                    f32 mn, mx;
                    gal_intrinsic_(L, f->box, &mn, &mx);
                    f32 av = cw - f->cstart - f->cend;
                    iw = mx < av ? mx : av;
                    if (iw < mn) iw = mn;
                }
            }
            iw = gal_clampw_(L, f->box, iw, cw);
            f->cross = iw;
            gal_lsized_(L, f->box, iw, f->target, cw, ch);
        }
    }
    // line cross sizes
    f32 *lcross = NEW(L->t, nl + 1, f32), *lbase = NEW(L->t, nl + 1, f32);
    f32 sumcross = 0;
    for (i32 l = 0; l < nl; l++) {
        f32 m = 0, maxa = 0, maxd = 0;
        for (i32 k = lstart[l]; k < lstart[l + 1]; k++) {
            gal_fitem *f = &it[k];
            f32 outer = f->cross + f->cstart + f->cend;
            if (row && f->align == GAL_ALIGN_BASELINE && !f->acstart && !f->acend) {
                if (f->base_line > maxa) maxa = f->base_line;
                if (outer - f->base_line > maxd) maxd = outer - f->base_line;
            } else if (outer > m) m = outer;
        }
        if (maxa + maxd > m) m = maxa + maxd;
        lcross[l] = m;
        lbase[l] = maxa;
        sumcross += m + (l ? crossgap : 0);
    }
    if (!wrap && nl == 1 && crosssize >= 0) { sumcross = crosssize; lcross[0] = crosssize; }
    // the container's cross size (row: its height when auto)
    f32 csz = crosssize;
    if (csz < 0) {
        csz = sumcross;
        if (row) {
            f32 hh = gal_clamph_(x, csz + gal_pbv_(x), c->cbh) - gal_pbv_(x);
            if (hh != csz && !wrap && nl == 1) lcross[0] = hh;
            csz = hh;
        }
    }
    // the main size of a column container with auto height
    f32 msz = mainsize;
    if (msz < 0) {
        msz = usedmain;
        if (!row) msz = gal_clamph_(x, msz + gal_pbv_(x), c->cbh) - gal_pbv_(x);
    }
    // align-content: distribute the lines
    f32 *lpos = NEW(L->t, nl + 1, f32);
    {
        f32 freec = csz - sumcross, pos = 0, between = crossgap;
        i32 ac = s->align_content & 0x1f;
        if (ac == GAL_ALIGN_NORMAL) ac = GAL_ALIGN_STRETCH;
        if (!wrap) ac = GAL_ALIGN_FLEX_START, freec = csz - sumcross;
        // lines are laid out from cross-start, mirrored below for
        // wrap-reverse; start and end are physical, so swap them first
        if (wraprev && ac == GAL_ALIGN_START) ac = GAL_ALIGN_FLEX_END;
        else if (wraprev && ac == GAL_ALIGN_END) ac = GAL_ALIGN_FLEX_START;
        if (ac == GAL_ALIGN_STRETCH && freec > 0 && nl) {
            for (i32 l = 0; l < nl; l++) lcross[l] += freec / (f32)nl;
            freec = 0;
        }
        if (freec < 0 && (s->align_content & GAL_ALIGN_SAFE)) freec = 0;
        switch (ac) {
        case GAL_ALIGN_FLEX_END: case GAL_ALIGN_END: pos = freec; break;
        case GAL_ALIGN_CENTER: pos = freec / 2; break;
        case GAL_ALIGN_SPACE_BETWEEN: if (nl > 1 && freec > 0) between += freec / (f32)(nl - 1); break;
        case GAL_ALIGN_SPACE_AROUND: if (freec > 0) { between += freec / (f32)nl; pos = freec / (f32)nl / 2; } else pos = freec / 2; break;
        case GAL_ALIGN_SPACE_EVENLY: if (freec > 0) { between += freec / (f32)(nl + 1); pos = freec / (f32)(nl + 1); } else pos = freec / 2; break;
        }
        for (i32 l = 0; l < nl; l++) {
            lpos[l] = pos;
            pos += lcross[l] + between;
        }
        if (wraprev) for (i32 l = 0; l < nl; l++) lpos[l] = csz - lpos[l] - lcross[l];
    }
    // place items: main axis (auto margins, justify-content), cross axis
    for (i32 l = 0; l < nl; l++) {
        i32 a = lstart[l], e = lstart[l + 1];
        f32 used = maingap * (f32)(e - a - 1);
        i32 nauto = 0;
        for (i32 k = a; k < e; k++) {
            used += it[k].target + it[k].mstart + it[k].mend;
            nauto += it[k].amstart + it[k].amend;
        }
        f32 freem = msz - used;
        f32 pos = 0, between = maingap;
        if (nauto && freem > 0) {
            f32 each = freem / (f32)nauto;
            for (i32 k = a; k < e; k++) {
                if (it[k].amstart) it[k].mstart += each;
                if (it[k].amend) it[k].mend += each;
            }
            freem = 0;
        }
        i32 jc = s->justify_content & 0x1f;
        if (freem < 0 && (s->justify_content & GAL_ALIGN_SAFE)) freem = 0;
        i32 cnt = e - a;
        switch (jc) {
        case GAL_ALIGN_FLEX_END: pos = freem; break;
        case GAL_ALIGN_END: pos = rev ? 0 : freem; break;
        case GAL_ALIGN_START: pos = rev ? freem : 0; break;
        case GAL_ALIGN_LEFT: pos = (row && rev) ? freem : 0; break;
        case GAL_ALIGN_RIGHT: pos = (row && !rev) ? freem : 0; break;
        case GAL_ALIGN_CENTER: pos = freem / 2; break;
        case GAL_ALIGN_SPACE_BETWEEN: if (cnt > 1 && freem > 0) between += freem / (f32)(cnt - 1); break;
        case GAL_ALIGN_SPACE_AROUND: if (freem > 0) { between += freem / (f32)cnt; pos = freem / (f32)cnt / 2; } else pos = freem / 2; break;
        case GAL_ALIGN_SPACE_EVENLY: if (freem > 0) { between += freem / (f32)(cnt + 1); pos = freem / (f32)(cnt + 1); } else pos = freem / 2; break;
        }
        for (i32 k = a; k < e; k++) {
            gal_fitem *f = &it[k];
            gal_box *y = &L->B[f->box];
            gal_cstyle const *ys = y->style;
            f32 mstartpos = pos + f->mstart;
            pos += f->mstart + f->target + f->mend + between;
            // cross axis
            f32 lc = lcross[l];
            f32 cpos;
            f32 cs = f->cross;
            b32 cautosize = row ? (ys->height.kind == GAL_L_AUTO) : (ys->width.kind == GAL_L_AUTO);
            if (f->align == GAL_ALIGN_STRETCH && cautosize && !f->acstart && !f->acend) {
                f32 nc = lc - f->cstart - f->cend;
                if (row) nc = gal_clamph_(y, nc, ch);
                else nc = gal_clampw_(L, f->box, nc, cw);
                if (nc != cs) {
                    if (row) gal_lsized_(L, f->box, f->target, nc, cw, ch);
                    else gal_lsized_(L, f->box, nc, f->target, cw, ch);
                    cs = nc;
                }
            }
            f32 freec = lc - cs - f->cstart - f->cend;
            if (f->acstart || f->acend) {
                if (freec > 0) {
                    if (f->acstart && f->acend) cpos = freec / 2;
                    else if (f->acstart) cpos = freec;
                    else cpos = 0;
                } else cpos = 0;
            } else {
                i32 al = f->align;
                if (wraprev) {
                    // flex-start (and stretch falling back to it) is the
                    // line's physical end under wrap-reverse
                    if (al == GAL_ALIGN_FLEX_START || al == GAL_ALIGN_STRETCH || al == GAL_ALIGN_NORMAL) al = GAL_ALIGN_FLEX_END;
                    else if (al == GAL_ALIGN_FLEX_END) al = GAL_ALIGN_FLEX_START;
                }
                switch (al) {
                case GAL_ALIGN_FLEX_END: case GAL_ALIGN_END: case GAL_ALIGN_SELF_END: cpos = freec; break;
                case GAL_ALIGN_CENTER: cpos = freec / 2; break;
                case GAL_ALIGN_BASELINE: cpos = row ? lbase[l] - f->base_line : 0; break;
                default: cpos = 0; break;
                }
                if (freec < 0 && (ys->align_self & GAL_ALIGN_SAFE)) cpos = 0;
            }
            f32 crossat = lpos[l] + cpos + f->cstart;
            f32 mainat = rev ? msz - mstartpos - f->target : mstartpos;
            if (row) { y->x = cl + mainat; y->y = ct + crossat; }
            else { y->y = ct + mainat; y->x = cl + crossat; }
            if (x->baseline < 0 && l == 0 && y->baseline >= 0) x->baseline = y->y + y->baseline;
        }
    }
    if (x->baseline < 0 && n) {
        gal_box *y = &L->B[it[0].box];
        if (y->baseline >= 0) x->baseline = y->y + y->baseline;
    }
    L->X[b].lastbase = x->baseline;
    *contenth = row ? csz : msz;
}
