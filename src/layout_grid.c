// ----------------------------------------------------------------------
// Layout: grid (CSS Grid Layout 1: placement and track sizing)
// ----------------------------------------------------------------------

typedef struct {
    i32 box;
    i32 r0, r1, c0, c1;   // grid area, 0-based track indices [r0, r1) x [c0, c1)
    f32 mt, mr, mb, ml;   // margins
    u8 amt, amr, amb, aml;
} gal_gitem;

typedef struct {
    gal_len min, max;
    f32 base, limit;      // base size and growth limit (limit < 0: infinite)
    u8 flex;              // max is fr
    f32 fr;
    u8 autostretch;       // max is auto (stretched by normal alignment)
    u8 pad0;              // collapsed (auto-fit): gaps around it collapse too
} gal_gtrack;

// A line name's numbers in one axis: the explicit lines with that name
// (1-based), from the track list's names and the areas' -start/-end.
static i32 gal_gridnamed_(gal_tracks const *T, gal_area const *A, i32 na, b32 rows,
                          gal_str nm, i32 nth, i32 nlines, b32 *found)
{
    // collect matching lines in order
    i32 lines[256], n = 0;
    for (i32 l = 0; l < nlines && n < 256; l++) {
        b32 m = 0;
        if (T->maxnames && l <= T->n && (T->rep < 0 || !T->autorep)) {
            for (i32 k = 0; k < T->nnames[l] && !m; k++) m = gal_streq_(T->names[l * T->maxnames + k], nm);
        }
        for (i32 q = 0; q < na && !m; q++) {
            gal_str an = A[q].name;
            // name-start / name-end
            if (nm.len == an.len + 6 && gal_streq_((gal_str){nm.data, an.len}, an) && gal_streq_((gal_str){nm.data + an.len, 6}, S("-start")))
                m = (rows ? A[q].row0 : A[q].col0) == l + 1;
            if (nm.len == an.len + 4 && gal_streq_((gal_str){nm.data, an.len}, an) && gal_streq_((gal_str){nm.data + an.len, 4}, S("-end")))
                m = m || (rows ? A[q].row1 : A[q].col1) == l + 1;
        }
        if (m) lines[n++] = l + 1;
    }
    *found = n > 0;
    if (!n) return 0;
    if (nth > 0) return nth <= n ? lines[nth - 1] : lines[n - 1] + (nth - n);   // past the last: implicit lines
    if (nth < 0) return -nth <= n ? lines[n + nth] : lines[0] - (-nth - n);
    return lines[0];
}

// Resolve one axis of an item's placement to [s, e) in 1-based lines
// (e > s), or auto (*autopos set, *span the span). nlines: explicit lines.
static void gal_gridresolve_(gal_doc *d, gal_tracks const *T, gal_area const *A, i32 na, b32 rows,
                             gal_gridline const *gs, gal_gridline const *ge, i32 nlines,
                             i32 *s, i32 *e, b32 *autopos, i32 *span)
{
    (void)d;
    *autopos = 0;
    *span = 1;
    i32 a = 0, b = 0;
    b32 ha = 0, hb = 0;
    i32 sa = 0, sb = 0;   // spans
    // a lone name: an area's lines (name-start / name-end)
    for (i32 side = 0; side < 2; side++) {
        gal_gridline const *g = side ? ge : gs;
        if (g->kind == GAL_GRIDLINE_LINE) {
            i32 v;
            if (g->name.len) {
                b32 f;
                gal_str nm = g->name;
                i32 nth = g->n ? g->n : 1;
                v = gal_gridnamed_(T, A, na, rows, nm, nth, nlines, &f);
                if (!f && !g->n) {
                    // an area's own name: its start or end line
                    for (i32 q = 0; q < na && !f; q++) {
                        if (gal_streq_(A[q].name, nm)) { v = rows ? (side ? A[q].row1 : A[q].row0) : (side ? A[q].col1 : A[q].col0); f = 1; }
                    }
                    // or lines named name-start / name-end
                    if (!f && nm.len < 240) {
                        char buf[256];
                        gal_cpy_(buf, nm.data, nm.len);
                        gal_str suf = side ? S("-end") : S("-start");
                        gal_cpy_(buf + nm.len, suf.data, suf.len);
                        gal_str full = {buf, nm.len + suf.len};
                        v = gal_gridnamed_(T, A, na, rows, full, 1, nlines, &f);
                    }
                }
                if (!f) v = nlines + nth;   // an unknown name: an implicit line past the end
            } else {
                v = g->n > 0 ? g->n : nlines + 1 + g->n;
            }
            if (side) { b = v; hb = 1; } else { a = v; ha = 1; }
        } else if (g->kind == GAL_GRIDLINE_SPAN) {
            if (side) sb = g->n > 0 ? g->n : 1; else sa = g->n > 0 ? g->n : 1;
        }
    }
    if (ha && hb) {
        if (a == b) b = a + 1;
        if (b < a) { i32 t = a; a = b; b = t; }
        *s = a; *e = b;
        return;
    }
    if (ha) { *s = a; *e = a + (sb ? sb : 1); return; }
    if (hb) { *e = b; *s = b - (sa ? sa : 1); return; }
    *autopos = 1;
    *span = sa ? sa : sb ? sb : 1;
    if (*span > GAL_MAX_TRACKS) *span = GAL_MAX_TRACKS;
}

// The number of auto-repeated tracks for an available size.
static i32 gal_autorepeat_(gal_tracks const *T, f32 avail, f32 gap, f32 minsize)
{
    if (T->rep < 0 || !T->autorep) return 1;
    f32 fixed = 0, rep = 0;
    for (i32 q = 0; q < T->n; q++) {
        gal_track const *t = &T->t[q];
        f32 v = 0;
        gal_len const *l = t->max.kind == GAL_L_LEN ? &t->max : &t->min;
        if (l->kind == GAL_L_LEN) v = gal_lenpx_(l, avail);
        if (t->min.kind == GAL_L_LEN && t->max.kind == GAL_L_LEN) {
            f32 mn = gal_lenpx_(&t->min, avail), mx = gal_lenpx_(&t->max, avail);
            v = mx > mn ? mx : mn;
        }
        if (q >= T->rep && q < T->rep + T->nrep) rep += v + gap;
        else fixed += v + gap;
    }
    if (rep <= 0) return 1;
    i32 n;
    if (avail >= 0) n = (i32)((avail - fixed + gap) / rep + 0.0001f);
    else if (minsize > 0) {
        // the fewest repetitions that fill the minimum size
        f32 need = (minsize - fixed + gap) / rep;
        n = (i32)need;
        if ((f32)n < need - 0.0001f) n++;
    } else return 1;
    if (n < 1) n = 1;
    if (n > GAL_MAX_TRACKS / (T->nrep ? T->nrep : 1)) n = GAL_MAX_TRACKS / (T->nrep ? T->nrep : 1);
    return n;
}

// Expand a track list (with its auto repeat count) into tracks.
static i32 gal_gridexpand_(gal_tracks const *T, i32 reps, gal_track *out, i32 max)
{
    i32 n = 0;
    for (i32 q = 0; q < T->n && n < max; q++) {
        if (q == T->rep && T->autorep) {
            for (i32 r = 0; r < reps; r++)
                for (i32 k = 0; k < T->nrep && n < max; k++) out[n++] = T->t[T->rep + k];
            q += T->nrep - 1;
            continue;
        }
        out[n++] = T->t[q];
    }
    return n;
}

// An item's contribution in an axis: its min-content or max-content size
// (border box) plus margins. For rows, the item is laid out at its area
// width.
static f32 gal_gcontrib_(gal_L *L, gal_gitem const *g, b32 rows, b32 maxc, f32 areaw, f32 cbw)
{
    gal_box *y = &L->B[g->box];
    if (!rows) {
        f32 mn, mx;
        gal_intrinsic_(L, g->box, &mn, &mx);
        if (L->X[g->box].replaced) {
            f32 rw, rh;
            gal_replacedsizes_(L, g->box, cbw, -1, &rw, &rh);
            mn = mx = rw;
            // compressible (css-sizing-3 5.2.2): a percentage width or
            // max-width makes the min-content contribution zero
            gal_cstyle const *ys = y->style;
            if ((ys->width.kind == GAL_L_LEN && ys->width.haspct) || (ys->max_width.kind == GAL_L_LEN && ys->max_width.haspct)) mn = 0;
        }
        return (maxc ? mx : mn) + g->ml + g->mr;
    }
    f32 w = gal_boxsize_(y, &y->style->width, areaw, 1);
    if (w < 0) w = areaw - g->ml - g->mr;
    if (w < 0) w = 0;
    w = gal_clampw_(L, g->box, w, areaw);
    gal_lsized_(L, g->box, w, -1, areaw, -1);
    return L->B[g->box].h + g->mt + g->mb;
}

// Size the tracks of one axis (12.3 - 12.7). avail: the definite content
// size, or -1. For the column axis under an intrinsic constraint,
// mode 1 sizes for min-content, 2 for max-content.
// The gutters between the tracks of an axis: a collapsed (auto-fit)
// track has none of its own.
static f32 gal_gridgutters_(gal_gtrack const *tr, i32 nt, f32 gap)
{
    i32 live = 0;
    for (i32 k = 0; k < nt; k++) live += !tr[k].pad0;
    return gap * (f32)(live > 0 ? live - 1 : 0);
}

static void gal_gridtracks_(gal_L *L, gal_gtrack *tr, i32 nt, gal_gitem *it, i32 ni, b32 rows,
                            f32 avail, f32 gap, f32 *colsize, f32 cbw, i32 mode, i32 align)
{
    for (i32 k = 0; k < nt; k++) {
        gal_gtrack *t = &tr[k];
        f32 pbasis = avail;   // percentages need a definite size
        t->flex = t->max.kind == GAL_L_FR;
        t->fr = t->flex ? t->max.px : 0;
        t->autostretch = t->max.kind == GAL_L_AUTO;
        // the min sizing function
        if (t->min.kind == GAL_L_LEN && (avail >= 0 || !t->min.haspct)) t->base = gal_lenpx_(&t->min, pbasis);
        else if (t->min.kind == GAL_L_CALC && avail >= 0) t->base = gal_len_resolve(&t->min, pbasis, 0);
        else t->base = 0;
        // the max sizing function
        if (t->max.kind == GAL_L_LEN && (avail >= 0 || !t->max.haspct)) t->limit = gal_lenpx_(&t->max, pbasis);
        else if (t->max.kind == GAL_L_CALC && avail >= 0) t->limit = gal_len_resolve(&t->max, pbasis, 0);
        else t->limit = -1;
        if (t->limit >= 0 && t->limit < t->base) t->limit = t->base;
        if (t->min.kind == GAL_L_LEN && t->min.haspct && avail < 0) t->min.kind = GAL_L_AUTO;
        if (t->max.kind == GAL_L_LEN && t->max.haspct && avail < 0) { t->max.kind = GAL_L_AUTO; t->autostretch = 1; }
        if (t->flex) t->min.kind = t->min.kind == GAL_L_LEN ? t->min.kind : GAL_L_AUTO;
    }
    // intrinsic sizes: items spanning one track first, then by span size
    i32 maxspan = 1;
    for (i32 q = 0; q < ni; q++) {
        i32 sp = rows ? it[q].r1 - it[q].r0 : it[q].c1 - it[q].c0;
        if (sp > maxspan) maxspan = sp;
    }
    f32 *b0 = NEW(L->t, nt + 1, f32), *l0 = NEW(L->t, nt + 1, f32);
    for (i32 span = 1; span <= maxspan && span <= GAL_MAX_TRACKS; span++) {
        // items of one span size see the sizes from before the group, and
        // each track takes the largest increase planned for it
        b32 anyspan = 0;
        for (i32 q = 0; q < ni && !anyspan; q++) anyspan = (rows ? it[q].r1 - it[q].r0 : it[q].c1 - it[q].c0) == span;
        if (!anyspan) continue;
        for (i32 k = 0; k < nt; k++) { b0[k] = tr[k].base; l0[k] = tr[k].limit; }
        f32 *pb = NEW(L->t, nt + 1, f32), *pl = NEW(L->t, nt + 1, f32);
        for (i32 k = 0; k < nt; k++) { pb[k] = b0[k]; pl[k] = l0[k]; }
        for (i32 q = 0; q < ni; q++) {
            gal_gitem *g = &it[q];
            i32 a = rows ? g->r0 : g->c0, e = rows ? g->r1 : g->c1;
            if (e - a != span) continue;
            b32 hasflex = 0, intr = 0;
            for (i32 k = a; k < e; k++) {
                gal_gtrack *t = &tr[k];
                hasflex |= t->flex;
                intr |= t->min.kind != GAL_L_LEN || t->max.kind != GAL_L_LEN;
            }
            if (!intr || (hasflex && span > 1)) continue;
            f32 mnc = gal_gcontrib_(L, g, rows, mode == 2, rows ? colsize[g->c1] : 0, cbw);
            f32 mxc = gal_gcontrib_(L, g, rows, mode != 1, rows ? colsize[g->c1] : 0, cbw);
            if (rows) mnc = mxc;   // heights: one contribution
            f32 sgaps = gap * (f32)(span - 1);
            // the minimum contribution for auto minimums is the min-content
            // contribution (content-based minimum)
            f32 needmin = mnc - sgaps, needmax = mxc - sgaps;
            {
                // an automatic minimum is clamped by fixed maximums (6.6):
                // minmax(auto, 50px) does not grow past 50px for content
                b32 anyauto = 0, allfixed = 1;
                f32 cap = 0;
                for (i32 k = a; k < e; k++) {
                    anyauto |= tr[k].min.kind == GAL_L_AUTO;
                    if (tr[k].max.kind != GAL_L_LEN || tr[k].flex || tr[k].limit < 0) allfixed = 0;
                    else cap += tr[k].limit;
                }
                if (anyauto && allfixed && needmin > cap) needmin = cap;
            }
            // distribute to intrinsic minimums
            f32 have = 0;
            i32 nint = 0;
            for (i32 k = a; k < e; k++) {
                have += tr[k].base;
                if (tr[k].min.kind != GAL_L_LEN) nint++;
            }
            for (i32 k = a; k < e; k++) { tr[k].base = b0[k]; tr[k].limit = l0[k]; }
            have = 0;
            for (i32 k = a; k < e; k++) have += tr[k].base;
            if (needmin > have && nint) {
                f32 each = (needmin - have) / (f32)nint;
                for (i32 k = a; k < e; k++) if (tr[k].min.kind != GAL_L_LEN) tr[k].base += each;
            }
            // growth limits of intrinsic maximums
            f32 lim = 0;
            i32 nimax = 0;
            for (i32 k = a; k < e; k++) {
                gal_gtrack *t = &tr[k];
                if (t->max.kind == GAL_L_LEN || t->flex) lim += t->limit >= 0 ? t->limit : t->base;
                else { nimax++; lim += t->limit >= 0 ? t->limit : 0; }
            }
            if (nimax && needmax > lim) {
                f32 each = (needmax - lim) / (f32)nimax;
                for (i32 k = a; k < e; k++) {
                    gal_gtrack *t = &tr[k];
                    if (t->max.kind == GAL_L_LEN || t->flex) continue;
                    f32 cur = t->limit >= 0 ? t->limit : 0;
                    f32 v = (t->max.kind == GAL_L_MIN_CONTENT ? (needmin > lim ? cur + (needmin - lim) / (f32)nimax : cur) : cur + each);
                    if (t->max.kind == GAL_L_FIT_CONTENT && t->max.hasarg) {
                        f32 cap = gal_len_resolve(&t->max, avail > 0 ? avail : 0, 0);
                        if (v > cap) v = cap;
                    }
                    t->limit = v;
                }
            }
            for (i32 k = a; k < e; k++) {
                if (tr[k].base > pb[k]) pb[k] = tr[k].base;
                if (tr[k].limit > pl[k]) pl[k] = tr[k].limit;
            }
        }
        for (i32 k = 0; k < nt; k++) { tr[k].base = pb[k]; tr[k].limit = pl[k]; }
    }
    for (i32 k = 0; k < nt; k++) {
        gal_gtrack *t = &tr[k];
        if (t->limit < 0) t->limit = t->base;
        if (t->limit < t->base) t->limit = t->base;
        if (t->max.kind == GAL_L_FIT_CONTENT && t->max.hasarg && t->base > t->limit) t->base = t->limit;
    }
    // maximize: grow bases to limits while there is room
    f32 used = gal_gridgutters_(tr, nt, gap);
    for (i32 k = 0; k < nt; k++) used += tr[k].base;
    if (mode == 2 || avail < 0) {
        if (mode == 2) for (i32 k = 0; k < nt; k++) if (!tr[k].flex) tr[k].base = tr[k].limit;
    } else {
        f32 freesp = avail - used;
        for (i32 guard = 0; guard < 8 && freesp > 0.001f; guard++) {
            i32 cnt = 0;
            for (i32 k = 0; k < nt; k++) if (!tr[k].flex && tr[k].base < tr[k].limit) cnt++;
            if (!cnt) break;
            f32 each = freesp / (f32)cnt;
            for (i32 k = 0; k < nt; k++) {
                gal_gtrack *t = &tr[k];
                if (t->flex || t->base >= t->limit) continue;
                f32 g = t->limit - t->base < each ? t->limit - t->base : each;
                t->base += g;
                freesp -= g;
            }
        }
    }
    // flexible tracks
    b32 anyflex = 0;
    for (i32 k = 0; k < nt; k++) if (tr[k].flex) anyflex = 1;
    if (anyflex) {
        f32 frsize = 0;
        if (avail >= 0 && mode == 0) {
            // find the fr size: leftover over the flex factors, treating
            // tracks whose base exceeds their share as inflexible
            u8 *inflex = NEW(L->t, nt + 1, u8);
            for (i32 k = 0; k < nt; k++) inflex[k] = !tr[k].flex;
            for (i32 guard = 0; guard < nt + 2; guard++) {
                f32 left = avail - gal_gridgutters_(tr, nt, gap), fsum = 0;
                for (i32 k = 0; k < nt; k++) {
                    if (inflex[k]) left -= tr[k].base;
                    else fsum += tr[k].fr;
                }
                if (fsum < 1) fsum = fsum > 0 ? 1 : 1;
                frsize = left / fsum;
                b32 again = 0;
                for (i32 k = 0; k < nt; k++) {
                    if (inflex[k]) continue;
                    if (frsize * tr[k].fr < tr[k].base) { inflex[k] = 1; again = 1; }
                }
                if (!again) break;
            }
            if (frsize < 0) frsize = 0;
        } else if (mode == 1) {
            // under a min-content constraint the flex fraction is zero:
            // fr tracks keep their base sizes (12.7)
            frsize = 0;
        } else {
            // indefinite: the largest of each flex track's base per factor,
            // and of items' max-content contributions over their factors
            for (i32 k = 0; k < nt; k++) {
                if (!tr[k].flex) continue;
                f32 v = tr[k].fr > 1 ? tr[k].base / tr[k].fr : tr[k].base;
                if (v > frsize) frsize = v;
            }
            for (i32 q = 0; q < ni; q++) {
                gal_gitem *g = &it[q];
                i32 a = rows ? g->r0 : g->c0, e = rows ? g->r1 : g->c1;
                f32 fsum = 0, fixed = gap * (f32)(e - a - 1);
                for (i32 k = a; k < e; k++) { if (tr[k].flex) fsum += tr[k].fr; else fixed += tr[k].base; }
                if (fsum <= 0) continue;
                f32 c = gal_gcontrib_(L, g, rows, mode != 1, rows ? colsize[g->c1] : 0, cbw);
                f32 v = (c - fixed) / (fsum > 1 ? fsum : 1);
                if (v > frsize) frsize = v;
            }
        }
        for (i32 k = 0; k < nt; k++) {
            if (!tr[k].flex) continue;
            f32 v = frsize * tr[k].fr;
            if (v > tr[k].base) tr[k].base = v;
        }
    }
    // stretch auto tracks (normal and stretch content alignment)
    if (avail >= 0 && mode == 0 && (align == GAL_ALIGN_NORMAL || align == GAL_ALIGN_STRETCH)) {
        f32 u = gal_gridgutters_(tr, nt, gap);
        i32 cnt = 0;
        for (i32 k = 0; k < nt; k++) { u += tr[k].base; cnt += tr[k].autostretch && !tr[k].flex; }
        if (cnt && avail > u && !anyflex) {
            f32 each = (avail - u) / (f32)cnt;
            for (i32 k = 0; k < nt; k++) if (tr[k].autostretch && !tr[k].flex) tr[k].base += each;
        }
    }
}

typedef struct {
    gal_gitem *it; i32 ni;
    gal_gtrack *rows, *cols; i32 nr, nc;
    i32 roff, coff;       // line L is between tracks L - 1 + off and L + off
    i32 ner, nec;         // explicit tracks
} gal_gridset;

// Place the items of grid container b; tracks are made (explicit, then
// implicit as placement needs).
static void gal_gridplace_(gal_L *L, i32 b, f32 availw, f32 availh, f32 cbh, f32 colgap, f32 rowgap, gal_gridset *G)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    gal_doc *d = L->d;
    // explicit tracks; an indefinite size repeats into the max size, or
    // fills the min size
    f32 minw = -1, minh = -1;
    if (availw < 0) {
        f32 mx = gal_boxsize_(x, &s->max_width, -1, 1), mn = gal_boxsize_(x, &s->min_width, -1, 1);
        if (mx >= 0 && mn > mx) mx = mn;   // min-width wins over max-width
        if (mx >= 0) availw = mx - gal_pbh_(x);
        else if (mn >= 0) minw = mn - gal_pbh_(x);
    }
    if (availh < 0) {
        // percentages resolve against a definite containing block height
        f32 mx = gal_boxsize_(x, &s->max_height, cbh, 0), mn = gal_boxsize_(x, &s->min_height, cbh, 0);
        if (mx >= 0 && mn > mx) mx = mn;
        if (mx >= 0) availh = mx - gal_pbv_(x);
        else if (mn >= 0) minh = mn - gal_pbv_(x);
    }
    i32 crep = gal_autorepeat_(&s->grid_template_columns, availw, colgap, minw);
    i32 rrep = gal_autorepeat_(&s->grid_template_rows, availh, rowgap, minh);
    gal_track *ec = NEW(L->t, GAL_MAX_TRACKS + 1, gal_track), *er = NEW(L->t, GAL_MAX_TRACKS + 1, gal_track);
    i32 nec = gal_gridexpand_(&s->grid_template_columns, crep, ec, GAL_MAX_TRACKS);
    i32 ner = gal_gridexpand_(&s->grid_template_rows, rrep, er, GAL_MAX_TRACKS);
    if (s->grid_area_cols > nec) nec = s->grid_area_cols > GAL_MAX_TRACKS ? GAL_MAX_TRACKS : s->grid_area_cols;
    if (s->grid_area_rows > ner) ner = s->grid_area_rows > GAL_MAX_TRACKS ? GAL_MAX_TRACKS : s->grid_area_rows;
    // items, in order-modified document order
    i32 n = 0;
    for (i32 q = x->first; q >= 0; q = L->B[q].next) if (!(L->B[q].flags & GAL_BF_ABS)) n++;
    gal_gitem *it = NEW(L->t, n + 1, gal_gitem);
    i32 *ord = NEW(L->t, n + 1, i32);
    n = 0;
    for (i32 q = x->first; q >= 0; q = L->B[q].next) {
        if (L->B[q].flags & GAL_BF_ABS) {
            L->X[q].sx = x->border[3] + x->padding[3];
            L->X[q].sy = x->border[0] + x->padding[0];
            L->X[q].srel = b;
            continue;
        }
        it[n].box = q;
        ord[n] = L->B[q].style->order;
        n++;
    }
    for (i32 i = 1; i < n; i++) {
        gal_gitem t = it[i];
        i32 o = ord[i], j = i;
        while (j > 0 && ord[j-1] > o) { it[j] = it[j-1]; ord[j] = ord[j-1]; j--; }
        it[j] = t;
        ord[j] = o;
    }
    // resolve definite lines; track the grid's extent (lines may be
    // negative or past the explicit grid: implicit tracks)
    i32 *rs = NEW(L->t, n + 1, i32), *re = NEW(L->t, n + 1, i32), *cs = NEW(L->t, n + 1, i32), *ce = NEW(L->t, n + 1, i32);
    u8 *ra = NEW(L->t, n + 1, u8), *ca = NEW(L->t, n + 1, u8);
    i32 *rspan = NEW(L->t, n + 1, i32), *cspan = NEW(L->t, n + 1, i32);
    i32 minr = 1, minc = 1, maxr = ner + 1, maxc = nec + 1;
    for (i32 q = 0; q < n; q++) {
        gal_cstyle const *ys = L->B[it[q].box].style;
        b32 aa, bb;
        i32 sp1, sp2;
        gal_gridresolve_(d, &s->grid_template_rows, s->grid_areas, s->ngrid_areas, 1, &ys->grid_row_start, &ys->grid_row_end, ner + 1, &rs[q], &re[q], &aa, &sp1);
        gal_gridresolve_(d, &s->grid_template_columns, s->grid_areas, s->ngrid_areas, 0, &ys->grid_column_start, &ys->grid_column_end, nec + 1, &cs[q], &ce[q], &bb, &sp2);
        ra[q] = (u8)aa; ca[q] = (u8)bb; rspan[q] = sp1; cspan[q] = sp2;
        // clamp lines to the limit
        if (!aa) {
            if (rs[q] < -GAL_MAX_TRACKS) rs[q] = -GAL_MAX_TRACKS;
            if (rs[q] > GAL_MAX_TRACKS - 1) rs[q] = GAL_MAX_TRACKS - 1;
            if (re[q] > GAL_MAX_TRACKS) re[q] = GAL_MAX_TRACKS;
            if (re[q] <= rs[q]) re[q] = rs[q] + 1;
            if (rs[q] < minr) minr = rs[q];
            if (re[q] > maxr) maxr = re[q];
        }
        if (!bb) {
            if (cs[q] < -GAL_MAX_TRACKS) cs[q] = -GAL_MAX_TRACKS;
            if (cs[q] > GAL_MAX_TRACKS - 1) cs[q] = GAL_MAX_TRACKS - 1;
            if (ce[q] > GAL_MAX_TRACKS) ce[q] = GAL_MAX_TRACKS;
            if (ce[q] <= cs[q]) ce[q] = cs[q] + 1;
            if (cs[q] < minc) minc = cs[q];
            if (ce[q] > maxc) maxc = ce[q];
        }
        if (aa && sp1 + 1 > maxr) maxr = sp1 + 1;
        if (bb && sp2 + 1 > maxc) maxc = sp2 + 1;
    }
    // occupancy, as a growing bitmap of rows by a fixed column count
    // (the auto-flow axis grows; the other is fixed by the explicit grid
    // and definite items)
    b32 colflow = s->grid_auto_flow == GAL_GRIDFLOW_COLUMN || s->grid_auto_flow == GAL_GRIDFLOW_COLUMN_DENSE;
    b32 dense = s->grid_auto_flow == GAL_GRIDFLOW_ROW_DENSE || s->grid_auto_flow == GAL_GRIDFLOW_COLUMN_DENSE;
    // work in 0-based tracks with the minimum line at 0
    i32 roff = 1 - minr, coff = 1 - minc;
    i32 ncols = maxc - minc, nrows = maxr - minr;
    if (ncols < 1) ncols = 1;
    if (nrows < 1) nrows = 1;
    // the fixed axis size; the other grows
    i32 fixed = colflow ? nrows : ncols;
    i32 grow = colflow ? ncols : nrows;
    i32 cap = grow + n + 1;
    if (cap > GAL_MAX_TRACKS * 2) cap = GAL_MAX_TRACKS * 2;
    u8 *occ = NEW(L->t, (iz)cap * fixed + 1, u8);
    // place: 1. both axes definite
    for (i32 q = 0; q < n; q++) {
        if (ra[q] || ca[q]) continue;
        it[q].r0 = rs[q] - minr; it[q].r1 = re[q] - minr;
        it[q].c0 = cs[q] - minc; it[q].c1 = ce[q] - minc;
    }
    // 2. locked to the fixed axis (rows definite for row flow)
    // 3. auto: the cursor
    i32 cur_major = 0, cur_minor = 0;   // major: the growing axis
    i32 densefree = 0;   // dense: every track before it is full
    for (i32 pass = 0; pass < 3; pass++) {
        for (i32 q = 0; q < n; q++) {
            b32 majauto = colflow ? ca[q] : ra[q], minauto = colflow ? ra[q] : ca[q];
            // 0: both definite; 1: locked to a major track (row, for row
            // flow); 2: auto major (the cursor), definite or auto minor
            if (pass == 0) {
                if (majauto || minauto) continue;
            } else if (pass == 1) {
                if (!(!majauto && minauto)) continue;
            } else {
                if (!majauto) continue;
            }
            i32 *m0, *m1, *n0, *n1;
            gal_gitem *g = &it[q];
            if (colflow) { m0 = &g->c0; m1 = &g->c1; n0 = &g->r0; n1 = &g->r1; }
            else { m0 = &g->r0; m1 = &g->r1; n0 = &g->c0; n1 = &g->c1; }
            if (pass == 2 && !minauto) {
                // the minor axis is definite: find the first major position
                i32 a = colflow ? rs[q] - minr : cs[q] - minc, e = colflow ? re[q] - minr : ce[q] - minc;
                i32 span = colflow ? cspan[q] : rspan[q];
                if (!dense && a < cur_minor) cur_major++;
                i32 start = dense ? 0 : cur_major;
                i32 p = start;
                for (; p + span <= cap; p++) {
                    b32 ok = 1;
                    for (i32 mm = p; mm < p + span && ok; mm++)
                        for (i32 nn = a; nn < e && ok; nn++) if (nn < fixed && occ[(iz)mm * fixed + nn]) ok = 0;
                    if (ok) break;
                }
                if (p + span > cap) p = cap - span;
                *m0 = p; *m1 = p + span; *n0 = a; *n1 = e;
                if (!dense) { cur_major = p; cur_minor = e; }
            } else if (pass == 1 || pass == 2) {
                i32 mspan = colflow ? cspan[q] : rspan[q], nspan = colflow ? rspan[q] : cspan[q];
                b32 majdef = !majauto;
                if (nspan > fixed) nspan = fixed;
                if (majdef) {
                    // major definite, minor auto: first fitting minor in that major band
                    i32 a = colflow ? cs[q] - minc : rs[q] - minr, e = colflow ? ce[q] - minc : re[q] - minr;
                    i32 nn = 0;
                    for (; nn + nspan <= fixed; nn++) {
                        b32 ok = 1;
                        for (i32 mm = a; mm < e && ok; mm++)
                            for (i32 k2 = nn; k2 < nn + nspan && ok; k2++) if (mm < cap && occ[(iz)mm * fixed + k2]) ok = 0;
                        if (ok) break;
                    }
                    if (nn + nspan > fixed) nn = 0;
                    *m0 = a; *m1 = e; *n0 = nn; *n1 = nn + nspan;
                } else {
                    // dense packing starts at the first track with room
                    while (densefree < cap) {
                        b32 full = 1;
                        for (i32 k2 = 0; k2 < fixed && full; k2++) full = occ[(iz)densefree * fixed + k2] != 0;
                        if (!full) break;
                        densefree++;
                    }
                    i32 pm = dense ? densefree : cur_major, pn = dense ? 0 : cur_minor;
                    for (; pm + mspan <= cap; pm++, pn = 0) {
                        i32 nn = pn;
                        for (; nn + nspan <= fixed; nn++) {
                            b32 ok = 1;
                            for (i32 mm = pm; mm < pm + mspan && ok; mm++)
                                for (i32 k2 = nn; k2 < nn + nspan && ok; k2++) if (occ[(iz)mm * fixed + k2]) ok = 0;
                            if (ok) break;
                        }
                        if (nn + nspan <= fixed) { pn = nn; break; }
                    }
                    if (pm + mspan > cap) pm = cap - mspan;
                    *m0 = pm; *m1 = pm + mspan; *n0 = pn; *n1 = pn + nspan;
                    if (!dense) { cur_major = pm; cur_minor = pn + nspan; }
                }
            }
            // mark
            for (i32 mm = *m0; mm < *m1 && mm < cap; mm++)
                for (i32 nn = *n0; nn < *n1 && nn < fixed; nn++) if (mm >= 0 && nn >= 0) occ[(iz)mm * fixed + nn] = 1;
            if (*m1 > grow) grow = *m1;
        }
    }
    if (colflow) ncols = grow; else nrows = grow;
    for (i32 q = 0; q < n; q++) {
        if (it[q].r1 > nrows) nrows = it[q].r1;
        if (it[q].c1 > ncols) ncols = it[q].c1;
    }
    if (nrows > GAL_MAX_TRACKS * 2) nrows = GAL_MAX_TRACKS * 2;
    if (ncols > GAL_MAX_TRACKS * 2) ncols = GAL_MAX_TRACKS * 2;
    // items stay inside the clamped grid (every later pass indexes tracks
    // by an item's lines)
    for (i32 q = 0; q < n; q++) {
        gal_gitem *g = &it[q];
        if (g->r0 < 0) g->r0 = 0;
        if (g->r0 > nrows - 1) g->r0 = nrows - 1;
        if (g->r1 > nrows) g->r1 = nrows;
        if (g->r1 <= g->r0) g->r1 = g->r0 + 1;
        if (g->c0 < 0) g->c0 = 0;
        if (g->c0 > ncols - 1) g->c0 = ncols - 1;
        if (g->c1 > ncols) g->c1 = ncols;
        if (g->c1 <= g->c0) g->c1 = g->c0 + 1;
    }
    // tracks: implicit before the explicit grid, explicit, implicit after
    gal_gtrack *R = NEW(L->t, nrows + 1, gal_gtrack), *C = NEW(L->t, ncols + 1, gal_gtrack);
    gal_tracks const *ar = &s->grid_auto_rows, *ac = &s->grid_auto_columns;
    for (i32 k = 0; k < nrows; k++) {
        i32 ek = k - roff + 1;   // index into the explicit tracks (0-based: ek - 0)
        i32 xi = k - roff;   // track k starts at line minr + k
        (void)ek;
        gal_track t;
        if (xi >= 0 && xi < ner && xi < s->grid_template_rows.n + (rrep - 1) * s->grid_template_rows.nrep) t = er[xi];
        else {
            // implicit tracks, and explicit ones the areas add past the
            // template list: grid-auto-rows, repeating
            i32 an = ar->n ? ar->n : 1;
            i32 tn = s->grid_template_rows.n + (rrep - 1) * s->grid_template_rows.nrep;
            i32 ai = xi >= ner ? (xi - ner) % an : xi >= 0 ? (xi - tn) % an : ((xi % an) + an) % an;
            if (ar->n) t = ar->t[ai]; else { gal_zero_(&t, (iz)sizeof(t)); t.min.kind = t.max.kind = GAL_L_AUTO; }
        }
        R[k].min = t.min; R[k].max = t.max;
    }
    for (i32 k = 0; k < ncols; k++) {
        i32 xi = k - coff;
        gal_track t;
        if (xi >= 0 && xi < nec && xi < s->grid_template_columns.n + (crep - 1) * s->grid_template_columns.nrep) t = ec[xi];
        else {
            i32 an = ac->n ? ac->n : 1;
            i32 tn = s->grid_template_columns.n + (crep - 1) * s->grid_template_columns.nrep;
            i32 ai = xi >= nec ? (xi - nec) % an : xi >= 0 ? (xi - tn) % an : ((xi % an) + an) % an;
            if (ac->n) t = ac->t[ai]; else { gal_zero_(&t, (iz)sizeof(t)); t.min.kind = t.max.kind = GAL_L_AUTO; }
        }
        C[k].min = t.min; C[k].max = t.max;
    }
    // auto-fit: repeated tracks with no item collapse to nothing
    for (i32 ax = 0; ax < 2; ax++) {
        gal_tracks const *T = ax ? &s->grid_template_rows : &s->grid_template_columns;
        if (T->rep < 0 || T->autorep != 2) continue;
        i32 reps = ax ? rrep : crep, off = ax ? roff : coff, nt = ax ? nrows : ncols;
        gal_gtrack *TT = ax ? R : C;
        i32 r0 = T->rep + off, r1 = r0 + reps * T->nrep;
        for (i32 k = r0; k < r1 && k < nt; k++) {
            b32 used = 0;
            for (i32 q = 0; q < n && !used; q++) used = ax ? (it[q].r0 <= k && k < it[q].r1) : (it[q].c0 <= k && k < it[q].c1);
            if (used) continue;
            gal_zero_(&TT[k].min, (iz)sizeof(gal_len));
            gal_zero_(&TT[k].max, (iz)sizeof(gal_len));
            TT[k].min.kind = TT[k].max.kind = GAL_L_LEN;
            TT[k].pad0 = 1;   // collapsed: no gaps around it
        }
    }
    G->roff = roff; G->coff = coff;
    G->ner = ner; G->nec = nec;
    G->it = it; G->ni = n;
    G->rows = R; G->nr = nrows;
    G->cols = C; G->nc = ncols;
}

static void gal_lgrid_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    f32 cw = x->w - gal_pbh_(x);
    f32 hdef = L->X[b].hset ? x->h : gal_boxsize_(x, &s->height, c->cbh, 0);
    if (hdef >= 0 && !L->X[b].hset) hdef = gal_clamph_(x, hdef, c->cbh);
    f32 ch = hdef >= 0 ? hdef - gal_pbv_(x) : -1;
    f32 colgap = s->column_gap.kind == GAL_L_NORMAL ? 0 : gal_lenpx_(&s->column_gap, cw);
    f32 rowgap = s->row_gap.kind == GAL_L_NORMAL ? 0 : gal_lenpx_(&s->row_gap, ch >= 0 ? ch : 0);
    gal_gridset G;
    gal_gridplace_(L, b, cw, ch, c->cbh, colgap, rowgap, &G);
    for (i32 q = 0; q < G.ni; q++) {
        gal_gitem *g = &G.it[q];
        gal_box *y = &L->B[g->box];
        gal_edges_(y, cw);
        g->mt = y->margin[0]; g->mr = y->margin[1]; g->mb = y->margin[2]; g->ml = y->margin[3];
        g->amt = y->style->margin[0].kind == GAL_L_AUTO; g->amr = y->style->margin[1].kind == GAL_L_AUTO;
        g->amb = y->style->margin[2].kind == GAL_L_AUTO; g->aml = y->style->margin[3].kind == GAL_L_AUTO;
    }
    // columns, then rows (with item widths from their column areas)
    gal_gridtracks_(L, G.cols, G.nc, G.it, G.ni, 0, cw, colgap, 0, cw, 0, s->justify_content & 0x1f);
    f32 *colx = NEW(L->t, G.nc + 2, f32);
    // column positions with justify-content
    f32 usedc = gal_gridgutters_(G.cols, G.nc, colgap);
    for (i32 k = 0; k < G.nc; k++) usedc += G.cols[k].base;
    f32 cstart = 0, cbetween = colgap;
    {
        f32 freec = cw - usedc;
        i32 jc = s->justify_content & 0x1f;
        if (freec < 0 && (s->justify_content & GAL_ALIGN_SAFE)) freec = 0;
        switch (jc) {
        case GAL_ALIGN_END: case GAL_ALIGN_FLEX_END: case GAL_ALIGN_RIGHT: cstart = freec; break;
        case GAL_ALIGN_CENTER: cstart = freec / 2; break;
        case GAL_ALIGN_SPACE_BETWEEN: if (G.nc > 1 && freec > 0) cbetween += freec / (f32)(G.nc - 1); break;
        case GAL_ALIGN_SPACE_AROUND: if (freec > 0) { cbetween += freec / (f32)G.nc; cstart = freec / (f32)G.nc / 2; } break;
        case GAL_ALIGN_SPACE_EVENLY: if (freec > 0) { cbetween += freec / (f32)(G.nc + 1); cstart = freec / (f32)(G.nc + 1); } break;
        }
    }
    f32 p = cstart;
    for (i32 k = 0; k < G.nc; k++) { colx[k] = p; p += G.cols[k].base + (G.cols[k].pad0 ? 0 : cbetween); }
    colx[G.nc] = p - cbetween;
    // an item's area width, by its columns (for row sizing): stored at c1
    // as a per-item array
    f32 *areaw = NEW(L->t, G.ni + 1, f32);
    for (i32 q = 0; q < G.ni; q++) {
        gal_gitem *g = &G.it[q];
        f32 w = 0;
        for (i32 k = g->c0; k < g->c1; k++) w += G.cols[k].base;
        w += cbetween * (f32)(g->c1 - g->c0 - 1);
        areaw[q] = w;
    }
    // row sizing wants each item's area width: pass it by item through a
    // column-size table indexed by item (gal_gcontrib_ reads colsize[c1])
    // gal_gcontrib_ reads an item's area width as colsize[c1]: point each
    // item's c1 at its own slot past the columns while rows are sized
    f32 *bycol = NEW(L->t, G.nc + G.ni + 2, f32);
    i32 *savec1 = NEW(L->t, G.ni + 1, i32);
    for (i32 q = 0; q < G.ni; q++) { savec1[q] = G.it[q].c1; bycol[G.nc + q] = areaw[q]; }
    // percentage rows in an indefinite height size as auto first; then they
    // resolve against the height found and the rows are sized again
    gal_len *rmin = 0, *rmax = 0;
    b32 pctrows = 0;
    if (ch < 0) {
        for (i32 k = 0; k < G.nr; k++) pctrows |= G.rows[k].min.haspct || G.rows[k].max.haspct;
        // rows may be sized twice: keep their sizing functions
        {
            rmin = NEW(L->t, G.nr + 1, gal_len);
            rmax = NEW(L->t, G.nr + 1, gal_len);
            for (i32 k = 0; k < G.nr; k++) { rmin[k] = G.rows[k].min; rmax[k] = G.rows[k].max; }
        }
    }
    for (i32 q = 0; q < G.ni; q++) G.it[q].c1 = G.nc + q;
    gal_gridtracks_(L, G.rows, G.nr, G.it, G.ni, 1, ch, rowgap, bycol, cw, 0, s->align_content & 0x1f);
    f32 usedr = gal_gridgutters_(G.rows, G.nr, rowgap);
    for (i32 k = 0; k < G.nr; k++) usedr += G.rows[k].base;
    f32 gh = ch;
    if (gh < 0) {
        gh = gal_clamph_(x, usedr + gal_pbv_(x), c->cbh) - gal_pbv_(x);
        // a height clamped by min-height or max-height is the space the
        // rows size into again (fr rows, auto rows stretching: 12.7.1)
        if (pctrows || gh != usedr) {
            for (i32 k = 0; k < G.nr; k++) { G.rows[k].min = rmin[k]; G.rows[k].max = rmax[k]; }
            gal_gridtracks_(L, G.rows, G.nr, G.it, G.ni, 1, gh, rowgap, bycol, cw, 0, s->align_content & 0x1f);
            usedr = gal_gridgutters_(G.rows, G.nr, rowgap);
            for (i32 k = 0; k < G.nr; k++) usedr += G.rows[k].base;
        }
    }
    for (i32 q = 0; q < G.ni; q++) G.it[q].c1 = savec1[q];
    f32 *rowy = NEW(L->t, G.nr + 2, f32);
    f32 rstart = 0, rbetween = rowgap;
    {
        f32 freer = gh - usedr;
        i32 ac = s->align_content & 0x1f;
        if (freer < 0 && (s->align_content & GAL_ALIGN_SAFE)) freer = 0;
        switch (ac) {
        case GAL_ALIGN_END: case GAL_ALIGN_FLEX_END: rstart = freer; break;
        case GAL_ALIGN_CENTER: rstart = freer / 2; break;
        case GAL_ALIGN_SPACE_BETWEEN: if (G.nr > 1 && freer > 0) rbetween += freer / (f32)(G.nr - 1); break;
        case GAL_ALIGN_SPACE_AROUND: if (freer > 0) { rbetween += freer / (f32)G.nr; rstart = freer / (f32)G.nr / 2; } break;
        case GAL_ALIGN_SPACE_EVENLY: if (freer > 0) { rbetween += freer / (f32)(G.nr + 1); rstart = freer / (f32)(G.nr + 1); } break;
        }
    }
    p = rstart;
    for (i32 k = 0; k < G.nr; k++) { rowy[k] = p; p += G.rows[k].base + (G.rows[k].pad0 ? 0 : rbetween); }
    rowy[G.nr] = p - rbetween;
    // lay out and align each item in its area
    f32 cl = x->border[3] + x->padding[3], ct = x->border[0] + x->padding[0];
    for (i32 q = 0; q < G.ni; q++) {
        gal_gitem *g = &G.it[q];
        gal_box *y = &L->B[g->box];
        gal_cstyle const *ys = y->style;
        f32 ax = colx[g->c0], aw = colx[g->c1 - 1] + G.cols[g->c1 - 1].base - ax;
        f32 ay = rowy[g->r0], ah = rowy[g->r1 - 1] + G.rows[g->r1 - 1].base - ay;
        i32 js = ys->justify_self & 0x1f, as = ys->align_self & 0x1f;
        if (js == GAL_ALIGN_AUTO) js = s->justify_items & 0x1f;
        if (as == GAL_ALIGN_AUTO) as = s->align_items & 0x1f;
        if (js == GAL_ALIGN_LEGACY) js = GAL_ALIGN_NORMAL;
        b32 repl = L->X[g->box].replaced;
        // width
        f32 w = gal_boxsize_(y, &ys->width, aw, 1);
        // an aspect ratio with a definite height: the width comes through
        // the ratio, not from stretching (justify-self normal is start)
        if (w < 0 && js == GAL_ALIGN_NORMAL && !repl && ys->aspect_ratio > 0) {
            f32 h0 = gal_boxsize_(y, &ys->height, ah, 0);
            if (h0 >= 0) {
                gal_edges_(y, aw);
                b32 bb = ys->box_sizing == GAL_BOXSIZING_BORDER_BOX && !ys->aspect_auto;
                f32 pbv = gal_pbv_(y), pbh = gal_pbh_(y);
                w = bb ? h0 * ys->aspect_ratio : (h0 - pbv) * ys->aspect_ratio + pbh;
            }
        }
        if (w < 0) {
            if ((js == GAL_ALIGN_NORMAL && !repl) || js == GAL_ALIGN_STRETCH) {
                if (!g->aml && !g->amr) w = aw - g->ml - g->mr;
            }
            if (w < 0) {
                f32 mn, mx;
                gal_intrinsic_(L, g->box, &mn, &mx);
                if (repl) { f32 rw, rh; gal_replacedsizes_(L, g->box, aw, ah, &rw, &rh); mn = mx = rw; }
                f32 av = aw - g->ml - g->mr;
                w = mx < av ? mx : av;
                if (w < mn) w = mn;
            }
        }
        w = gal_clampw_(L, g->box, w, aw);
        // height
        f32 h = gal_boxsize_(y, &ys->height, ah, 0);
        b32 stretchh = h < 0 && ((as == GAL_ALIGN_NORMAL && !repl) || as == GAL_ALIGN_STRETCH) && !g->amt && !g->amb;
        if (stretchh) h = gal_clamph_(y, ah - g->mt - g->mb, ah);
        if (h < 0 && ys->aspect_ratio > 0 && !ys->aspect_auto) h = w / ys->aspect_ratio;
        gal_lsized_(L, g->box, w, h, aw, ah);
        y = &L->B[g->box];
        f32 freew = aw - y->w - g->ml - g->mr, freeh = ah - y->h - g->mt - g->mb;
        f32 ox = 0, oy = 0;
        if (g->aml && g->amr) ox = freew > 0 ? freew / 2 : 0;
        else if (g->aml) ox = freew > 0 ? freew : 0;
        else if (!g->amr) {
            switch (js) {
            case GAL_ALIGN_END: case GAL_ALIGN_FLEX_END: case GAL_ALIGN_SELF_END: case GAL_ALIGN_RIGHT: ox = freew; break;
            case GAL_ALIGN_CENTER: ox = freew / 2; break;
            }
        }
        if (g->amt && g->amb) oy = freeh > 0 ? freeh / 2 : 0;
        else if (g->amt) oy = freeh > 0 ? freeh : 0;
        else if (!g->amb) {
            switch (as) {
            case GAL_ALIGN_END: case GAL_ALIGN_FLEX_END: case GAL_ALIGN_SELF_END: oy = freeh; break;
            case GAL_ALIGN_CENTER: oy = freeh / 2; break;
            }
        }
        y->x = cl + ax + g->ml + ox;
        y->y = ct + ay + g->mt + oy;
        // right to left: columns run from the right edge (laid out left to
        // right, then mirrored in the content box)
        if (s->direction == GAL_DIRECTION_RTL) y->x = cl + cw - (y->x - cl) - y->w;
        if (x->baseline < 0 && g->r0 == 0 && y->baseline >= 0) x->baseline = y->y + y->baseline;
    }
    // align-self: baseline: the items of a row that share it line their
    // first baselines up (a box without one uses its bottom edge)
    for (i32 r = 0; r < G.nr; r++) {
        f32 maxb = -GAL_INF;
        b32 any = 0;
        for (i32 pass = 0; pass < 2; pass++) {
            for (i32 q = 0; q < G.ni; q++) {
                gal_gitem *g = &G.it[q];
                gal_box *y = &L->B[g->box];
                i32 as = y->style->align_self & 0x1f;
                if (as == GAL_ALIGN_AUTO) as = s->align_items & 0x1f;
                if (as != GAL_ALIGN_BASELINE || g->r0 != r || g->amt || g->amb) continue;
                f32 b0 = y->y - (ct + rowy[r]) + (y->baseline >= 0 ? y->baseline : y->h);
                if (!pass) { if (b0 > maxb) maxb = b0; any = 1; }
                else y->y += maxb - b0;
            }
            if (!any) break;
        }
    }
    if (x->baseline < 0) x->baseline = -1;
    L->X[b].lastbase = x->baseline;
    // the lines, for absolutely positioned children placed by lines: line
    // k (0-based from the first track) at gx[k], content box coordinates
    {
        gal_lb *X = &L->X[b];
        X->gx = NEW(L->t, G.nc + 1, f32);
        X->gy = NEW(L->t, G.nr + 1, f32);
        for (i32 k = 0; k < G.nc; k++) X->gx[k] = colx[k];
        X->gx[G.nc] = G.nc ? colx[G.nc - 1] + G.cols[G.nc - 1].base : 0;
        for (i32 k = 0; k < G.nr; k++) X->gy[k] = rowy[k];
        X->gy[G.nr] = G.nr ? rowy[G.nr - 1] + G.rows[G.nr - 1].base : 0;
        X->ngx = G.nc + 1; X->ngy = G.nr + 1;
        X->groff = G.roff; X->gcoff = G.coff;
        X->gner = G.ner; X->gnec = G.nec;
    }
    *contenth = gh;
}

// The containing block of an absolutely positioned child of a grid
// container placed by grid lines: its grid area (auto lines: the padding
// edges). Rectangle in the container's border box coordinates; 0 when
// the child is not placed by lines.
static b32 gal_gridabscb_(gal_L *L, i32 grid, i32 child, f32 *x0, f32 *y0, f32 *w, f32 *h)
{
    gal_box *g = &L->B[grid];
    gal_lb *X = &L->X[grid];
    gal_cstyle const *s = g->style, *cs = L->B[child].style;
    if (!X->gx || L->B[child].parent != grid) return 0;
    b32 rowsauto = cs->grid_row_start.kind == GAL_GRIDLINE_AUTO && cs->grid_row_end.kind == GAL_GRIDLINE_AUTO;
    b32 colsauto = cs->grid_column_start.kind == GAL_GRIDLINE_AUTO && cs->grid_column_end.kind == GAL_GRIDLINE_AUTO;
    if (rowsauto && colsauto) return 0;
    f32 cl = g->border[3] + g->padding[3], ct = g->border[0] + g->padding[0];
    // padding box edges
    f32 px0 = g->border[3], py0 = g->border[0];
    f32 px1 = g->w - g->border[1], py1 = g->h - g->border[2];
    for (i32 ax = 0; ax < 2; ax++) {
        gal_gridline const *a = ax ? &cs->grid_row_start : &cs->grid_column_start;
        gal_gridline const *e = ax ? &cs->grid_row_end : &cs->grid_column_end;
        f32 lo = ax ? py0 : px0, hi = ax ? py1 : px1;
        if (a->kind != GAL_GRIDLINE_AUTO || e->kind != GAL_GRIDLINE_AUTO) {
            i32 sl, el, sp;
            b32 au;
            gal_gridresolve_(L->d, ax ? &s->grid_template_rows : &s->grid_template_columns, s->grid_areas, s->ngrid_areas,
                             ax, a, e, (ax ? X->gner : X->gnec) + 1, &sl, &el, &au, &sp);
            if (!au) {
                f32 const *lines = ax ? X->gy : X->gx;
                i32 n = ax ? X->ngy : X->ngx, off = ax ? X->groff : X->gcoff;
                i32 si = sl - 1 + off, ei = el - 1 + off;
                if (a->kind != GAL_GRIDLINE_AUTO && si >= 0 && si < n) lo = lines[si] + (ax ? ct : cl);
                if (e->kind != GAL_GRIDLINE_AUTO && ei >= 0 && ei < n) hi = lines[ei] + (ax ? ct : cl);
            }
        }
        if (ax) { *y0 = lo; *h = hi - lo; } else { *x0 = lo; *w = hi - lo; }
    }
    return 1;
}

static void gal_gridintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    f32 colgap = s->column_gap.kind == GAL_L_NORMAL ? 0 : gal_lenpx_(&s->column_gap, 0);
    f32 res[2];
    for (i32 mode = 1; mode <= 2; mode++) {
        gal_mark mk = gal_save(L->t->arena);
        (void)mk;
        gal_gridset G;
        gal_gridplace_(L, b, -1, -1, -1, colgap, 0, &G);
        for (i32 q = 0; q < G.ni; q++) {
            gal_box *y = &L->B[G.it[q].box];
            gal_edges_(y, 0);
            G.it[q].ml = y->margin[3]; G.it[q].mr = y->margin[1];
        }
        gal_gridtracks_(L, G.cols, G.nc, G.it, G.ni, 0, -1, colgap, 0, 0, mode, GAL_ALIGN_START);
        f32 sum = gal_gridgutters_(G.cols, G.nc, colgap);
        for (i32 k = 0; k < G.nc; k++) sum += G.cols[k].base;
        res[mode - 1] = sum;
    }
    *minc = res[0];
    *maxc = res[1] < res[0] ? res[0] : res[1];
}
