// ----------------------------------------------------------------------
// Computed values
// ----------------------------------------------------------------------

// Custom properties of an element, computed: names and values as CSS
// text, sorted by name.
typedef struct gal_customs gal_customs;
struct gal_customs {
    i32 n;
    gal_str const *names;
    gal_str const *values;
};

// A computing context: one element (or pseudo-element) being computed.
typedef struct {
    gal_t *t;
    gal_doc *d;
    gal_media const *m;
    gal_cstyle *s;
    gal_cstyle const *parent;   // the parent's style (the initial style for the root)
    gal_cstyle const *init;     // the initial style
    gal_cstyle const *root;     // the root element's style (rem), null while computing it
    gal_ureso u;
    u32 have;                   // which GAL_REL_ entries of u are filled
    b32 dark;
    gal_calc const *tmpcalc;    // an expression with custom units folded (gal_ccureso_)
    i32 node;                   // the element's node
    b32 pseudo;                 // computing one of its pseudo-elements
} gal_cc;

static void gal_hostmetrics_(gal_ctx *cx, i32 font, f32 size, gal_metrics *m)
{
    if (cx->host.metrics) { cx->host.metrics(cx->host.ctx, font, size, m); return; }
    // the Ahem font, with ascent and descent rounded as browsers do
    f32 a = (f32)gal_floor_(size * 0.8 + 0.5), dsc = (f32)gal_floor_(size * 0.2 + 0.5);
    m->ascent = a;
    m->descent = dsc;
    m->linegap = 0;
    m->xheight = size * 0.8f;
    m->capheight = size * 0.8f;
    m->zero = size;
    m->ideo = size;
    m->underline = size * 0.1f;
    m->avgchar = size * 0.982f;   // Ahem's OS/2 xAvgCharWidth (982/1000)
    m->maxchar = 0;
}

// Fill the relative unit r of c->u (font-relative ones need metrics).
// The content box size along one axis (0 inline, 1 block) of the
// element's nearest query container for that axis (for a pseudo-element,
// its element counts), from the last layout. With none, or before layout,
// the small viewport's, as Chromium does.
static f64 gal_cqaxis_(gal_cc *c, i32 axis)
{
    gal_doc *d = c->d;
    f32 const *cq = d->x ? d->x->cq : 0;
    i32 n = c->pseudo ? c->node : d->nodes[c->node].parent;
    for (i32 guard = 0; n > 0 && guard < (1 << 20); n = d->nodes[n].parent, guard++) {
        i32 e = d->nodes[n].type == GAL_ELEMENT ? d->nodes[n].elem : -1;
        if (e < 0) continue;
        u8 ct = d->styles[e].container_type;
        if (ct == GAL_CONTAINER_NORMAL || (axis && ct != GAL_CONTAINER_SIZE)) continue;
        if (cq && cq[2 * e + axis] >= 0) return cq[2 * e + axis];
        break;
    }
    return axis ? c->m->height : c->m->width;
}

static f64 gal_rel_(gal_cc *c, i32 r)
{
    if (c->have >> r & 1) return c->u.rel[r];
    gal_cstyle const *s = c->s;
    gal_media const *m = c->m;
    f64 v = 0;
    switch (r) {
    case GAL_REL_EM: v = s->font_size; break;
    case GAL_REL_REM: v = c->root ? c->root->font_size : s->font_size; break;
    case GAL_REL_EX: case GAL_REL_CH: case GAL_REL_CAP: case GAL_REL_IC:
    case GAL_REL_REX: case GAL_REL_RCH: case GAL_REL_RCAP: case GAL_REL_RIC: {
        b32 rootrel = r == GAL_REL_REX || r == GAL_REL_RCH || r == GAL_REL_RCAP || r == GAL_REL_RIC;
        gal_cstyle const *fs = rootrel && c->root ? c->root : s;
        gal_metrics mt;
        gal_zero_(&mt, (iz)sizeof(mt));
        gal_hostmetrics_(c->d->cx, fs->font, fs->font_size, &mt);
        v = r == GAL_REL_EX || r == GAL_REL_REX ? mt.xheight :
            r == GAL_REL_CH || r == GAL_REL_RCH ? mt.zero :
            r == GAL_REL_CAP || r == GAL_REL_RCAP ? mt.capheight : mt.ideo;
        break;
    }
    case GAL_REL_LH: case GAL_REL_RLH: {
        gal_cstyle const *fs = r == GAL_REL_RLH && c->root ? c->root : s;
        if (fs->line_height_isnum) v = fs->line_height_num * fs->font_size;
        else if (fs->line_height.kind == GAL_L_LEN) v = fs->line_height.px;
        else {
            gal_metrics mt;
            gal_zero_(&mt, (iz)sizeof(mt));
            gal_hostmetrics_(c->d->cx, fs->font, fs->font_size, &mt);
            v = mt.ascent + mt.descent + mt.linegap;
        }
        break;
    }
    case GAL_REL_VW: case GAL_REL_VI: v = m->width / 100; break;
    case GAL_REL_VH: case GAL_REL_VB: v = m->height / 100; break;
    case GAL_REL_VMIN: v = (m->width < m->height ? m->width : m->height) / 100; break;
    case GAL_REL_VMAX: v = (m->width > m->height ? m->width : m->height) / 100; break;
    case GAL_REL_CQW: case GAL_REL_CQI: v = gal_cqaxis_(c, 0) / 100; break;
    case GAL_REL_CQH: case GAL_REL_CQB: v = gal_cqaxis_(c, 1) / 100; break;
    case GAL_REL_CQMIN: case GAL_REL_CQMAX: {
        f64 a = gal_cqaxis_(c, 0), b = gal_cqaxis_(c, 1);
        v = (r == GAL_REL_CQMIN ? (a < b ? a : b) : (a > b ? a : b)) / 100;
        break;
    }
    }
    c->u.rel[r] = v;
    c->have |= 1u << r;
    return v;
}

static f64 gal_ext_unitpx_(gal_cc *c, i32 k);

// A ureso with every unit the expression needs filled.
static gal_ureso const *gal_ccureso_(gal_cc *c, gal_calc const *k)
{
    for (i32 q = 0; q < k->n; q++) {
        gal_cop const *o = &k->op[q];
        if (o->op == GAL_C_LEAF && o->unit < GAL_U_COUNT && gal_units_[o->unit].rel) gal_rel_(c, gal_units_[o->unit].rel);
        if (o->op == GAL_C_LEAF && o->unit >= GAL_U_CUSTOM) {
            // custom units have no slot: fold them to px in a copy
            gal_calc *k2 = NEW(c->t, 1, gal_calc);
            *k2 = *k;
            gal_cop *ops = NEWRAW(c->t, k->n, gal_cop);
            for (i32 r = 0; r < k->n; r++) {
                ops[r] = k->op[r];
                if (ops[r].op == GAL_C_LEAF && ops[r].unit >= GAL_U_CUSTOM) {
                    ops[r].v *= gal_ext_unitpx_(c, ops[r].unit - GAL_U_CUSTOM);
                    ops[r].unit = GAL_U_PX;
                }
            }
            k2->op = ops;
            *(gal_calc const **)&c->tmpcalc = k2;
        }
    }
    return &c->u;
}

// px per custom unit (gal_ext_unit) for this element.
static f64 gal_ext_unitpx_(gal_cc *c, i32 k)
{
    gal_extunit const *u = &c->d->cx->x->units[k];
    return u->px + u->em * c->s->font_size + u->vw * c->m->width / 100 + u->vh * c->m->height / 100;
}

// Computed lengths are kept within +-GAL_MAX_PX (browsers clamp too);
// NaN becomes 0. Keeps layout arithmetic finite on any input.
static f64 gal_pxclamp_(f64 v)
{
    if (!(v == v)) return 0;
    if (v > GAL_MAX_PX) return GAL_MAX_PX;
    if (v < -GAL_MAX_PX) return -GAL_MAX_PX;
    return v;
}

static f64 gal_ccabs_(gal_cc *c, f64 v, i32 unit)
{
    if (unit < GAL_U_COUNT && gal_units_[unit].rel) return gal_pxclamp_(v * gal_rel_(c, gal_units_[unit].rel));
    if (unit >= GAL_U_CUSTOM) return gal_pxclamp_(v * gal_ext_unitpx_(c, unit - GAL_U_CUSTOM));
    return gal_pxclamp_(gal_tocanon_(v, unit, 0));
}

// A specified length-percentage to its computed value.
static gal_len gal_cclen_(gal_cc *c, gal_sval const *v)
{
    gal_len l;
    gal_zero_(&l, (iz)sizeof(l));
    switch (v->kind) {
    case GAL_V_KW:
        l.kind = (u8)v->kw;
        if (v->kw == GAL_L_FIT_CONTENT && v->p) {
            gal_len a = gal_cclen_(c, (gal_sval const *)v->p);
            l.px = a.px;
            l.pct = a.pct;
            l.haspct = a.haspct;
            l.hasarg = 1;
        }
        break;
    case GAL_V_LEN:
        l.kind = GAL_L_LEN;
        if (v->unit == GAL_U_PCT) { l.pct = v->num; l.haspct = 1; }
        else l.px = (f32)gal_ccabs_(c, v->num, v->unit);
        break;
    case GAL_V_CALC: {
        gal_calc const *k = (gal_calc const *)v->p;
        c->tmpcalc = 0;
        gal_ureso const *u = gal_ccureso_(c, k);
        if (c->tmpcalc) k = c->tmpcalc;
        f64 px, pct;
        if (gal_calclinear_(k, u, &px, &pct)) {
            l.kind = GAL_L_LEN;
            l.px = (f32)gal_pxclamp_(px);
            l.pct = (f32)gal_pxclamp_(pct);
            l.haspct = k->haspct;
            if (v->unit && !k->haspct && l.px < 0) l.px = 0;   // non-negative contexts clamp
        } else {
            l.kind = GAL_L_CALC;
            l.calc = gal_calcabs_(c->t, k, u);
            l.haspct = 1;
        }
        break;
    }
    case GAL_V_NUM:
        l.kind = GAL_L_LEN;
        l.px = v->num;
        break;
    }
    return l;
}

// A length that must be absolute (no percentages allowed here).
static f32 gal_cclenpx_(gal_cc *c, gal_sval const *v)
{
    gal_len l = gal_cclen_(c, v);
    if (l.kind == GAL_L_CALC) return (f32)gal_calceval_(l.calc, 0, 0);
    return l.px;
}

// The default font size ("medium").
static f32 gal_medium_(gal_media const *m) { return m->font_size > 0 ? m->font_size : 16; }

// The "currentcolor" initial value of border, outline and decoration
// colors, before resolving (a value no color computes to).
static gal_color const gal_curcolor_ = {-1e30f, 0, 0, 0};
static b32 gal_iscurcolor_(gal_color c) { return c.r < -1e29f; }

// Set the initial values of every property.
static void gal_initstyle_(gal_cstyle *s, gal_media const *m)
{
    gal_zero_(s, (iz)sizeof(*s));
    s->display = GAL_DISPLAY_INLINE;
    s->visibility = GAL_VISIBILITY_VISIBLE;
    gal_color black = {0, 0, 0, 1}, transparent = {0, 0, 0, 0};
    s->color = black;
    s->background_color = transparent;
    for (i32 q = 0; q < 4; q++) {
        s->border_width[q] = 3;      // medium (zeroed by style none below)
        s->margin[q].kind = GAL_L_LEN;
        s->padding[q].kind = GAL_L_LEN;
        s->inset[q].kind = GAL_L_AUTO;
    }
    s->width.kind = s->height.kind = GAL_L_AUTO;
    s->min_width.kind = s->min_height.kind = GAL_L_AUTO;
    s->max_width.kind = s->max_height.kind = GAL_L_NONE;
    s->z_auto = 1;
    s->aspect_auto = 1;
    s->opacity = 1;
    s->fill.kind = GAL_PAINT_COLOR;
    s->fill.color.a = 1;
    s->fill_opacity = s->stroke_opacity = 1;
    s->stroke_miterlimit = 4;
    s->stroke_width.kind = GAL_L_LEN;
    s->stroke_width.px = 1;
    static gal_str const serif = {"serif", 5};
    s->font_family = &serif;
    s->nfont_family = 1;
    s->font_size = gal_medium_(m);
    s->font_weight = 400;
    s->font_stretch = 100;
    s->line_height.kind = GAL_L_NORMAL;
    s->text_indent.kind = GAL_L_LEN;
    s->tab_size = 8;
    s->tab_size_isnum = 1;
    s->vertical_align_len.kind = GAL_L_LEN;
    s->list_style_type = S("disc");
    s->content_kind = GAL_CONTENT_NORMAL;
    s->nquotes = -1;
    s->flex_shrink = 1;
    s->flex_basis.kind = GAL_L_AUTO;
    s->row_gap.kind = s->column_gap.kind = GAL_L_NORMAL;
    s->justify_content = GAL_ALIGN_NORMAL;
    s->align_items = GAL_ALIGN_NORMAL;
    s->align_self = GAL_ALIGN_AUTO;
    s->align_content = GAL_ALIGN_NORMAL;
    s->justify_items = GAL_ALIGN_LEGACY;
    s->justify_self = GAL_ALIGN_AUTO;
    s->grid_template_rows.rep = s->grid_template_columns.rep = -1;
    s->grid_auto_rows.rep = s->grid_auto_columns.rep = -1;
    static gal_track const autotrack = {{0, 0, GAL_L_AUTO, 0, 0, 0, 0}, {0, 0, GAL_L_AUTO, 0, 0, 0, 0}};
    s->grid_auto_rows.t = &autotrack;
    s->grid_auto_rows.n = 1;
    s->grid_auto_columns.t = &autotrack;
    s->grid_auto_columns.n = 1;
    // painting: one background layer, initial values
    static gal_image const noimage = {GAL_IMAGE_NONE, 0, 0, 0, {"", 0}, 0, {{0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}},
                                      {{0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}}, 0, 0};
    static gal_len const pos00[2] = {{0, 0, GAL_L_LEN, 1, 0, 0, 0}, {0, 0, GAL_L_LEN, 1, 0, 0, 0}};
    static gal_bgsize const sizeauto = {GAL_BGSIZE_LENGTHS, {0, 0, GAL_L_AUTO, 0, 0, 0, 0}, {0, 0, GAL_L_AUTO, 0, 0, 0, 0}};
    static u8 const rep2[2] = {GAL_BGREPEAT_REPEAT, GAL_BGREPEAT_REPEAT};
    static u8 const padbox = GAL_BGBOX_PADDING_BOX, borderbox = GAL_BGBOX_BORDER_BOX, scroll = GAL_BGATTACH_SCROLL;
    s->background_image = &noimage; s->nbackground_image = 1;
    s->background_position = pos00; s->nbackground_position = 1;
    s->background_size = &sizeauto; s->nbackground_size = 1;
    s->background_repeat = rep2; s->nbackground_repeat = 1;
    s->background_origin = &padbox; s->nbackground_origin = 1;
    s->background_clip = &borderbox; s->nbackground_clip = 1;
    s->background_attachment = &scroll; s->nbackground_attachment = 1;
    s->mask_image = &noimage; s->nmask_image = 1;
    s->mask_position = pos00; s->nmask_position = 1;
    s->mask_size = &sizeauto; s->nmask_size = 1;
    s->mask_repeat = rep2; s->nmask_repeat = 1;
    s->mask_origin = &borderbox; s->nmask_origin = 1;
    s->mask_clip = &borderbox; s->nmask_clip = 1;
    s->outline_width = 3;
    s->clip_auto = 0x10;
    s->object_position[0].kind = s->object_position[1].kind = GAL_L_LEN;
    s->object_position[0].haspct = s->object_position[1].haspct = 1;
    s->object_position[0].pct = s->object_position[1].pct = 50;
    s->column_rule_width = 3;
    s->column_width.kind = GAL_L_AUTO;
    s->orphans = s->widows = 2;
    s->transform_origin[0].kind = s->transform_origin[1].kind = GAL_L_LEN;
    s->transform_origin[0].haspct = s->transform_origin[1].haspct = 1;
    s->transform_origin[0].pct = s->transform_origin[1].pct = 50;
    s->translate[0].kind = GAL_L_NONE;
    static gal_str const noname = {"", 0};
    static f32 const zero1 = 0, one1 = 1;
    static u8 const z8 = 0;
    s->animation_name = &noname; s->nanimation_name = 1;
    s->animation_duration = &zero1; s->nanimation_duration = 1;
    s->animation_delay = &zero1; s->nanimation_delay = 1;
    s->animation_iteration_count = &one1; s->nanimation_iteration_count = 1;
    s->animation_direction = &z8; s->nanimation_direction = 1;
    s->animation_fill_mode = &z8; s->nanimation_fill_mode = 1;
    s->translate[1].kind = GAL_L_LEN;
    s->text_decoration_thickness.kind = GAL_L_AUTO;
    for (i32 q = 0; q < 4; q++) for (i32 r = 0; r < 2; r++) s->border_radius[q][r].kind = GAL_L_LEN;
    // currentcolor initial values: a marker resolved after color is known
    for (i32 q = 0; q < 4; q++) s->border_color[q] = gal_curcolor_;
    s->outline_color = gal_curcolor_;
    s->column_rule_color = gal_curcolor_;
    s->text_decoration_color = gal_curcolor_;
}

// Copy a property's computed value from another style.
static void gal_copyprop_(gal_cstyle *dst, gal_cstyle const *src, i32 prop)
{
    gal_propdef const *d = &gal_props_[prop];
    gal_cpy_((char *)dst + d->off, (char const *)src + d->off, d->size);
}

// ---- var() substitution ----

typedef struct {
    gal_str *names;    // custom properties declared on the element (winners)
    gal_decl const **decl;
    i32 n;
    gal_str *out;      // computed text, by index
    u8 *state;         // 0 not done, 1 in progress, 2 done, 3 invalid (cycle)
} gal_cvars;

static gal_str gal_customlookup_(gal_customs const *cs, gal_str name, b32 *found)
{
    gal_str none = {"", 0};
    *found = 0;
    if (!cs) return none;
    i32 lo = 0, hi = cs->n - 1;
    while (lo <= hi) {
        i32 mid = (lo + hi) / 2;
        gal_str a = cs->names[mid];
        i32 cmp = 0;
        iz k = 0;
        for (; !cmp && k < a.len && k < name.len; k++) cmp = (i32)(u8)a.data[k] - (i32)(u8)name.data[k];
        if (!cmp) cmp = (i32)(a.len - name.len);
        if (!cmp) { *found = 1; return cs->values[mid]; }
        if (cmp > 0) hi = mid - 1; else lo = mid + 1;
    }
    return none;
}

#ifndef GAL_MAX_VAR_LENGTH
#define GAL_MAX_VAR_LENGTH (1 << 20)
#endif

static b32 gal_varresolve_(gal_cc *c, gal_cvars *V, gal_customs const *inherited, gal_str name, gal_str *out, i32 depth);

// Substitute var() in tokens [beg, end) of ts into b. Returns 0 when the
// value is invalid at computed-value time (an unknown var() with no
// fallback, a cycle, or the length limit).
static b32 gal_varsubst_(gal_cc *c, gal_cvars *V, gal_customs const *inh, gal_ctoks const *ts,
                         i32 beg, i32 end, gal_buf *b, i32 depth)
{
    if (depth > GAL_MAX_CSS_DEPTH) return 0;
    i32 i = beg;
    while (i < end) {
        gal_ctok const *k = &ts->t[i];
        if (k->type == GAL_T_FUNCTION && (gal_strieq_(k->s, S("var")) || gal_strieq_(k->s, S("env")))) {
            b32 env = (k->s.data[0] | 32) == 'e';
            i32 close = k->match < end ? k->match : end;
            i32 j = i + 1;
            while (j < close && ts->t[j].type == GAL_T_WS) j++;
            if (j >= close || ts->t[j].type != GAL_T_IDENT) return 0;
            gal_str name = ts->t[j].s;
            j++;
            while (j < close && ts->t[j].type == GAL_T_WS) j++;
            i32 fb = -1;
            if (j < close) {
                if (ts->t[j].type != GAL_T_COMMA) return 0;
                fb = j + 1;
            }
            gal_str val;
            b32 ok = !env && gal_varresolve_(c, V, inh, name, &val, depth + 1);
            gal_bputs_(c->t, b, S("/**/"));
            if (ok) gal_bputs_(c->t, b, val);
            else if (fb >= 0) { if (!gal_varsubst_(c, V, inh, ts, fb, close, b, depth + 1)) return 0; }
            else return 0;
            gal_bputs_(c->t, b, S("/**/"));
            i = close + (close < end ? 1 : 0);
            if (b->len > GAL_MAX_VAR_LENGTH) return 0;
            continue;
        }
        // a custom function (gal_ext_function): its arguments substituted,
        // then replaced by what the extension writes
        if (k->type == GAL_T_FUNCTION && k->s.len > 2 && k->s.data[0] == '-' && k->s.data[1] == '-') {
            struct gal_ctxx *X = c->d->cx->x;
            i32 close = k->match < end ? k->match : end;
            gal_extfn const *f = 0;
            for (i32 q = 0; X && q < X->nfns && !f; q++) if (gal_streq_(X->fns[q].name, k->s)) f = &X->fns[q];
            if (!f) return 0;
            gal_buf args = {0, 0, 0};
            if (!gal_varsubst_(c, V, inh, ts, i + 1, close, &args, depth + 1)) return 0;
            gal_str in = {args.data ? args.data : "", args.len}, out = {"", 0};
            if (!f->fn(f->ctx, in, c->t->arena, &out) || out.len < 0) return 0;
            gal_bputs_(c->t, b, S("/**/"));
            gal_bputs_(c->t, b, out);
            gal_bputs_(c->t, b, S("/**/"));
            if (b->len > GAL_MAX_VAR_LENGTH) return 0;
            i = close + 1;
            continue;
        }
        // copy the token's source text; functions and blocks recurse via
        // their contents so nested var()s are found
        if (k->type == GAL_T_FUNCTION || k->type == GAL_T_LPAREN || k->type == GAL_T_LBRACKET || k->type == GAL_T_LBRACE) {
            i32 close = k->match < end ? k->match : end;
            gal_bput_(c->t, b, ts->src.data + k->pos, k->len);
            if (!gal_varsubst_(c, V, inh, ts, i + 1, close, b, depth + 1)) return 0;
            if (close < end && ts->t[close].type != GAL_T_EOF) gal_bput_(c->t, b, ts->src.data + ts->t[close].pos, ts->t[close].len);
            i = close + 1;
            continue;
        }
        if (k->type == GAL_T_EOF) break;
        gal_bput_(c->t, b, ts->src.data + k->pos, k->len);
        if (b->len > GAL_MAX_VAR_LENGTH) return 0;
        i++;
    }
    return 1;
}

// The computed value of custom property name on this element.
static b32 gal_varresolve_(gal_cc *c, gal_cvars *V, gal_customs const *inh, gal_str name, gal_str *out, i32 depth)
{
    for (i32 q = 0; q < V->n; q++) {
        if (!gal_streq_(V->names[q], name)) continue;
        if (V->state[q] == 2) { *out = V->out[q]; return 1; }
        if (V->state[q] == 1 || V->state[q] == 3) { V->state[q] = 3; return 0; }   // a cycle
        V->state[q] = 1;
        gal_decl const *d = V->decl[q];
        gal_raw const *r = (gal_raw const *)d->v.p;
        gal_buf b = {0, 0, 0};
        b32 ok;
        if (d->wide == GAL_W_INHERIT || d->wide == GAL_W_UNSET || d->wide == GAL_W_REVERT || d->wide == GAL_W_REVERT_LAYER) {
            b32 f;
            gal_str v = gal_customlookup_(inh, name, &f);
            ok = f;
            gal_bputs_(c->t, &b, v);
        } else if (d->wide == GAL_W_INITIAL) {
            ok = 0;
        } else {
            ok = gal_varsubst_(c, V, inh, r->ts, r->beg, r->end, &b, depth);
        }
        if (V->state[q] == 3) ok = 0;   // part of a cycle
        V->state[q] = ok ? 2 : 3;
        V->out[q].data = b.data ? b.data : "";
        V->out[q].len = b.len;
        if (!ok) return 0;
        *out = V->out[q];
        return 1;
    }
    b32 f;
    *out = gal_customlookup_(inh, name, &f);
    return f;
}

// ---- computing one property from a declaration ----

static void gal_cctracks_(gal_cc *c, gal_stracks const *S, gal_tracks *T)
{
    gal_zero_(T, (iz)sizeof(*T));
    T->rep = -1;
    if (S->none) return;
    if (S->subgrid) { T->subgrid = 1; return; }
    gal_track *t = NEW(c->t, S->n, gal_track);
    for (i32 q = 0; q < S->n; q++) {
        t[q].min = gal_cclen_(c, &S->t[q].min);
        t[q].max = gal_cclen_(c, &S->t[q].max);
        if (S->t[q].max.kind == GAL_V_KW && S->t[q].max.kw == GAL_L_FR) t[q].max.px = S->t[q].max.num;
        if (S->t[q].fit) { t[q].max.hasarg = 1; t[q].max.kind = GAL_L_FIT_CONTENT; }
    }
    T->t = t;
    T->n = S->n;
    T->rep = S->rep;
    T->nrep = S->nrep;
    T->autorep = S->autorep;
    if (S->nnames) {
        i32 *cnt = NEW(c->t, S->n + 1, i32);
        i32 mx = 0;
        for (i32 q = 0; q < S->nnames; q++) {
            i32 l = S->nameline[q];
            if (l >= 0 && l <= S->n && ++cnt[l] > mx) mx = cnt[l];
        }
        gal_str *names = NEW(c->t, (S->n + 1) * mx, gal_str);
        i32 *fill = NEW(c->t, S->n + 1, i32);
        for (i32 q = 0; q < S->nnames; q++) {
            i32 l = S->nameline[q];
            if (l < 0 || l > S->n) continue;
            names[l * mx + fill[l]++] = S->names[q];
        }
        T->names = names;
        T->nnames = cnt;
        T->maxnames = mx;
    }
}

static void gal_ccareas_(gal_cc *c, gal_sareas const *A)
{
    gal_cstyle *s = c->s;
    i32 n = A->rows * A->cols;
    gal_area *v = NEW(c->t, n > 0 ? n : 1, gal_area);
    i32 k = 0;
    for (i32 a = 0; a < n; a++) {
        if (!A->cells[a].len) continue;
        b32 seen = 0;
        for (i32 b = 0; b < a && !seen; b++) seen = gal_streq_(A->cells[a], A->cells[b]);
        if (seen) continue;
        i32 r0 = A->rows, c0 = A->cols, r1 = -1, c1 = -1;
        for (i32 b = a; b < n; b++) {
            if (!gal_streq_(A->cells[a], A->cells[b])) continue;
            i32 r = b / A->cols, cc = b % A->cols;
            if (r < r0) r0 = r;
            if (cc < c0) c0 = cc;
            if (r > r1) r1 = r;
            if (cc > c1) c1 = cc;
        }
        v[k].name = A->cells[a];
        v[k].row0 = r0 + 1; v[k].col0 = c0 + 1; v[k].row1 = r1 + 2; v[k].col1 = c1 + 2;
        k++;
    }
    s->grid_areas = v;
    s->ngrid_areas = k;
    s->grid_area_rows = A->rows;
    s->grid_area_cols = A->cols;
}

// A transform other than none (transform, translate, rotate or scale).
static b32 gal_hastransform_(gal_cstyle const *s)
{
    return s->ntransform || s->translate[0].kind != GAL_L_NONE || s->rotate[4] || s->scale[3];
}

// 4x4 matrices, column-major (CSS matrix3d order): r = a * b.
static void gal_m4mul_(f32 *r, f32 const *a, f32 const *b)
{
    f32 t[16];
    for (i32 col = 0; col < 4; col++)
        for (i32 row = 0; row < 4; row++) {
            f32 v = 0;
            for (i32 k = 0; k < 4; k++) v += a[k * 4 + row] * b[col * 4 + k];
            t[col * 4 + row] = v;
        }
    for (i32 q = 0; q < 16; q++) r[q] = t[q];
}
static void gal_m4id_(f32 *m) { for (i32 q = 0; q < 16; q++) m[q] = (q % 5 == 0) ? 1.0f : 0.0f; }
// rotation by deg about axis (x, y, z) (CSS Transforms 2's rotate3d)
static void gal_m4rot_(f32 *m, f64 x, f64 y, f64 z, f64 deg)
{
    gal_m4id_(m);
    f64 len = gal_sqrt_(x * x + y * y + z * z);
    if (len <= 0) return;
    x /= len; y /= len; z /= len;
    f64 a = deg * gal_pi_ / 180, sc = gal_sin_(a / 2) * gal_cos_(a / 2), sq = gal_sin_(a / 2) * gal_sin_(a / 2);
    m[0] = (f32)(1 - 2 * (y * y + z * z) * sq);
    m[1] = (f32)(2 * (x * y * sq + z * sc));
    m[2] = (f32)(2 * (x * z * sq - y * sc));
    m[4] = (f32)(2 * (x * y * sq - z * sc));
    m[5] = (f32)(1 - 2 * (x * x + z * z) * sq);
    m[6] = (f32)(2 * (y * z * sq + x * sc));
    m[8] = (f32)(2 * (x * z * sq + y * sc));
    m[9] = (f32)(2 * (y * z * sq - x * sc));
    m[10] = (f32)(1 - 2 * (x * x + y * y) * sq);
}

// A transform function's computed value.
static void gal_cctfn_(gal_cc *c, gal_stfn const *f, gal_transformfn *o)
{
    gal_zero_(o, (iz)sizeof(*o));
    if (f->fn == GAL_TFP_TRANSLATE) {
        o->kind = GAL_TF_TRANSLATE;
        o->x = gal_cclen_(c, &f->l[0]);
        o->y = gal_cclen_(c, &f->l[1]);
        o->z = gal_cclenpx_(c, &f->l[2]);
        return;
    }
    o->kind = GAL_TF_MATRIX;
    f32 *m = o->m;
    gal_m4id_(m);
    switch (f->fn) {
    case GAL_TFP_MATRIX:
        m[0] = f->n[0]; m[1] = f->n[1]; m[4] = f->n[2]; m[5] = f->n[3]; m[12] = f->n[4]; m[13] = f->n[5];
        break;
    case GAL_TFP_MATRIX3D: for (i32 q = 0; q < 16; q++) m[q] = f->n[q]; break;
    case GAL_TFP_SCALE: m[0] = f->n[0]; m[5] = f->n[1]; m[10] = f->n[2]; break;
    case GAL_TFP_ROTATE3D: gal_m4rot_(m, f->n[0], f->n[1], f->n[2], f->n[3]); break;
    case GAL_TFP_SKEW:
        m[4] = (f32)(gal_sin_(f->n[0] * gal_pi_ / 180) / gal_cos_(f->n[0] * gal_pi_ / 180));
        m[1] = (f32)(gal_sin_(f->n[1] * gal_pi_ / 180) / gal_cos_(f->n[1] * gal_pi_ / 180));
        break;
    case GAL_TFP_PERSPECTIVE:
        if (f->l[0].kind != GAL_V_KW) { f32 d = gal_cclenpx_(c, &f->l[0]); if (d < 1) d = 1; m[11] = -1 / d; }
        break;
    }
}

static void gal_ccprop_(gal_cc *c, i32 prop, gal_sval const *v)
{
    gal_cstyle *s = c->s;
    gal_propdef const *d = &gal_props_[prop];
    char *f = (char *)s + d->off;
    if (gal_isinitial_(v)) { gal_copyprop_(s, c->init, prop); return; }
    switch (d->type) {
    case GAL_PT_KW: case GAL_PT_DISPLAY:
        *(u8 *)f = (u8)v->kw;
        if (d->type == GAL_PT_DISPLAY) s->webkit_box = (u8)(v->kw >> 8);
        break;
    case GAL_PT_ALIGN:
        *(u8 *)f = (u8)v->kw;
        break;
    case GAL_PT_LP: case GAL_PT_SVGLEN:
        *(gal_len *)f = gal_cclen_(c, v);
        break;
    case GAL_PT_BWIDTH:
        *(f32 *)f = gal_cclenpx_(c, v);
        break;
    case GAL_PT_COLOR: {
        gal_scolor const *sc = (gal_scolor const *)v->p;
        // currentcolor: on color itself it means inherit
        gal_color cur = prop == GAL_P_COLOR ? c->parent->color : s->color;
        *(gal_color *)f = gal_colorresolve_(sc, cur, c->dark);
        break;
    }
    case GAL_PT_NUM: *(f32 *)f = v->num; break;
    case GAL_PT_INT: case GAL_PT_CLAMP: *(i32 *)f = (i32)v->num; break;
    case GAL_PT_COLCOUNT: *(i32 *)f = v->kind == GAL_V_KW ? 0 : (i32)v->num; break;
    case GAL_PT_ZINDEX:
        if (v->kind == GAL_V_KW) { s->z_auto = 1; s->z_index = 0; }
        else { s->z_auto = 0; s->z_index = (i32)v->num; }
        break;
    case GAL_PT_OPACITY: *(f32 *)f = gal_clampf_(v->num, 0, 1); break;
    case GAL_PT_PAINT: {
        gal_spaint const *sp = (gal_spaint const *)v->p;
        gal_paint *o = (gal_paint *)f;
        gal_zero_(o, (iz)sizeof(*o));
        o->kind = sp->kind;
        o->fallback = sp->fallback;
        o->url = sp->url;
        if (sp->kind == GAL_PAINT_COLOR || (sp->kind == GAL_PAINT_URL && sp->fallback == GAL_PAINT_COLOR))
            o->color = gal_colorresolve_(&sp->color, s->color, c->dark);
        break;
    }
    case GAL_PT_DASH: {
        if (v->kind == GAL_V_KW) { s->stroke_dasharray = 0; s->nstroke_dasharray = 0; break; }
        gal_sval const *sv = (gal_sval const *)v->p;
        i32 n = (i32)v->num;
        gal_len *o = NEW(c->t, n, gal_len);
        for (i32 q = 0; q < n; q++) o[q] = gal_cclen_(c, &sv[q]);
        s->stroke_dasharray = o;
        s->nstroke_dasharray = n;
        break;
    }
    case GAL_PT_ASPECT: s->aspect_ratio = v->num; s->aspect_auto = (u8)(v->kw || v->num <= 0); break;
    case GAL_PT_FFAMILY:
        s->font_family = (gal_str const *)v->p;
        s->nfont_family = (i32)v->num;
        break;
    case GAL_PT_FSIZE: {
        f32 pf = c->parent->font_size;
        if (v->kind == GAL_V_NUM && v->num > 0 && gal_medium_(c->m) == 16) {
            // the absolute keywords, as browsers size them for a 16px medium
            static f32 const fac[] = {0.6f, 0.75f, 8.0f / 9, 1, 1.2f, 1.5f, 2, 3};
            static f32 const px[] = {9, 10, 13, 16, 18, 24, 32, 48};
            s->font_size = 16 * v->num;
            for (i32 q = 0; q < 8; q++) if (v->num > fac[q] - 0.001f && v->num < fac[q] + 0.001f) s->font_size = px[q];
        } else if (v->kind == GAL_V_NUM) s->font_size = v->num > 0 ? gal_medium_(c->m) * v->num : pf * -v->num;
        else if (v->kind == GAL_V_LEN && v->unit == GAL_U_PCT) s->font_size = pf * v->num / 100;
        else {
            // em and ex here are relative to the parent's font
            gal_cc pc = *c;
            pc.s = (gal_cstyle *)c->parent;
            pc.have = 0;
            gal_len l = gal_cclen_(&pc, v);
            s->font_size = l.kind == GAL_L_CALC ? (f32)gal_calceval_(l.calc, 0, pf) : l.px + l.pct * pf / 100;
        }
        if (s->font_size < 0) s->font_size = 0;
        c->have = 0;
        break;
    }
    case GAL_PT_FWEIGHT: {
        i32 w = (i32)v->num, pw = c->parent->font_weight;
        if (w == -1) w = pw < 350 ? 400 : pw < 550 ? 700 : pw < 900 ? 900 : pw;
        else if (w == -2) w = pw < 100 ? pw : pw < 550 ? 100 : pw < 750 ? 400 : 700;
        s->font_weight = w;
        break;
    }
    case GAL_PT_FSTYLE: s->font_style = (u8)v->kw; break;
    case GAL_PT_FSTRETCH: s->font_stretch = v->num; break;
    case GAL_PT_LHEIGHT:
        s->line_height_isnum = 0;
        s->line_height_num = 0;
        if (v->kind == GAL_V_KW) { gal_zero_(&s->line_height, (iz)sizeof(s->line_height)); s->line_height.kind = GAL_L_NORMAL; }
        else if (v->kind == GAL_V_NUM) {
            s->line_height_isnum = 1;
            s->line_height_num = v->num;
            gal_zero_(&s->line_height, (iz)sizeof(s->line_height));
            s->line_height.kind = GAL_L_LEN;
            s->line_height.px = v->num * s->font_size;
        } else {
            gal_len l = gal_cclen_(c, v);
            f32 px = l.kind == GAL_L_CALC ? (f32)gal_calceval_(l.calc, 0, s->font_size) : l.px + l.pct * s->font_size / 100;
            gal_zero_(&s->line_height, (iz)sizeof(s->line_height));
            s->line_height.kind = GAL_L_LEN;
            s->line_height.px = px < 0 ? 0 : px;
        }
        break;
    case GAL_PT_VALIGN:
        if (v->kind == GAL_V_KW) {
            s->vertical_align = (u8)v->kw;
            gal_zero_(&s->vertical_align_len, (iz)sizeof(gal_len));
        } else {
            s->vertical_align = GAL_VALIGN_LENGTH;
            s->vertical_align_len = gal_cclen_(c, v);
        }
        break;
    case GAL_PT_SPACING: {
        f32 px = 0;
        if (v->kind != GAL_V_KW) {
            gal_len l = gal_cclen_(c, v);
            px = l.kind == GAL_L_CALC ? (f32)gal_calceval_(l.calc, 0, s->font_size) : l.px + l.pct * s->font_size / 100;
        }
        *(f32 *)f = px;
        break;
    }
    case GAL_PT_TABSIZE:
        if (v->kind == GAL_V_NUM) { s->tab_size = v->num; s->tab_size_isnum = 1; }
        else { s->tab_size = gal_cclenpx_(c, v); s->tab_size_isnum = 0; }
        break;
    case GAL_PT_LISTTYPE:
        s->list_style_type = *(gal_str const *)v->p;
        s->list_style_type_isstr = (u8)(v->num != 0);
        break;
    case GAL_PT_IMAGE:
        if (v->kind == GAL_V_KW) { s->list_style_image.data = ""; s->list_style_image.len = 0; }
        else s->list_style_image = *(gal_str const *)v->p;
        break;
    case GAL_PT_CONTENT:
        if (v->kind == GAL_V_KW) { s->content_kind = v->kw; s->content = 0; s->ncontent = 0; }
        else { s->content_kind = GAL_CONTENT_LIST; s->content = (gal_content const *)v->p; s->ncontent = (i32)v->num; }
        break;
    case GAL_PT_COUNTERS: {
        gal_counter const *list = v->kind == GAL_V_KW ? 0 : (gal_counter const *)v->p;
        i32 n = v->kind == GAL_V_KW ? 0 : (i32)v->num;
        if (prop == GAL_P_COUNTER_RESET) { s->counter_reset = list; s->ncounter_reset = n; }
        else if (prop == GAL_P_COUNTER_INCREMENT) { s->counter_increment = list; s->ncounter_increment = n; }
        else { s->counter_set = list; s->ncounter_set = n; }
        break;
    }
    case GAL_PT_QUOTES:
        if (v->kind == GAL_V_KW) { s->quotes = 0; s->nquotes = v->kw ? -1 : 0; }
        else { s->quotes = (gal_str const *)v->p; s->nquotes = (i32)v->num; }
        break;
    case GAL_PT_TRACKS:
        gal_cctracks_(c, (gal_stracks const *)v->p, (gal_tracks *)f);
        if (d->arg && ((gal_tracks *)f)->n == 0) gal_copyprop_(s, c->init, prop);
        break;
    case GAL_PT_AREAS:
        if (v->kind == GAL_V_KW) { s->grid_areas = 0; s->ngrid_areas = 0; s->grid_area_rows = s->grid_area_cols = 0; }
        else gal_ccareas_(c, (gal_sareas const *)v->p);
        break;
    case GAL_PT_GRIDFLOW: s->grid_auto_flow = (u8)v->kw; break;
    case GAL_PT_GRIDLINE: {
        gal_sgridline const *g = (gal_sgridline const *)v->p;
        gal_gridline *o = (gal_gridline *)f;
        o->kind = g->kind;
        o->n = g->n;
        o->name = g->name;
        break;
    }
    case GAL_PT_BSPACING: {
        gal_sval const *b = (gal_sval const *)v->p;
        s->border_spacing[0] = gal_cclenpx_(c, &b[0]);
        s->border_spacing[1] = gal_cclenpx_(c, &b[1]);
        break;
    }
    case GAL_PT_RADIUS: {
        gal_sval const *pr = (gal_sval const *)v->p;
        gal_len *o = (gal_len *)f;
        o[0] = gal_cclen_(c, &pr[0]);
        o[1] = gal_cclen_(c, &pr[1]);
        break;
    }
    case GAL_PT_PXLEN: *(f32 *)f = gal_cclenpx_(c, v); break;
    case GAL_PT_CURSOR: s->cursor = (u8)v->kw; break;
    case GAL_PT_IMAGES: {
        gal_simage const *si = (gal_simage const *)v->p;
        i32 n = (i32)v->num;
        gal_image *im = NEW(c->t, n, gal_image);
        for (i32 q = 0; q < n; q++) {
            gal_simage const *a = &si[q];
            gal_image *b = &im[q];
            b->kind = a->kind; b->repeating = a->repeating; b->circle = a->circle; b->extent = a->extent;
            b->url = a->url;
            b->angle = a->angle;
            for (i32 r = 0; r < 2; r++) {
                if (a->size[r].kind || a->size[r].p) b->size[r] = gal_cclen_(c, &a->size[r]);
                b->center[r] = gal_cclen_(c, &a->center[r]);
            }
            gal_stop *st = NEW(c->t, a->nstops + 1, gal_stop);
            for (i32 r = 0; r < a->nstops; r++) {
                st[r].color = gal_colorresolve_(&a->stops[r].c, s->color, c->dark);
                st[r].pos = gal_cclen_(c, &a->stops[r].pos);
            }
            b->stops = st;
            b->nstops = a->nstops;
        }
        *GAL_LISTP_(s, &gal_props_[prop], gal_image) = im;
        *GAL_LISTN_(s, &gal_props_[prop]) = n;
        break;
    }
    case GAL_PT_BGPOS: {
        gal_sval const *sp = (gal_sval const *)v->p;
        i32 n = (i32)v->num;
        gal_len *o = NEW(c->t, 2 * n, gal_len);
        for (i32 q = 0; q < 2 * n; q++) o[q] = gal_cclen_(c, &sp[q]);
        *GAL_LISTP_(s, &gal_props_[prop], gal_len) = o;
        *GAL_LISTN_(s, &gal_props_[prop]) = n;
        break;
    }
    case GAL_PT_BGSIZE: {
        gal_sbgsize const *sz = (gal_sbgsize const *)v->p;
        i32 n = (i32)v->num;
        gal_bgsize *o = NEW(c->t, n, gal_bgsize);
        for (i32 q = 0; q < n; q++) {
            o[q].kind = sz[q].kind;
            if (sz[q].kind == GAL_BGSIZE_LENGTHS) { o[q].w = gal_cclen_(c, &sz[q].w); o[q].h = gal_cclen_(c, &sz[q].h); }
        }
        *GAL_LISTP_(s, &gal_props_[prop], gal_bgsize) = o;
        *GAL_LISTN_(s, &gal_props_[prop]) = n;
        break;
    }
    case GAL_PT_CONTAIN: s->contain = (u8)v->num; break;
    case GAL_PT_FILTER: {
        gal_filterfn const **lp = prop == GAL_P_FILTER ? &s->filter : &s->backdrop_filter;
        i32 *np = prop == GAL_P_FILTER ? &s->nfilter : &s->nbackdrop_filter;
        if (v->kind == GAL_V_KW) { *lp = 0; *np = 0; break; }
        gal_sfilter const *sf = (gal_sfilter const *)v->p;
        i32 n = (i32)v->num;
        gal_filterfn *o = NEW(c->t, n, gal_filterfn);
        for (i32 q = 0; q < n; q++) {
            gal_sfilter const *f = &sf[q];
            o[q].kind = f->kind;
            o[q].v = f->v;
            if (f->kind == GAL_FILTER_BLUR) o[q].v = gal_cclenpx_(c, &f->len);
            if ((f->kind == GAL_FILTER_GRAYSCALE || f->kind == GAL_FILTER_INVERT || f->kind == GAL_FILTER_OPACITY ||
                 f->kind == GAL_FILTER_SEPIA) && o[q].v > 1) o[q].v = 1;
            if (f->kind == GAL_FILTER_DROP_SHADOW) {
                f32 len[3] = {0, 0, 0};
                for (i32 r = 0; r < f->sh.nlen && r < 3; r++) len[r] = gal_cclenpx_(c, &f->sh.len[r]);
                o[q].shadow.x = len[0]; o[q].shadow.y = len[1]; o[q].shadow.blur = len[2] < 0 ? 0 : len[2];
                o[q].shadow.color = f->sh.hascolor ? gal_colorresolve_(&f->sh.color, s->color, c->dark) : s->color;
            }
            o[q].url = f->url;
        }
        *lp = o;
        *np = n;
        break;
    }
    case GAL_PT_CLIPPATH: {
        if (v->kind == GAL_V_KW) { s->clip_path = 0; break; }
        gal_sclip const *sc = (gal_sclip const *)v->p;
        gal_clippath *o = NEW(c->t, 1, gal_clippath);
        o->kind = sc->kind; o->box = sc->box; o->evenodd = sc->evenodd;
        o->rkind[0] = sc->rkind[0]; o->rkind[1] = sc->rkind[1];
        o->url = sc->url;
        if (sc->kind == GAL_CLIP_INSET || sc->kind == GAL_CLIP_CIRCLE || sc->kind == GAL_CLIP_ELLIPSE) {
            for (i32 q = 0; q < 4; q++) if (sc->kind == GAL_CLIP_INSET || (q < 2 && sc->rkind[q] == GAL_SHAPER_LENGTH)) o->a[q] = gal_cclen_(c, &sc->a[q]);
            for (i32 q = 0; q < 4 && sc->kind == GAL_CLIP_INSET; q++) for (i32 r = 0; r < 2; r++) o->radius[q][r] = gal_cclen_(c, &sc->radius[q][r]);
            for (i32 q = 0; q < 2; q++) o->center[q] = gal_cclen_(c, &sc->center[q]);
        }
        if (sc->kind == GAL_CLIP_POLYGON) {
            gal_len *pt = NEW(c->t, 2 * sc->npts + 1, gal_len);
            for (i32 q = 0; q < 2 * sc->npts; q++) pt[q] = gal_cclen_(c, &sc->pts[q]);
            o->pts = pt;
            o->npts = sc->npts;
        }
        s->clip_path = o;
        break;
    }
    case GAL_PT_STRLIST: case GAL_PT_TIMELIST: case GAL_PT_ITERLIST: case GAL_PT_NAMELIST:
        *GAL_LISTP_(s, &gal_props_[prop], void) = v->p;
        *GAL_LISTN_(s, &gal_props_[prop]) = (i32)v->num;
        break;
    case GAL_PT_BGREPEAT: case GAL_PT_KWLIST:
        *GAL_LISTP_(s, &gal_props_[prop], u8) = (u8 const *)v->p;
        *GAL_LISTN_(s, &gal_props_[prop]) = (i32)v->num;
        break;
    case GAL_PT_SHADOW: {
        gal_shadow const **lp = prop == GAL_P_BOX_SHADOW ? &s->box_shadow : &s->text_shadow;
        i32 *np = prop == GAL_P_BOX_SHADOW ? &s->nbox_shadow : &s->ntext_shadow;
        if (v->kind == GAL_V_KW) { *lp = 0; *np = 0; break; }
        gal_sshadow const *ss = (gal_sshadow const *)v->p;
        i32 n = (i32)v->num;
        gal_shadow *o = NEW(c->t, n, gal_shadow);
        for (i32 q = 0; q < n; q++) {
            f32 len[4] = {0, 0, 0, 0};
            for (i32 r = 0; r < ss[q].nlen; r++) len[r] = gal_cclenpx_(c, &ss[q].len[r]);
            o[q].x = len[0]; o[q].y = len[1]; o[q].blur = len[2] < 0 ? 0 : len[2]; o[q].spread = len[3];
            o[q].inset = ss[q].inset;
            o[q].color = ss[q].hascolor ? gal_colorresolve_(&ss[q].color, s->color, c->dark) : s->color;
        }
        *lp = o;
        *np = n;
        break;
    }
    case GAL_PT_DECOLINE: s->text_decoration_line = (u8)v->kw; break;
    case GAL_PT_TRANSFORM: {
        if (v->kind == GAL_V_KW) { s->transform = 0; s->ntransform = 0; break; }
        gal_stfn const *sf = (gal_stfn const *)v->p;
        i32 n = (i32)v->num;
        gal_transformfn *o = NEW(c->t, n, gal_transformfn);
        for (i32 q = 0; q < n; q++) gal_cctfn_(c, &sf[q], &o[q]);
        s->transform = o;
        s->ntransform = n;
        break;
    }
    case GAL_PT_CLIPRECT: {
        if (v->kind == GAL_V_KW) { s->clip_auto = 0x10; break; }
        gal_sval const *sv = (gal_sval const *)v->p;
        s->clip_auto = 0;
        for (i32 q = 0; q < 4; q++) {
            if (sv[q].kind == GAL_V_KW) { s->clip_auto |= (u8)(1 << q); gal_zero_(&s->clip_rect[q], (iz)sizeof(gal_len)); }
            else s->clip_rect[q] = gal_cclen_(c, &sv[q]);
        }
        break;
    }
    case GAL_PT_POSITION: {
        gal_sval const *sv = (gal_sval const *)v->p;
        gal_len *o = (gal_len *)f;
        o[0] = gal_cclen_(c, &sv[0]);
        o[1] = gal_cclen_(c, &sv[1]);
        break;
    }
    case GAL_PT_TORIGIN: {
        gal_sval const *sv = (gal_sval const *)v->p;
        s->transform_origin[0] = gal_cclen_(c, &sv[0]);
        s->transform_origin[1] = gal_cclen_(c, &sv[1]);
        s->transform_origin_z = gal_cclenpx_(c, &sv[2]);
        break;
    }
    case GAL_PT_TRANSLATE: {
        if (v->kind == GAL_V_KW) { gal_zero_(s->translate, (iz)sizeof(s->translate)); s->translate[0].kind = GAL_L_NONE; s->translate[1].kind = GAL_L_LEN; s->translate_z = 0; break; }
        gal_sval const *sv = (gal_sval const *)v->p;
        s->translate[0] = gal_cclen_(c, &sv[0]);
        s->translate[1] = gal_cclen_(c, &sv[1]);
        s->translate_z = gal_cclenpx_(c, &sv[2]);
        break;
    }
    case GAL_PT_ROTATE: {
        gal_zero_(s->rotate, (iz)sizeof(s->rotate));
        if (v->kind == GAL_V_KW) break;
        f32 const *a = (f32 const *)v->p;
        for (i32 q = 0; q < 4; q++) s->rotate[q] = a[q];
        s->rotate[4] = 1;
        break;
    }
    case GAL_PT_SCALE: {
        gal_zero_(s->scale, (iz)sizeof(s->scale));
        if (v->kind == GAL_V_KW) break;
        f32 const *a = (f32 const *)v->p;
        for (i32 q = 0; q < 3; q++) s->scale[q] = a[q];
        s->scale[3] = 1;
        break;
    }
    }
}

// Apply a declaration (resolving pending var() values and CSS-wide
// keywords). Pending values are substituted, tokenized and parsed here.
static void gal_ccdecl_(gal_cc *c, gal_cvars *V, gal_customs const *inh, gal_decl const *dl, gal_decl const *revert)
{
    i32 prop = dl->prop;
    i32 wide = dl->wide;
    if (wide == GAL_W_REVERT || wide == GAL_W_REVERT_LAYER) {
        if (revert) { gal_ccdecl_(c, V, inh, revert, 0); return; }
        wide = GAL_W_UNSET;
    }
    if (wide == GAL_W_UNSET) wide = gal_props_[prop].inherited ? GAL_W_INHERIT : GAL_W_INITIAL;
    if (wide == GAL_W_INHERIT) { gal_copyprop_(c->s, c->parent, prop); return; }
    if (wide == GAL_W_INITIAL) { gal_copyprop_(c->s, c->init, prop); return; }
    if (!dl->pending) { gal_ccprop_(c, prop, &dl->v); return; }
    // substitute, then parse as the declared property (a shorthand is
    // parsed whole and this longhand picked from it)
    gal_raw const *r = (gal_raw const *)dl->v.p;
    gal_buf b = {0, 0, 0};
    b32 ok = gal_varsubst_(c, V, inh, r->ts, r->beg, r->end, &b, 0);
    if (ok) {
        gal_str text = {b.data ? b.data : "", b.len};
        gal_ctoks *ts = gal_ctokenize_(c->t, text, 0);
        gal_cssnode node;
        gal_zero_(&node, (iz)sizeof(node));
        node.kind = GAL_CN_DECL;
        node.name = r->name;
        node.pre = 0;
        node.npre = ts->n - 1;
        gal_declv o = {0, 0, 0};
        ok = 0;
        if (gal_parsedecl_(c->t, c->d->cx, ts, &node, &o)) {
            for (i32 q = 0; q < o.n; q++) {
                if (o.v[q].prop != prop || o.v[q].pending) continue;
                gal_decl d2 = o.v[q];
                gal_ccdecl_(c, V, inh, &d2, 0);
                ok = 1;
                break;
            }
        }
    }
    if (!ok) {
        // invalid at computed-value time: as unset
        if (gal_props_[prop].inherited) gal_copyprop_(c->s, c->parent, prop);
        else gal_copyprop_(c->s, c->init, prop);
    }
}

// ---- fixups after the cascade ----

static b32 gal_isinlinelevel_(i32 d)
{
    return d == GAL_DISPLAY_INLINE || d == GAL_DISPLAY_INLINE_BLOCK || d == GAL_DISPLAY_INLINE_FLEX ||
           d == GAL_DISPLAY_INLINE_GRID || d == GAL_DISPLAY_INLINE_TABLE || d == GAL_DISPLAY_INLINE_LIST_ITEM ||
           d == GAL_DISPLAY_RUBY || d == GAL_DISPLAY_RUBY_TEXT;
}

// Blockify a display value (CSS Display 3, 2.7).
static i32 gal_blockify_(i32 d)
{
    switch (d) {
    case GAL_DISPLAY_INLINE: case GAL_DISPLAY_INLINE_BLOCK: case GAL_DISPLAY_RUBY: case GAL_DISPLAY_RUBY_TEXT:
    case GAL_DISPLAY_TABLE_ROW_GROUP: case GAL_DISPLAY_TABLE_HEADER_GROUP: case GAL_DISPLAY_TABLE_FOOTER_GROUP:
    case GAL_DISPLAY_TABLE_ROW: case GAL_DISPLAY_TABLE_CELL: case GAL_DISPLAY_TABLE_COLUMN_GROUP:
    case GAL_DISPLAY_TABLE_COLUMN: case GAL_DISPLAY_TABLE_CAPTION:
        return GAL_DISPLAY_BLOCK;
    case GAL_DISPLAY_INLINE_FLEX: return GAL_DISPLAY_FLEX;
    case GAL_DISPLAY_INLINE_GRID: return GAL_DISPLAY_GRID;
    case GAL_DISPLAY_INLINE_TABLE: return GAL_DISPLAY_TABLE;
    case GAL_DISPLAY_INLINE_LIST_ITEM: return GAL_DISPLAY_LIST_ITEM;
    }
    return d;
}

static b32 gal_isflexgrid_(i32 d)
{
    return d == GAL_DISPLAY_FLEX || d == GAL_DISPLAY_INLINE_FLEX || d == GAL_DISPLAY_GRID || d == GAL_DISPLAY_INLINE_GRID;
}

// Borders snap like browsers: widths between 0 and 1 device pixel become
// one, others round down to whole device pixels.
static f32 gal_snapborder_(f32 w, f32 dpr)
{
    if (dpr <= 0) dpr = 1;
    if (w <= 0) return 0;
    f32 dw = w * dpr;
    if (dw < 1) return 1 / dpr;
    return (f32)gal_floor_(dw) / dpr;
}

static f32 gal_snapborder_(f32 w, f32 dpr);
static void gal_fixup_(gal_cc *c, b32 root, i32 parentdisplay, b32 pseudo)
{
    gal_cstyle *s = c->s;
    s->is_root = (u8)root;
    for (i32 q = 0; q < 4; q++) if (gal_iscurcolor_(s->border_color[q])) s->border_color[q] = s->color;
    if (gal_iscurcolor_(s->outline_color)) s->outline_color = s->color;
    if (gal_iscurcolor_(s->text_decoration_color)) s->text_decoration_color = s->color;
    if (s->outline_style == GAL_BORDERSTYLE_NONE || s->outline_style == GAL_BORDERSTYLE_HIDDEN) s->outline_width = 0;
    else s->outline_width = gal_snapborder_(s->outline_width, c->m->dpr);
    if (gal_iscurcolor_(s->column_rule_color)) s->column_rule_color = s->color;
    if (s->column_rule_style == GAL_BORDERSTYLE_NONE || s->column_rule_style == GAL_BORDERSTYLE_HIDDEN) s->column_rule_width = 0;
    else s->column_rule_width = gal_snapborder_(s->column_rule_width, c->m->dpr);
    // borders: none and hidden have zero width
    for (i32 q = 0; q < 4; q++) {
        if (s->border_style[q] == GAL_BORDERSTYLE_NONE || s->border_style[q] == GAL_BORDERSTYLE_HIDDEN) s->border_width[q] = 0;
        else s->border_width[q] = gal_snapborder_(s->border_width[q], c->m->dpr);
    }
    // tables never take -webkit-center/-left/-right (inherited from
    // <center> or align=): they reset to start, so their cells' text is not
    // centered (Blink's style adjuster)
    if ((s->text_align == GAL_TEXTALIGN_WEBKIT_CENTER || s->text_align == GAL_TEXTALIGN_WEBKIT_LEFT ||
         s->text_align == GAL_TEXTALIGN_WEBKIT_RIGHT) && c->node > 0 && c->node < c->d->nnodes) {
        gal_node const *nd = &c->d->nodes[c->node];
        if (nd->type == GAL_ELEMENT && nd->ns == GAL_NS_HTML && nd->name == GAL_A_table) s->text_align = GAL_TEXTALIGN_START;
    }
    // the legacy -webkit-box: vertical, it lays out as a flex column, and
    // with a line clamp as a block (Chromium)
    if (s->webkit_box && (s->display == GAL_DISPLAY_FLEX || s->display == GAL_DISPLAY_INLINE_FLEX) &&
        (s->box_orient == GAL_BOXORIENT_VERTICAL || s->box_orient == GAL_BOXORIENT_BLOCK_AXIS)) {
        if (s->line_clamp > 0) s->display = s->display == GAL_DISPLAY_FLEX ? GAL_DISPLAY_FLOW_ROOT : GAL_DISPLAY_INLINE_BLOCK;
        else s->flex_direction = GAL_FLEXDIR_COLUMN;
    }
    // display: position and float blockify; flex and grid items too
    i32 d = s->display;
    if (s->position == GAL_POSITION_ABSOLUTE || s->position == GAL_POSITION_FIXED) s->float_ = GAL_FLOAT_NONE;
    if (s->float_ == GAL_FLOAT_INLINE_START) s->float_ = s->direction == GAL_DIRECTION_RTL ? GAL_FLOAT_RIGHT : GAL_FLOAT_LEFT;
    if (s->float_ == GAL_FLOAT_INLINE_END) s->float_ = s->direction == GAL_DIRECTION_RTL ? GAL_FLOAT_LEFT : GAL_FLOAT_RIGHT;
    if (s->clear == GAL_CLEAR_INLINE_START) s->clear = s->direction == GAL_DIRECTION_RTL ? GAL_CLEAR_RIGHT : GAL_CLEAR_LEFT;
    if (s->clear == GAL_CLEAR_INLINE_END) s->clear = s->direction == GAL_DIRECTION_RTL ? GAL_CLEAR_LEFT : GAL_CLEAR_RIGHT;
    if (d != GAL_DISPLAY_NONE) {
        b32 b = root || s->position == GAL_POSITION_ABSOLUTE || s->position == GAL_POSITION_FIXED ||
                s->float_ != GAL_FLOAT_NONE || (!pseudo && gal_isflexgrid_(parentdisplay));
        if (b && d < GAL_DISPLAY_CUSTOM) {
            i32 nd = gal_blockify_(d);
            if (root && nd == GAL_DISPLAY_CONTENTS) nd = GAL_DISPLAY_BLOCK;
            if (root && nd == GAL_DISPLAY_LIST_ITEM) nd = GAL_DISPLAY_BLOCK;
            s->blockified = (u8)(nd != d);
            s->display = (u8)nd;
        }
    }
    // overflow: visible and clip pair only with each other
    b32 vx = s->overflow_x == GAL_OVERFLOW_VISIBLE || s->overflow_x == GAL_OVERFLOW_CLIP;
    b32 vy = s->overflow_y == GAL_OVERFLOW_VISIBLE || s->overflow_y == GAL_OVERFLOW_CLIP;
    if (vx != vy) {
        if (vx) s->overflow_x = s->overflow_x == GAL_OVERFLOW_VISIBLE ? GAL_OVERFLOW_AUTO : GAL_OVERFLOW_HIDDEN;
        else s->overflow_y = s->overflow_y == GAL_OVERFLOW_VISIBLE ? GAL_OVERFLOW_AUTO : GAL_OVERFLOW_HIDDEN;
    }
    // line-height as a number follows the final font size
    if (s->line_height_isnum) s->line_height.px = s->line_height_num * s->font_size;
    // the font handle
    gal_cstyle const *p = c->parent;
    b32 same = !root && p->font_family == s->font_family && p->nfont_family == s->nfont_family &&
               p->font_weight == s->font_weight && p->font_style == s->font_style && p->font_stretch == s->font_stretch;
    if (same) s->font = p->font;
    else if (c->d->cx->host.font) {
        gal_fontreq fr;
        fr.families = s->font_family;
        fr.nfamilies = s->nfont_family;
        fr.weight = s->font_weight;
        fr.style = s->font_style;
        fr.stretch = s->font_stretch;
        s->font = c->d->cx->host.font(c->d->cx->host.ctx, &fr);
    }
    // text decorations in effect: the parent's, unless this box does not
    // take them (atomic inlines, floats, absolutely positioned boxes),
    // and its own
    {
        i32 d = s->display;
        b32 atomic = d == GAL_DISPLAY_INLINE_BLOCK || d == GAL_DISPLAY_INLINE_FLEX || d == GAL_DISPLAY_INLINE_GRID ||
                     d == GAL_DISPLAY_INLINE_TABLE;
        b32 oof = s->float_ != GAL_FLOAT_NONE || s->position == GAL_POSITION_ABSOLUTE || s->position == GAL_POSITION_FIXED;
        gal_decoration const *pl = 0;
        i32 pn = 0;
        if (!root && !atomic && !oof) { pl = p->decorations; pn = p->ndecorations; }
        if (s->text_decoration_line && pn < 64) {
            gal_decoration *v = NEW(c->t, pn + 1, gal_decoration);
            for (i32 q = 0; q < pn; q++) v[q] = pl[q];
            gal_decoration *dn = &v[pn];
            dn->line = s->text_decoration_line;
            dn->style = s->text_decoration_style;
            dn->color = s->text_decoration_color;
            dn->thickness = s->text_decoration_thickness.kind == GAL_L_LEN ?
                (s->text_decoration_thickness.px + s->text_decoration_thickness.pct * s->font_size / 100) : -1;
            dn->node = c->node;
            s->decorations = v;
            s->ndecorations = pn + 1;
        } else {
            s->decorations = pl;
            s->ndecorations = pn;
        }
    }
    (void)gal_isinlinelevel_;
}

// ---- registered custom properties ----

static void gal_outlen_(gal_out *o, gal_len const *l);
static void gal_outcolor_(gal_out *o, gal_color c);

// Compute a registered property's value text for its syntax; 0 when it
// does not match (the caller then uses the initial value).
static b32 gal_typedvalue_(gal_cc *c, gal_str syntax, gal_str text, gal_buf *out)
{
    gal_t *t = c->t;
    gal_str sx = gal_trim_(syntax);
    if (sx.len == 1 && sx.data[0] == '*') { gal_bputs_(t, out, gal_trim_(text)); return 1; }
    gal_ctoks *ts = gal_ctokenize_(t, text, 0);
    // alternatives separated by |
    iz a = 0;
    while (a <= sx.len) {
        iz e = a;
        while (e < sx.len && sx.data[e] != '|') e++;
        gal_str alt = gal_trim_((gal_str){sx.data + a, e - a});
        a = e + 1;
        i32 mult = 0;   // 1: space list, 2: comma list
        if (alt.len && alt.data[alt.len - 1] == '+') { mult = 1; alt.len--; }
        else if (alt.len && alt.data[alt.len - 1] == '#') { mult = 2; alt.len--; }
        gal_vp p;
        gal_zero_(&p, (iz)sizeof(p));
        p.t = t;
        p.cx = c->d->cx;
        p.ts = ts;
        p.end = ts->n - 1;
        gal_buf o = {0, 0, 0};
        b32 ok = 1, first = 1;
        while (ok && !gal_vdone_(&p)) {
            if (!first) {
                if (!mult) { ok = 0; break; }
                if (mult == 2) {
                    gal_ctok const *k = gal_vpeek_(&p);
                    if (!k || k->type != GAL_T_COMMA) { ok = 0; break; }
                    p.i++;
                    gal_bputs_(t, &o, S(", "));
                } else gal_bputc_(t, &o, ' ');
            }
            first = 0;
            gal_ctok const *k = gal_vpeek_(&p);
            if (gal_streq_(alt, S("<length>")) || gal_streq_(alt, S("<length-percentage>"))) {
                gal_sval v;
                b32 lp = alt.len > 8;
                if (!gal_plp_(&p, lp ? 0 : GAL_F_NOPCT, &v) || v.kind == GAL_V_KW) { ok = 0; break; }
                gal_len l = gal_cclen_(c, &v);
                gal_out tmp;
                char buf[64];
                tmp.buf = buf; tmp.cap = sizeof buf; tmp.len = 0;
                gal_outlen_(&tmp, &l);
                gal_bput_(t, &o, buf, tmp.len < (iz)sizeof buf ? tmp.len : (iz)sizeof buf);
            } else if (gal_streq_(alt, S("<number>")) || gal_streq_(alt, S("<integer>"))) {
                f64 v;
                if (!gal_pnum_(&p, 0, alt.len == 9, &v)) { ok = 0; break; }
                gal_bputnum_(t, &o, v, 6);
            } else if (gal_streq_(alt, S("<percentage>"))) {
                if (!k || k->type != GAL_T_PERCENTAGE) { ok = 0; break; }
                gal_bputnum_(t, &o, k->num, 6);
                gal_bputc_(t, &o, '%');
                p.i++;
            } else if (gal_streq_(alt, S("<color>"))) {
                gal_scolor sc;
                if (!gal_vcolor_(&p, &sc, c->dark)) { ok = 0; break; }
                gal_color col = gal_colorresolve_(&sc, c->s->color, c->dark);
                char buf[64];
                gal_out tmp;
                tmp.buf = buf; tmp.cap = sizeof buf; tmp.len = 0;
                gal_outcolor_(&tmp, col);
                gal_bput_(t, &o, buf, tmp.len < (iz)sizeof buf ? tmp.len : (iz)sizeof buf);
            } else if (gal_streq_(alt, S("<angle>")) || gal_streq_(alt, S("<time>")) || gal_streq_(alt, S("<resolution>"))) {
                i32 want = alt.data[1] == 'a' ? GAL_TY_ANGLE : alt.data[1] == 't' ? GAL_TY_TIME : GAL_TY_RES;
                f64 v;
                if (k && k->type == GAL_T_DIMENSION) {
                    i32 u = gal_unitfind_(k->s);
                    if (u < 0 || gal_units_[u].type != want) { ok = 0; break; }
                    v = gal_tocanon_(k->num, u, 0);
                    p.i++;
                } else if (k && k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
                    gal_calc *cc = gal_calcparse_(&p, want, -1);
                    if (!cc) { ok = 0; break; }
                    v = gal_calceval_(cc, 0, 0);
                } else { ok = 0; break; }
                gal_bputnum_(t, &o, v, 6);
                gal_bputs_(t, &o, want == GAL_TY_ANGLE ? S("deg") : want == GAL_TY_TIME ? S("s") : S("dppx"));
            } else if (gal_streq_(alt, S("<custom-ident>"))) {
                if (!k || k->type != GAL_T_IDENT) { ok = 0; break; }
                gal_bputs_(t, &o, k->s);
                p.i++;
            } else if (gal_streq_(alt, S("<string>"))) {
                if (!k || k->type != GAL_T_STRING) { ok = 0; break; }
                gal_bputc_(t, &o, '"');
                gal_bputs_(t, &o, k->s);
                gal_bputc_(t, &o, '"');
                p.i++;
            } else if (gal_streq_(alt, S("<url>"))) {
                if (!k || k->type != GAL_T_URL) { ok = 0; break; }
                gal_bputs_(t, &o, S("url(\""));
                gal_bputs_(t, &o, k->s);
                gal_bputs_(t, &o, S("\")"));
                p.i++;
            } else if (alt.len && alt.data[0] != '<') {
                // a literal identifier
                if (!k || k->type != GAL_T_IDENT || !gal_streq_(k->s, alt)) { ok = 0; break; }
                gal_bputs_(t, &o, alt);
                p.i++;
            } else { ok = 0; break; }
        }
        if (ok && !first) { gal_bputs_(t, out, (gal_str){o.data, o.len}); return 1; }
        if (e >= sx.len) break;
    }
    return 0;
}
