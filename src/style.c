// ----------------------------------------------------------------------
// Style: sheets, the cascade, computing every element
// ----------------------------------------------------------------------

// The user-agent style sheet (HTML's rendering section, with the values
// Chromium uses where they differ). Physical properties throughout, as
// the logical ones map to them for horizontal-tb, ltr.
static char const *const gal_uacss_[] = {
    "html, address, blockquote, body, center, dialog, div, figure, figcaption, footer, form,"
    " header, hr, legend, listing, main, p, plaintext, pre, search, xmp, article, aside,"
    " h1, h2, h3, h4, h5, h6, hgroup, nav, section, dir, dd, dl, dt, menu, ol, ul,"
    " details, summary, fieldset, optgroup, frameset, frame { display: block }\n"
    "area, base, basefont, datalist, head, link, meta, noembed, noframes, param, rp, script,"
    " style, template, title, source, track { display: none }\n"
    "[hidden]:not([hidden=until-found i]):not(embed) { display: none }\n"
    "embed[hidden] { display: inline; height: 0; width: 0 }\n"
    "input[type=hidden i] { display: none !important }\n"
    "body { margin: 8px }\n"
    "p, blockquote, figure, listing, plaintext, pre, xmp, dl, dir, menu, ol, ul"
    " { margin-top: 1em; margin-bottom: 1em }\n"
    "blockquote, figure { margin-left: 40px; margin-right: 40px }\n"
    "li { display: list-item; text-align: match-parent }\n"
    ":is(dir, dl, menu, ol, ul) :is(dir, dl, menu, ol, ul) { margin-top: 0; margin-bottom: 0 }\n"
    "dd { margin-left: 40px }\n"
    "dir, menu, ol, ul { padding-left: 40px }\n"
    "ol { list-style-type: decimal }\n"
    "dir, menu, ul { list-style-type: disc }\n"
    ":is(dir, menu, ol, ul) :is(dir, menu, ul) { list-style-type: circle }\n"
    ":is(dir, menu, ol, ul) :is(dir, menu, ol, ul) :is(dir, menu, ul) { list-style-type: square }\n"
    "table { display: table; box-sizing: border-box; border-spacing: 2px;"
    " border-collapse: separate; text-indent: initial; border-color: gray }\n"
    "caption { display: table-caption; text-align: center }\n"
    "colgroup { display: table-column-group } col { display: table-column }\n"
    "thead { display: table-header-group; vertical-align: middle; border-color: inherit }\n"
    "tbody { display: table-row-group; vertical-align: middle; border-color: inherit }\n"
    "tfoot { display: table-footer-group; vertical-align: middle; border-color: inherit }\n"
    "tr { display: table-row; vertical-align: inherit; border-color: inherit }\n"
    "td, th { display: table-cell; vertical-align: inherit; padding: 1px }\n"
    "th { font-weight: bold; text-align: center }\n"   // Blink: -internal-center, which leaves blocks alone
    "h1 { font-size: 2em; margin-top: 0.67em; margin-bottom: 0.67em; font-weight: bold }\n"
    "h2 { font-size: 1.5em; margin-top: 0.83em; margin-bottom: 0.83em; font-weight: bold }\n"
    "h3 { font-size: 1.17em; margin-top: 1em; margin-bottom: 1em; font-weight: bold }\n"
    "h4 { font-size: 1em; margin-top: 1.33em; margin-bottom: 1.33em; font-weight: bold }\n"
    "h5 { font-size: 0.83em; margin-top: 1.67em; margin-bottom: 1.67em; font-weight: bold }\n"
    "h6 { font-size: 0.67em; margin-top: 2.33em; margin-bottom: 2.33em; font-weight: bold }\n"
    "hr { color: gray; border-style: inset; border-width: 1px; margin: 0.5em auto; overflow: hidden }\n"
    "pre, listing, xmp, plaintext { font-family: monospace; white-space: pre }\n"
    "textarea { white-space: pre-wrap }\n",
    "b, strong { font-weight: bolder }\n"
    "i, cite, em, var, dfn, address { font-style: italic }\n"
    "code, kbd, samp, tt { font-family: monospace }\n"
    "big { font-size: larger } small { font-size: smaller }\n"
    "sub { vertical-align: sub; font-size: smaller }\n"
    "sup { vertical-align: super; font-size: smaller }\n"
    "center { text-align: -webkit-center }\n"
    "a:any-link { color: #0000ee; text-decoration: underline; cursor: pointer }\n"
    "mark { background-color: yellow; color: black }\n"
    // quirks mode (Chromium's quirks.css): tables do not inherit text styles
    "table:-internal-quirks { white-space: normal; line-height: normal; font-weight: normal;"
    " font-size: medium; font-style: normal; text-align: start }\n"
    "form:-internal-quirks { margin-bottom: 1em }\n"
    "img[align=left i]:-internal-quirks { margin-right: 3px }\n"
    "img[align=right i]:-internal-quirks { margin-left: 3px }\n"
    "input:not([type=image i]):-internal-quirks, textarea:-internal-quirks { box-sizing: border-box }\n"
    "nobr { white-space: nowrap }\n"
    "marquee { display: inline-block; width: -webkit-fill-available; overflow: hidden;"
    " text-align: initial; white-space: nowrap }\n"
    "marquee:is([direction=up i], [direction=down i]) { overflow-x: visible; white-space: normal }\n"
    // popovers: never open with scripts off
    "[popover] { position: fixed; top: 0; right: 0; bottom: 0; left: 0; width: fit-content;"
    " height: fit-content; margin: auto; border: solid; padding: 0.25em; overflow: auto;"
    " color: CanvasText; background-color: Canvas }\n"
    "[popover]:not(:popover-open):not(dialog[open]) { display: none }\n"
    "dialog:popover-open { display: block }\n"
    "audio:not([controls]) { display: none !important }\n"
    "u, ins { text-decoration: underline } s, strike, del { text-decoration: line-through }\n"
    "abbr[title], acronym[title] { text-decoration: underline dotted }\n"
    "ruby { display: ruby } rt { display: ruby-text }\n"
    "q::before { content: open-quote } q::after { content: close-quote }\n"
    "iframe { border: 2px inset }\n"
    "video { object-fit: contain }\n"
    "fieldset { margin-left: 2px; margin-right: 2px; padding: 0.35em 0.75em 0.625em;"
    " border: 2px groove ThreeDFace; min-width: min-content }\n"
    "legend { padding-left: 2px; padding-right: 2px }\n"
    "details > summary:first-of-type { display: list-item; list-style: disclosure-closed inside }\n"
    "details[open] > summary:first-of-type { list-style-type: disclosure-open }\n"
    "dialog:not([open]) { display: none }\n"
    "dialog { position: absolute; left: 0; right: 0; width: fit-content; height: fit-content;"
    " margin: auto; border: solid; padding: 1em; background-color: Canvas; color: CanvasText }\n"
    "input, select, button, textarea, meter, progress { display: inline-block }\n"
    "input, select, button, textarea { font: 13.333333px sans-serif; letter-spacing: normal;"
    " word-spacing: normal; text-transform: none; text-indent: 0; text-shadow: none }\n"
    "button { padding: 1px 6px; border: 2px outset ButtonBorder; text-align: center;"
    " background-color: ButtonFace; color: ButtonText }\n"
    "input { padding: 1px 2px; border: 2px inset; background-color: Field; color: FieldText }\n"
    "input[type=submit i], input[type=reset i], input[type=button i] { padding: 1px 6px;"
    " border: 2px outset ButtonBorder; background-color: ButtonFace; color: ButtonText; text-align: center }\n"
    "textarea { font-family: monospace }\n"
    "select { background-color: Field; color: FieldText }\n"
    "textarea { background-color: Field; color: FieldText }\n"
    "input[type=checkbox i], input[type=radio i] { margin: 3px 3px 3px 4px; padding: 0; border: 0 }\n"
    "input[type=radio i] { margin: 3px 3px 0 5px }\n"
    "input[type=range i] { margin: 2px; padding: 0; border: 0; background-color: transparent }\n"
    "input[type=color i] { width: 50px; height: 27px; padding: 1px 2px; border: 1px solid ButtonBorder;"
    " background-color: ButtonFace }\n"
    "input[type=file i] { padding: 0; border: 0; background-color: transparent }\n"
    "select:is([multiple], [size]):not([size='0'], [size='1']) { vertical-align: text-bottom }\n"
    // Chromium sizes these by their border box
    "button, input:is([type=submit i], [type=reset i], [type=button i], [type=search i], [type=checkbox i],"
    " [type=radio i], [type=color i], [type=range i], [type=file i]), select { box-sizing: border-box }\n"
    "select { border: 1px solid }\n"
    "textarea { padding: 2px; border: 1px solid }\n"
    "option { display: block; padding: 0 2px 1px; white-space: nowrap }\n"
    "img, video, canvas, iframe, embed, object, svg { overflow: clip }\n"
    "slot { display: contents }\n"
    "::marker { unicode-bidi: isolate; white-space: pre; text-transform: none }\n",
};

// A condition on rules (@media, @supports and the like), evaluated per
// gal_style call; conditions nest through parent.
// GAL_COND_CONTAINER (@container) holds per element: rules under one are
// active (3) for the cascade to check element by element.
enum { GAL_COND_MEDIA, GAL_COND_FIXED, GAL_COND_CONTAINER };
typedef struct {
    i32 parent;
    u8  kind;
    u8  value;           // GAL_COND_FIXED: the result
    gal_ctoks const *ts;
    i32 beg, end;        // the media query list (container: the prelude)
} gal_cond;

// A cascade layer: a tree of names, in order of first appearance.
typedef struct {
    i32 parent;
    gal_str name;        // last component (empty: anonymous)
    i32 rank;            // computed: lower ranks lose (for normal declarations)
} gal_layer;

typedef struct {
    gal_sels const *S;
    i32 list;
    gal_decl *d; i32 nd;
    i32 cond;
    i32 layer;
    u8  origin;
    u8  hasimp, hasnorm;
    u8  pad;
    gal_str src;         // sheet URL (diagnostics)
} gal_rule;

// Rules compiled from a set of sheets: the context's UA sheet, or a
// document's sheets.
typedef struct gal_ruleset_ {
    gal_sels   S;
    gal_rule  *r;  i32 nr, cr;
    gal_cond  *c;  i32 nc, cc;
    gal_layer *l;  i32 nl, cl;
    gal_extprop *props; i32 nprops, cprops;   // @property rules
    gal_fontface *ff; i32 *ffcond; i32 nff, cff, cffc;   // @font-face rules and their conditions
    struct gal_kfrule_ *kfr; i32 nkfr, ckfr;             // @keyframes rules
    struct gal_kfblock_ *kfb; i32 nkfb, ckfb;            // their keyframe blocks
} gal_ruleset;
// @keyframes name { offsets { declarations } ... }
typedef struct gal_kfrule_ { gal_str name; i32 cond, b0, nb; } gal_kfrule;
typedef struct gal_kfblock_ { f32 *offs; i32 noffs; gal_decl *d; i32 nd; } gal_kfblock;

// A style sheet of a document, before compiling.
typedef struct {
    gal_str css, url;
    gal_str media;       // a media attribute (<style media>, <link media>), or null
    u8 origin;
    i32 depth;           // @import depth
    i32 cond;            // condition the import was under
    i32 layer;           // layer the import was put in
    i32 scope;           // the shadow root (template node) it is in, 0 for the document
} gal_sheetsrc;

// ---- media queries ----

typedef struct {
    gal_media const *m;
    gal_ctoks const *ts;
    i32 depth;
    gal_t *t;            // for calc() (scratch allocations)
} gal_mq;

// A value in a media feature: a length (px), a number, a ratio, a
// resolution (dppx) or an identifier. Returns its kind: 1 number/length,
// 2 ident, 0 invalid. Advances *i.
static i32 gal_mqval_(gal_mq *q, i32 *i, i32 end, f64 *v, gal_str *id)
{
    gal_ctok const *T = q->ts->t;
    while (*i < end && T[*i].type == GAL_T_WS) (*i)++;
    if (*i >= end) return 0;
    gal_ctok const *k = &T[*i];
    if (k->type == GAL_T_IDENT) { *id = k->s; (*i)++; return 2; }
    if (k->type == GAL_T_NUMBER) {
        *v = k->num;
        (*i)++;
        // a ratio: n / m
        i32 j = *i;
        while (j < end && T[j].type == GAL_T_WS) j++;
        if (j < end && gal_vdelim_(&T[j], '/')) {
            j++;
            while (j < end && T[j].type == GAL_T_WS) j++;
            if (j < end && T[j].type == GAL_T_NUMBER) {
                *v = T[j].num ? *v / T[j].num : 0;
                *i = j + 1;
            }
        }
        return 1;
    }
    if (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        // calc() and friends: lengths (em and rem as the initial font
        // size, viewport units from the media), or numbers
        gal_vp p;
        gal_zero_(&p, (iz)sizeof(p));
        p.t = q->t;
        p.cx = q->t ? q->t->cx : 0;
        p.ts = q->ts;
        p.i = *i;
        p.end = end;
        gal_calc *c = q->t ? gal_calcparse_(&p, GAL_TY_LENGTH, -1) : 0;
        b32 len = c != 0;
        if (!c && q->t) { p.i = *i; c = gal_calcparse_(&p, GAL_TY_N, -1); }
        if (!c && q->t) { p.i = *i; c = gal_calcparse_(&p, GAL_TY_RES, -1); }
        if (!c) return 0;
        gal_ureso u;
        gal_zero_(&u, (iz)sizeof(u));
        f64 fs = q->m->font_size > 0 ? q->m->font_size : 16;
        u.rel[GAL_REL_EM] = u.rel[GAL_REL_REM] = u.rel[GAL_REL_LH] = u.rel[GAL_REL_RLH] = fs;
        u.rel[GAL_REL_EX] = u.rel[GAL_REL_CH] = u.rel[GAL_REL_REX] = u.rel[GAL_REL_RCH] = fs * 0.5;
        u.rel[GAL_REL_CAP] = u.rel[GAL_REL_RCAP] = u.rel[GAL_REL_IC] = u.rel[GAL_REL_RIC] = fs;
        u.rel[GAL_REL_VW] = u.rel[GAL_REL_VI] = q->m->width / 100;
        u.rel[GAL_REL_VH] = u.rel[GAL_REL_VB] = q->m->height / 100;
        f64 mn = q->m->width < q->m->height ? q->m->width : q->m->height, mx = q->m->width + q->m->height - mn;
        u.rel[GAL_REL_VMIN] = mn / 100;
        u.rel[GAL_REL_VMAX] = mx / 100;
        *v = gal_calceval_(c, &u, 0);
        (void)len;
        *i = p.i;
        return 1;
    }
    if (k->type == GAL_T_DIMENSION) {
        i32 u = gal_unitfind_(k->s);
        if (u < 0) return 0;
        f64 x = k->num;
        if (gal_units_[u].type == GAL_TY_LENGTH) {
            f64 fs = q->m->font_size > 0 ? q->m->font_size : 16;
            if (u == GAL_U_EM || u == GAL_U_REM) x *= fs;
            else if (u == GAL_U_EX || u == GAL_U_CH) x *= fs * 0.5;
            else if (gal_units_[u].rel == GAL_REL_VW) x *= q->m->width / 100;
            else if (gal_units_[u].rel == GAL_REL_VH) x *= q->m->height / 100;
            else x = gal_tocanon_(x, u, 0);
        } else x = gal_tocanon_(x, u, 0);
        *v = x;
        (*i)++;
        return 1;
    }
    return 0;
}

// Evaluate a feature's value against a comparison: op 0 '=', 1 '<', 2
// '<=', 3 '>', 4 '>='.
static b32 gal_mqcmp_(f64 a, i32 op, f64 b)
{
    f64 eps = 1e-9;
    switch (op) {
    case 0: return a > b - eps && a < b + eps;
    case 1: return a < b - eps;
    case 2: return a <= b + eps;
    case 3: return a > b + eps;
    case 4: return a >= b - eps;
    }
    return 0;
}

// The numeric value of a feature (and whether it is one).
static b32 gal_mqfeature_(gal_mq *q, gal_str name, f64 *v, gal_str *idv, b32 *isid)
{
    gal_media const *m = q->m;
    *isid = 0;
    if (gal_strieq_(name, S("width")) || gal_strieq_(name, S("device-width"))) { *v = m->width; return 1; }
    if (gal_strieq_(name, S("height")) || gal_strieq_(name, S("device-height"))) { *v = m->height; return 1; }
    // container queries' logical sizes (horizontal writing)
    if (gal_strieq_(name, S("inline-size"))) { *v = m->width; return 1; }
    if (gal_strieq_(name, S("block-size"))) { *v = m->height; return 1; }
    if (gal_strieq_(name, S("aspect-ratio")) || gal_strieq_(name, S("device-aspect-ratio"))) { *v = m->height ? m->width / m->height : 0; return 1; }
    if (gal_strieq_(name, S("resolution"))) { *v = m->dpr > 0 ? m->dpr : 1; return 1; }
    if (gal_strieq_(name, S("-webkit-device-pixel-ratio"))) { *v = m->dpr > 0 ? m->dpr : 1; return 1; }
    if (gal_strieq_(name, S("color"))) { *v = m->color; return 1; }
    if (gal_strieq_(name, S("monochrome"))) { *v = m->color ? 0 : 1; return 1; }
    if (gal_strieq_(name, S("color-index")) || gal_strieq_(name, S("grid"))) { *v = 0; return 1; }
    *isid = 1;
    if (gal_strieq_(name, S("orientation"))) { *idv = m->height >= m->width ? S("portrait") : S("landscape"); return 1; }
    if (gal_strieq_(name, S("prefers-color-scheme"))) { *idv = m->dark ? S("dark") : S("light"); return 1; }
    if (gal_strieq_(name, S("prefers-reduced-motion"))) { *idv = m->reduced_motion ? S("reduce") : S("no-preference"); return 1; }
    if (gal_strieq_(name, S("hover")) || gal_strieq_(name, S("any-hover"))) { *idv = m->hover ? S("hover") : S("none"); return 1; }
    if (gal_strieq_(name, S("pointer")) || gal_strieq_(name, S("any-pointer"))) {
        *idv = m->pointer == 2 ? S("fine") : m->pointer == 1 ? S("coarse") : S("none");
        return 1;
    }
    if (gal_strieq_(name, S("scripting"))) { *idv = S("none"); return 1; }
    if (gal_strieq_(name, S("update"))) { *idv = m->type == GAL_MEDIA_PRINT ? S("none") : S("fast"); return 1; }
    if (gal_strieq_(name, S("display-mode"))) { *idv = S("browser"); return 1; }
    if (gal_strieq_(name, S("forced-colors")) || gal_strieq_(name, S("inverted-colors"))) { *idv = S("none"); return 1; }
    if (gal_strieq_(name, S("prefers-contrast")) || gal_strieq_(name, S("prefers-reduced-transparency")) ||
        gal_strieq_(name, S("prefers-reduced-data"))) { *idv = S("no-preference"); return 1; }
    if (gal_strieq_(name, S("dynamic-range")) || gal_strieq_(name, S("video-dynamic-range"))) { *idv = S("standard"); return 1; }
    if (gal_strieq_(name, S("color-gamut"))) { *idv = S("srgb"); return 1; }
    if (gal_strieq_(name, S("overflow-block"))) { *idv = m->type == GAL_MEDIA_PRINT ? S("paged") : S("scroll"); return 1; }
    if (gal_strieq_(name, S("overflow-inline"))) { *idv = S("scroll"); return 1; }
    return 0;
}

// A comparison operator token at *i: returns its op (see gal_mqcmp_), -1.
static i32 gal_mqop_(gal_ctok const *T, i32 *i, i32 end)
{
    while (*i < end && T[*i].type == GAL_T_WS) (*i)++;
    if (*i >= end || T[*i].type != GAL_T_DELIM) return -1;
    char c = T[*i].s.data[0];
    if (c != '<' && c != '>' && c != '=') return -1;
    (*i)++;
    if (c == '=') return 0;
    if (*i < end && gal_vdelim_(&T[*i], '=')) { (*i)++; return c == '<' ? 2 : 4; }
    return c == '<' ? 1 : 3;
}

static i32 gal_mqflip_(i32 op) { return op == 1 ? 3 : op == 2 ? 4 : op == 3 ? 1 : op == 4 ? 2 : 0; }

// One feature in parens: [beg, end) is the inside. 1 true, 0 false
// (unknown features are false).
static b32 gal_mqparen_(gal_mq *q, i32 beg, i32 end)
{
    gal_ctok const *T = q->ts->t;
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    if (i >= end) return 0;
    // (feature), (feature: value), (min-/max-feature: value)
    if (T[i].type == GAL_T_IDENT) {
        i32 j = i + 1;
        while (j < end && T[j].type == GAL_T_WS) j++;
        if (j >= end || T[j].type == GAL_T_COLON) {
            gal_str name = T[i].s;
            i32 mm = 0;
            if (name.len > 4 && gal_strieq_((gal_str){name.data, 4}, S("min-"))) { mm = 4; name.data += 4; name.len -= 4; }
            else if (name.len > 4 && gal_strieq_((gal_str){name.data, 4}, S("max-"))) { mm = 2; name.data += 4; name.len -= 4; }
            f64 fv;
            gal_str fid = {0, 0};
            b32 isid;
            if (!gal_mqfeature_(q, name, &fv, &fid, &isid)) return 0;
            if (j >= end) {   // boolean context
                if (mm) return 0;
                if (isid) return !gal_strieq_(fid, S("none")) && !gal_strieq_(fid, S("no-preference"));
                return fv != 0;
            }
            j++;
            f64 v;
            gal_str id = {0, 0};
            i32 k = gal_mqval_(q, &j, end, &v, &id);
            while (j < end && T[j].type == GAL_T_WS) j++;
            if (!k || j < end) return 0;
            if (isid) return k == 2 && !mm && gal_strieq_(fid, id);
            if (k != 1) return 0;
            return gal_mqcmp_(fv, mm == 4 ? 4 : mm == 2 ? 2 : 0, v);
        }
    }
    // range forms: (feature op value), (value op feature), (v op feature op v)
    {
        i32 j = i;
        f64 a = 0, b = 0;
        gal_str ida = {0, 0}, idb = {0, 0};
        i32 ka = gal_mqval_(q, &j, end, &a, &ida);
        i32 op1 = gal_mqop_(T, &j, end);
        if (!ka || op1 < 0) return 0;
        i32 kb = gal_mqval_(q, &j, end, &b, &idb);
        if (!kb) return 0;
        f64 fv;
        gal_str fid;
        b32 isid;
        while (j < end && T[j].type == GAL_T_WS) j++;
        if (j >= end) {
            if (ka == 2 && kb == 1) {
                if (!gal_mqfeature_(q, ida, &fv, &fid, &isid) || isid) return 0;
                return gal_mqcmp_(fv, op1, b);
            }
            if (ka == 1 && kb == 2) {
                if (!gal_mqfeature_(q, idb, &fv, &fid, &isid) || isid) return 0;
                return gal_mqcmp_(fv, gal_mqflip_(op1), a);
            }
            return 0;
        }
        i32 op2 = gal_mqop_(T, &j, end);
        f64 c;
        gal_str idc;
        i32 kc = gal_mqval_(q, &j, end, &c, &idc);
        while (j < end && T[j].type == GAL_T_WS) j++;
        if (op2 < 0 || kc != 1 || ka != 1 || kb != 2 || j < end) return 0;
        if (!gal_mqfeature_(q, idb, &fv, &fid, &isid) || isid) return 0;
        return gal_mqcmp_(a, op1, fv) && gal_mqcmp_(fv, op2, c);
    }
}

// A condition: [not] (x) [and|or (x)]*, with nesting; [beg, end).
static b32 gal_mqcond_(gal_mq *q, i32 beg, i32 end, b32 *ok)
{
    gal_ctok const *T = q->ts->t;
    if (++q->depth > GAL_MAX_CSS_DEPTH) { *ok = 0; return 0; }
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    b32 neg = 0;
    if (i < end && gal_vident_(&T[i], "not")) { neg = 1; i++; }
    b32 result = 0, first = 1;
    i32 mode = 0;   // 1 and, 2 or
    for (;;) {
        while (i < end && T[i].type == GAL_T_WS) i++;
        if (i >= end) break;
        if (!first) {
            i32 m = gal_vident_(&T[i], "and") ? 1 : gal_vident_(&T[i], "or") ? 2 : 0;
            if (!m || (mode && m != mode)) { *ok = 0; break; }
            mode = m;
            i++;
            while (i < end && T[i].type == GAL_T_WS) i++;
            if (i >= end) { *ok = 0; break; }
        }
        b32 v;
        if (T[i].type == GAL_T_LPAREN) {
            i32 close = T[i].match < end ? T[i].match : end;
            // a nested condition, or a feature
            i32 j = i + 1;
            while (j < close && T[j].type == GAL_T_WS) j++;
            if (j < close && (T[j].type == GAL_T_LPAREN || gal_vident_(&T[j], "not"))) v = gal_mqcond_(q, i + 1, close, ok);
            else v = gal_mqparen_(q, i + 1, close);
            i = close + 1;
        } else if (T[i].type == GAL_T_FUNCTION) {
            v = 0;   // general enclosed: false
            i = (T[i].match < end ? T[i].match : end) + 1;
        } else { *ok = 0; break; }
        if (first) result = v;
        else if (mode == 1) result = result && v;
        else result = result || v;
        first = 0;
        if (neg) { neg = 0; result = !result; if (i < end) { /* not applies to one term */ } }
    }
    q->depth--;
    return result;
}

// A media query list [beg, end). Empty lists are true.
static b32 gal_mqlist_(gal_mq *q, i32 beg, i32 end)
{
    gal_ctok const *T = q->ts->t;
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    if (i >= end) return 1;
    for (;;) {
        i32 j = i;
        while (j < end && T[j].type != GAL_T_COMMA) j = gal_cnext_(q->ts, j, end);
        // one query [i, j)
        b32 ok = 1, v = 0;
        i32 k = i;
        while (k < j && T[k].type == GAL_T_WS) k++;
        b32 neg = 0;
        if (k < j && T[k].type == GAL_T_IDENT && !gal_vident_(&T[k], "not") ? 0 : 0) {}
        // [not|only]? type [and cond]?
        i32 k2 = k;
        if (k2 < j && (gal_vident_(&T[k2], "not") || gal_vident_(&T[k2], "only"))) {
            i32 k3 = k2 + 1;
            while (k3 < j && T[k3].type == GAL_T_WS) k3++;
            if (k3 < j && T[k3].type == GAL_T_IDENT) { neg = gal_vident_(&T[k2], "not"); k2 = k3; }
        }
        if (k2 < j && T[k2].type == GAL_T_IDENT && !gal_vident_(&T[k2], "not")) {
            gal_str ty = T[k2].s;
            b32 tv = gal_strieq_(ty, S("all")) ||
                     (gal_strieq_(ty, S("screen")) && q->m->type == GAL_MEDIA_SCREEN) ||
                     (gal_strieq_(ty, S("print")) && q->m->type == GAL_MEDIA_PRINT);
            if (gal_strieq_(ty, S("and")) || gal_strieq_(ty, S("or")) || gal_strieq_(ty, S("only"))) ok = 0;
            k2++;
            while (k2 < j && T[k2].type == GAL_T_WS) k2++;
            v = tv;
            if (k2 < j) {
                if (!gal_vident_(&T[k2], "and")) ok = 0;
                else {
                    b32 c = gal_mqcond_(q, k2 + 1, j, &ok);
                    v = v && c;
                }
            }
            if (neg) v = !v;
        } else {
            v = gal_mqcond_(q, k, j, &ok);
        }
        if (ok && v) return 1;
        if (j >= end) break;
        i = j + 1;
    }
    return 0;
}

// ---- image source selection (HTML "select an image source") ----

static b32 gal_imgws_(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

// The source size from a sizes attribute: the first entry whose
// condition holds (default 100vw).
static f64 gal_sourcesize_(gal_t *t, gal_media const *m, gal_str sizes, f64 autow)
{
    f64 dflt = m->width;
    if (!sizes.len) return dflt;
    gal_ctoks *ts = gal_ctokenize_(t, sizes, 0);
    gal_mq q;
    q.m = m; q.ts = ts; q.depth = 0; q.t = t;
    i32 n = ts->n - 1, a = 0;
    while (a <= n) {
        i32 e = a;
        while (e < n && ts->t[e].type != GAL_T_COMMA) e = gal_cnext_(ts, e, n);
        {
            // "auto": a lazy image's own width (here its width attribute,
            // as layout comes later); otherwise the entry is skipped
            i32 i = a, k;
            while (i < e && ts->t[i].type == GAL_T_WS) i++;
            for (k = i + 1; k < e && ts->t[k].type == GAL_T_WS; k++) {}
            if (i < e && k >= e && ts->t[i].type == GAL_T_IDENT && gal_strieq_(ts->t[i].s, S("auto"))) {
                if (a == 0 && autow > 0) return autow;
                a = e + 1;
                continue;
            }
        }
        // the length is the last component value
        for (i32 i = a; i < e; i = gal_cnext_(ts, i, e)) {
            if (ts->t[i].type == GAL_T_WS) continue;
            i32 j = i;
            f64 v;
            gal_str id;
            if (gal_mqval_(&q, &j, e, &v, &id) != 1) continue;
            while (j < e && ts->t[j].type == GAL_T_WS) j++;
            if (j != e) continue;
            if (ts->t[i].type == GAL_T_NUMBER && v != 0) break;   // unitless lengths are invalid
            b32 cond = 1;
            i32 c0 = a;
            while (c0 < i && ts->t[c0].type == GAL_T_WS) c0++;
            if (c0 < i) cond = gal_mqlist_(&q, c0, i);
            if (cond) return v < 0 ? dflt : v;
            break;
        }
        a = e + 1;
    }
    return dflt;
}

// Pick from a srcset (with src as a 1x candidate when given): the
// smallest density at least the device's, else the largest.
static b32 gal_srcset_(gal_t *t, gal_media const *m, gal_str set, gal_str sizes, f64 autow, gal_str src, gal_str *url, f32 *dens)
{
    f32 dpr = m->dpr > 0 ? m->dpr : 1;
    f64 ssize = -1;
    gal_str best = {0, 0};
    f32 bestd = 0;
    b32 have = 0, has1x = 0;
    iz i = 0;
    while (i < set.len) {
        while (i < set.len && (gal_imgws_(set.data[i]) || set.data[i] == ',')) i++;
        if (i >= set.len) break;
        iz u0 = i;
        while (i < set.len && !gal_imgws_(set.data[i])) i++;
        gal_str u = {set.data + u0, i - u0};
        b32 nodesc = 0;
        while (u.len && u.data[u.len - 1] == ',') { u.len--; nodesc = 1; }
        f32 d = 1;
        b32 ok = u.len > 0, gotd = 0;
        if (!nodesc) {
            // descriptors up to a comma outside parentheses
            i32 depth = 0;
            while (i < set.len) {
                while (i < set.len && gal_imgws_(set.data[i])) i++;
                if (i >= set.len) break;
                if (set.data[i] == ',' && !depth) { i++; break; }
                iz d0 = i;
                while (i < set.len && !gal_imgws_(set.data[i]) && !(set.data[i] == ',' && !depth)) {
                    if (set.data[i] == '(') depth++;
                    else if (set.data[i] == ')' && depth) depth--;
                    i++;
                }
                gal_str dz = {set.data + d0, i - d0};
                if (dz.len < 2) { ok = 0; continue; }
                char unit = (char)(dz.data[dz.len - 1] | 32);
                f64 v = 0, frac = 0, sc = 1;
                b32 dot = 0, digits = 0;
                for (iz z = 0; z < dz.len - 1; z++) {
                    char c = dz.data[z];
                    if (c >= '0' && c <= '9') { digits = 1; if (dot) { sc /= 10; frac += (c - '0') * sc; } else v = v * 10 + (c - '0'); }
                    else if (c == '.' && !dot) dot = 1;
                    else { digits = 0; break; }
                }
                v += frac;
                if (!digits || v <= 0 || gotd) { ok = 0; continue; }
                if (unit == 'x') { d = (f32)v; gotd = 1; }
                else if (unit == 'w') {
                    if (ssize < 0) ssize = gal_sourcesize_(t, m, sizes, autow);
                    d = ssize > 0 ? (f32)(v / ssize) : 1;
                    gotd = 1;
                } else if (unit == 'h') { /* future-compat: ignored */ }
                else ok = 0;
            }
        }
        if (!ok) continue;
        if (d == 1) has1x = 1;
        if (!have || (bestd < dpr ? d > bestd : (d >= dpr && d < bestd))) { best = u; bestd = d; have = 1; }
    }
    if (src.len && !has1x) {
        f32 d = 1;
        if (!have || (bestd < dpr ? d > bestd : (d >= dpr && d < bestd))) { best = src; bestd = d; have = 1; }
    }
    if (!have) return 0;
    *url = best;
    *dens = bestd;
    return 1;
}

// The image an element shows: <picture> sources by media and type, then
// srcset with sizes, then src; a video's poster. 0 when none.
static b32 gal_imgsrc_(gal_t *t, gal_doc *d, i32 node, gal_media const *m, gal_str *url, f32 *dens)
{
    gal_node const *n = &d->nodes[node];
    *dens = 1;
    url->data = ""; url->len = 0;
    if (n->type != GAL_ELEMENT || n->ns != GAL_NS_HTML) return 0;
    if (n->name == GAL_A_video) {
        gal_str p = gal_attr_get(d, node, GAL_A_poster);
        if (!p.len) return 0;
        *url = p;
        return 1;
    }
    if (n->name != GAL_A_img && !(n->name == GAL_A_input)) {
        gal_str s = gal_attr_get(d, node, n->name == GAL_A_object ? GAL_A_data : GAL_A_src);
        if (!s.data) return 0;
        *url = s;
        return 1;
    }
    if (n->name == GAL_A_input) {
        gal_str s = gal_attr_get(d, node, GAL_A_src);
        if (!s.data) return 0;
        *url = s;
        return 1;
    }
    f64 autow = -1;
    if (gal_strieq_(gal_trim_(gal_attr_get(d, node, GAL_A_loading)), S("lazy"))) {
        gal_str w = gal_trim_(gal_attr_get(d, node, GAL_A_width));
        iz i = 0;
        autow = 0;
        while (i < w.len && gal_isdigit_((u8)w.data[i])) autow = autow * 10 + (w.data[i++] - '0');
        if (!i || i < w.len) autow = -1;
    }
    i32 par = n->parent;
    if (par > 0 && d->nodes[par].type == GAL_ELEMENT && d->nodes[par].name == GAL_A_picture && d->nodes[par].ns == GAL_NS_HTML) {
        for (i32 c = d->nodes[par].first; c > 0 && c != node; c = d->nodes[c].next) {
            gal_node const *sn = &d->nodes[c];
            if (sn->type != GAL_ELEMENT || sn->name != GAL_A_source || sn->ns != GAL_NS_HTML) continue;
            gal_str set = gal_attr_get(d, c, GAL_A_srcset);
            if (!set.len) continue;
            gal_str md = gal_attr_get(d, c, GAL_A_media);
            if (md.len) {
                gal_ctoks *ts = gal_ctokenize_(t, md, 0);
                gal_mq q;
                q.m = m; q.ts = ts; q.depth = 0; q.t = t;
                if (!gal_mqlist_(&q, 0, ts->n - 1)) continue;
            }
            gal_str ty = gal_trim_(gal_attr_get(d, c, GAL_A_type));
            if (ty.len) {
                static gal_str const ok[] = {{"image/png", 9}, {"image/jpeg", 10}, {"image/jpg", 9}, {"image/gif", 9},
                                             {"image/webp", 10}, {"image/avif", 10}, {"image/svg+xml", 13}, {"image/bmp", 9},
                                             {"image/x-icon", 12}, {"image/vnd.microsoft.icon", 24}};
                iz semi = 0;
                while (semi < ty.len && ty.data[semi] != ';') semi++;
                gal_str base = gal_trim_((gal_str){ty.data, semi});
                b32 good = 0;
                for (i32 z = 0; z < (i32)countof(ok) && !good; z++) good = gal_strieq_(base, ok[z]);
                if (!good) continue;
            }
            if (gal_srcset_(t, m, set, gal_attr_get(d, c, GAL_A_sizes), autow, (gal_str){0, 0}, url, dens)) return 1;
        }
    }
    gal_str src = gal_attr_get(d, node, GAL_A_src), set = gal_attr_get(d, node, GAL_A_srcset);
    if (set.len && gal_srcset_(t, m, set, gal_attr_get(d, node, GAL_A_sizes), autow, src.data ? src : (gal_str){0, 0}, url, dens)) return 1;
    if (!src.data) return 0;
    *url = src;
    return 1;
}

typedef struct { gal_t *t; gal_doc *d; i32 node; gal_media const *m; gal_str *url; f32 *dens; b32 r; } gal_imgsrcarg;
static void gal_imgsrcjob_(void *arg)
{
    gal_imgsrcarg *a = (gal_imgsrcarg *)arg;
    a->r = gal_imgsrc_(a->t, a->d, a->node, a->m, a->url, a->dens);
}

int32_t gal_image_source(gal_doc *d, int32_t node, gal_media const *m, gal_str *url, float *density)
{
    url->data = ""; url->len = 0;
    *density = 1;
    if (!d || d->failed || !m || node <= 0 || node >= d->nnodes) return 0;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = d->cx;
    t.arena = d->arena;
    t.doc = d;
    gal_imgsrcarg a = {&t, d, node, m, url, density, 0};
    if (!gal_run_(&t, &d->cx->host, gal_imgsrcjob_, &a)) { url->data = ""; url->len = 0; *density = 1; return 0; }
    return a.r;
}


// ---- @supports ----

static b32 gal_supports_(gal_t *t, gal_ctx *cx, gal_doc *d, gal_ctoks const *ts, i32 beg, i32 end, i32 depth)
{
    gal_ctok const *T = ts->t;
    if (depth > GAL_MAX_CSS_DEPTH) return 0;
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    b32 neg = 0;
    if (i < end && gal_vident_(&T[i], "not")) { neg = 1; i++; }
    b32 result = 0, first = 1;
    i32 mode = 0;
    for (;;) {
        while (i < end && T[i].type == GAL_T_WS) i++;
        if (i >= end) break;
        if (!first) {
            i32 m = gal_vident_(&T[i], "and") ? 1 : gal_vident_(&T[i], "or") ? 2 : 0;
            if (!m || (mode && m != mode)) return 0;
            mode = m;
            i++;
            while (i < end && T[i].type == GAL_T_WS) i++;
        }
        if (i >= end) return 0;
        b32 v = 0;
        if (T[i].type == GAL_T_LPAREN) {
            i32 close = T[i].match < end ? T[i].match : end;
            i32 j = i + 1;
            while (j < close && T[j].type == GAL_T_WS) j++;
            if (j < close && (T[j].type == GAL_T_LPAREN || gal_vident_(&T[j], "not"))) {
                v = gal_supports_(t, cx, d, ts, i + 1, close, depth + 1);
            } else {
                // a declaration: does it parse?
                gal_cssnode *nodes;
                gal_cpar p;
                gal_zero_(&p, (iz)sizeof(p));
                p.t = t;
                p.ts = ts;
                gal_cparse_(&p, i + 1, close, GAL_CP_DECL);
                nodes = p.v;
                if (p.n == 1 && nodes[0].kind == GAL_CN_DECL) {
                    gal_declv o = {0, 0, 0};
                    v = gal_parsedecl_(t, cx, ts, &nodes[0], &o);
                }
            }
            i = close + 1;
        } else if (T[i].type == GAL_T_FUNCTION) {
            i32 close = T[i].match < end ? T[i].match : end;
            if (gal_strieq_(T[i].s, S("selector"))) {
                gal_sels S;
                gal_zero_(&S, (iz)sizeof(S));
                gal_spar sp;
                gal_zero_(&sp, (iz)sizeof(sp));
                sp.t = t;
                sp.cx = cx;
                sp.d = d;
                sp.ts = ts;
                sp.S = &S;
                v = gal_sellist_(&sp, i + 1, close, 0, 0) >= 0;
            }
            i = close + 1;
        } else return 0;
        if (neg) { v = !v; neg = 0; }
        if (first) result = v;
        else if (mode == 1) result = result && v;
        else result = result || v;
        first = 0;
    }
    return result;
}

// ---- compiling sheets into rules ----

typedef struct {
    gal_t *t;
    gal_ctx *cx;
    gal_doc *d;          // null for the context's UA sheet
    gal_ruleset *R;
    gal_sheetsrc *src; i32 nsrc, csrc;   // sheets still to load (imports)
    i32 nsheets;
    gal_media const *m;
    i32 nest;            // CSS Nesting depth
} gal_comp;

// The layer named by tokens (a.b.c) under parent; made if new.
static i32 gal_layerget_(gal_comp *C, i32 parent, gal_ctoks const *ts, i32 beg, i32 end)
{
    gal_ruleset *R = C->R;
    if (!R->nl) {
        gal_layer *root = PUSH(C->t, R->l, R->nl, R->cl);
        root->parent = -1;
    }
    i32 cur = parent;
    i32 i = beg;
    for (;;) {
        while (i < end && ts->t[i].type == GAL_T_WS) i++;
        if (i >= end || ts->t[i].type != GAL_T_IDENT) return cur;
        gal_str name = ts->t[i].s;
        i32 found = -1;
        for (i32 q = 1; q < R->nl && found < 0; q++) {
            if (R->l[q].parent == cur && R->l[q].name.len && gal_streq_(R->l[q].name, name)) found = q;
        }
        if (found < 0) {
            gal_layer *l = PUSH(C->t, R->l, R->nl, R->cl);
            l->parent = cur;
            l->name = name;
            found = R->nl - 1;
        }
        cur = found;
        i++;
        if (i < end && gal_vdelim_(&ts->t[i], '.')) i++;
        else return cur;
    }
}

static i32 gal_condnew_(gal_comp *C, i32 parent, i32 kind, b32 value, gal_ctoks const *ts, i32 beg, i32 end)
{
    gal_cond *c = PUSH(C->t, C->R->c, C->R->nc, C->R->cc);
    c->parent = parent;
    c->kind = (u8)kind;
    c->value = (u8)value;
    c->ts = ts;
    c->beg = beg;
    c->end = end;
    return C->R->nc - 1;
}

static void gal_compsheet_(gal_comp *C, gal_sheetsrc const *src);

// A style rule: selectors from the prelude, declarations from the block.
static void gal_comprule_(gal_comp *C, gal_ctoks const *ts, gal_cssnode const *n, i32 cond, i32 layer,
                          u8 origin, gal_str url)
{
    gal_spar sp;
    gal_zero_(&sp, (iz)sizeof(sp));
    sp.t = C->t;
    sp.cx = C->cx;
    sp.d = C->d;
    sp.ts = ts;
    sp.S = &C->R->S;
    i32 list = gal_sellist_(&sp, n->pre, n->pre + n->npre, 0, 0);
    if (list < 0) {
        gal_diag_(C->t, GAL_D_SELECTOR, gal_tokstext_(ts, n->pre, n->pre + n->npre), url, ts->t[n->pre].pos);
        return;
    }
    gal_cpar p;
    gal_zero_(&p, (iz)sizeof(p));
    p.t = C->t;
    p.ts = ts;
    gal_cparse_(&p, n->blk, n->blk + n->nblk, GAL_CP_BLOCK);
    gal_declv o = {0, 0, 0};
    for (i32 q = 0; q < p.n; q++) {
        if (p.v[q].kind != GAL_CN_DECL) continue;   // nested rules: below
        if (!gal_parsedecl_(C->t, C->cx, ts, &p.v[q], &o)) {
            gal_diag_(C->t, GAL_D_DECL, p.v[q].name, url, ts->t[p.v[q].pre > 0 ? p.v[q].pre - 1 : 0].pos);
        }
    }
    if (o.n) {
        gal_rule *r = PUSH(C->t, C->R->r, C->R->nr, C->R->cr);
        r->S = &C->R->S;
        r->list = list;
        r->d = o.v;
        r->nd = o.n;
        r->cond = cond;
        r->layer = layer;
        r->origin = origin;
        r->src = url;
        for (i32 q = 0; q < o.n; q++) { if (o.v[q].imp) r->hasimp = 1; else r->hasnorm = 1; }
    }
    // CSS Nesting: each nested rule becomes a small sheet of its own, its
    // selector relative to this one through :is() (& replaced, or
    // ":is(parent) " put before); nested @media and the like wrap the
    // parent's selector around their contents.
    if (C->nest >= GAL_MAX_CSS_DEPTH / 4) return;
    gal_str psel = gal_tokstext_(ts, n->pre, n->pre + n->npre);
    for (i32 q = 0; q < p.n; q++) {
        gal_cssnode const *k = &p.v[q];
        if (k->kind != GAL_CN_QUALIFIED && k->kind != GAL_CN_AT) continue;
        gal_buf b = {0, 0, 0};
        gal_str blk = gal_tokstext_(ts, k->blk, k->blk + k->nblk);
        if (k->kind == GAL_CN_QUALIFIED) {
            b32 amp = 0;
            for (i32 j = k->pre; j < k->pre + k->npre; j++) amp |= gal_vdelim_(&ts->t[j], '&');
            if (!amp) { gal_bputs_(C->t, &b, S(":is(")); gal_bputs_(C->t, &b, psel); gal_bputs_(C->t, &b, S(") ")); }
            for (i32 j = k->pre; j < k->pre + k->npre; j++) {
                gal_ctok const *tk = &ts->t[j];
                if (gal_vdelim_(tk, '&')) { gal_bputs_(C->t, &b, S(":is(")); gal_bputs_(C->t, &b, psel); gal_bputs_(C->t, &b, S(")")); }
                else gal_bput_(C->t, &b, ts->src.data + tk->pos, tk->len);
                // a comma starts another selector: it is relative too
                if (tk->type == GAL_T_COMMA && !amp) { gal_bputs_(C->t, &b, S(":is(")); gal_bputs_(C->t, &b, psel); gal_bputs_(C->t, &b, S(") ")); }
            }
            gal_bputs_(C->t, &b, S("{"));
            gal_bputs_(C->t, &b, blk);
            gal_bputs_(C->t, &b, S("}"));
        } else {
            if (!k->hasblock) continue;
            gal_bputc_(C->t, &b, '@');
            gal_bputs_(C->t, &b, k->name);
            gal_bputc_(C->t, &b, ' ');
            gal_bputs_(C->t, &b, gal_tokstext_(ts, k->pre, k->pre + k->npre));
            gal_bputs_(C->t, &b, S("{"));
            gal_bputs_(C->t, &b, psel);
            gal_bputs_(C->t, &b, S("{"));
            gal_bputs_(C->t, &b, blk);
            gal_bputs_(C->t, &b, S("}}"));
        }
        gal_sheetsrc in;
        gal_zero_(&in, (iz)sizeof(in));
        in.css.data = b.data ? b.data : "";
        in.css.len = b.len;
        in.url = url;
        in.origin = origin;
        in.cond = cond;
        in.layer = layer;
        in.depth = GAL_MAX_IMPORT_DEPTH;   // no @import from nested text
        C->nest++;
        gal_compsheet_(C, &in);
        C->nest--;
    }
}


static void gal_ext_atrule_(gal_comp *C, gal_ctoks const *ts, gal_cssnode const *n);

// Walk a sheet's rules with an explicit stack of nested blocks.
typedef struct { gal_cssnode *v; i32 n, i; i32 cond, layer; } gal_cframe;

// Parse a unicode-range list ("U+0-7F, U+4??, u+0400-04FF") into lo, hi
// pairs; 0 when invalid.
static b32 gal_urange_(gal_t *t, gal_str v, uint32_t **out, i32 *nout)
{
    uint32_t *r = 0;
    i32 n = 0, cap = 0;
    iz i = 0;
    for (;;) {
        while (i < v.len && (v.data[i] == ' ' || v.data[i] == '\t' || v.data[i] == '\n')) i++;
        if (i + 2 > v.len || (v.data[i] != 'U' && v.data[i] != 'u') || v.data[i + 1] != '+') return 0;
        i += 2;
        uint32_t lo = 0, hi = 0;
        i32 nd = 0, nq = 0;
        while (i < v.len && nd + nq < 6) {
            char c = v.data[i];
            i32 h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (h >= 0 && !nq) { lo = lo * 16 + (uint32_t)h; hi = hi * 16 + (uint32_t)h; nd++; }
            else if (c == '?') { lo = lo * 16; hi = hi * 16 + 15; nq++; }
            else break;
            i++;
        }
        if (!nd && !nq) return 0;
        if (!nq && i < v.len && v.data[i] == '-') {
            i++;
            hi = 0;
            i32 m = 0;
            while (i < v.len && m < 6) {
                char c = v.data[i];
                i32 h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (h < 0) break;
                hi = hi * 16 + (uint32_t)h;
                m++;
                i++;
            }
            if (!m) return 0;
        }
        if (hi > 0x10ffff) hi = 0x10ffff;
        if (lo <= hi && n < 4096) {
            *PUSH(t, r, n, cap) = lo;
            *PUSH(t, r, n, cap) = hi;
        }
        while (i < v.len && (v.data[i] == ' ' || v.data[i] == '\t' || v.data[i] == '\n')) i++;
        if (i >= v.len) break;
        if (v.data[i] != ',') return 0;
        i++;
    }
    *out = r;
    *nout = n / 2;
    return 1;
}

// An @font-face rule's descriptors; 0 when it has no family or no source.
static b32 gal_fontface_(gal_t *t, gal_ctoks const *ts, gal_cssnode const *n, gal_str base, gal_fontface *ff)
{
    gal_zero_(ff, (iz)sizeof(*ff));
    ff->base = base;
    ff->weight[0] = ff->weight[1] = 400;
    ff->stretch[0] = ff->stretch[1] = 100;
    gal_cpar q;
    gal_zero_(&q, (iz)sizeof(q));
    q.t = t;
    q.ts = ts;
    gal_cparse_(&q, n->blk, n->blk + n->nblk, GAL_CP_DECLS);
    for (i32 k = 0; k < q.n; k++) {
        gal_cssnode *dn = &q.v[k];
        if (dn->kind != GAL_CN_DECL) continue;
        i32 a = dn->pre, e = dn->pre + dn->npre;
        while (a < e && ts->t[a].type == GAL_T_WS) a++;
        while (e > a && ts->t[e-1].type == GAL_T_WS) e--;
        if (a >= e) continue;
        gal_ctok const *k0 = &ts->t[a];
        if (gal_strieq_(dn->name, S("font-family"))) {
            if (k0->type == GAL_T_STRING && a + 1 == e) ff->family = k0->s;
            else {
                b32 ok = 1;
                for (i32 i = a; i < e; i++) ok &= ts->t[i].type == GAL_T_IDENT || ts->t[i].type == GAL_T_WS;
                if (ok) ff->family = gal_tokstext_(ts, a, e);
            }
        } else if (gal_strieq_(dn->name, S("src"))) {
            gal_fontsrc *v = 0;
            i32 nv = 0, cv = 0;
            for (i32 i = a; i < e;) {
                gal_fontsrc fs;
                gal_zero_(&fs, (iz)sizeof(fs));
                b32 ok = 0;
                gal_ctok const *k = &ts->t[i];
                if (k->type == GAL_T_URL) { fs.url = gal_urlres_(t, k->s); ok = 1; i++; }
                else if (k->type == GAL_T_FUNCTION && (gal_strieq_(k->s, S("url")) || gal_strieq_(k->s, S("local")))) {
                    b32 loc = gal_strieq_(k->s, S("local"));
                    i32 j = i + 1, end = k->match > i ? k->match : e;
                    while (j < end && ts->t[j].type == GAL_T_WS) j++;
                    if (j < end && ts->t[j].type == GAL_T_STRING) { if (loc) fs.local = ts->t[j].s; else fs.url = gal_urlres_(t, ts->t[j].s); ok = 1; }
                    else if (loc && j < end) { i32 z = end; while (z > j && ts->t[z-1].type == GAL_T_WS) z--; fs.local = gal_tokstext_(ts, j, z); ok = fs.local.len > 0; }
                    i = end + 1;
                } else { i++; continue; }
                // hints, up to the comma
                while (i < e && ts->t[i].type != GAL_T_COMMA) {
                    gal_ctok const *h = &ts->t[i];
                    if (h->type == GAL_T_FUNCTION && gal_strieq_(h->s, S("format"))) {
                        i32 j = i + 1, end = h->match > i ? h->match : e;
                        while (j < end && ts->t[j].type == GAL_T_WS) j++;
                        if (j < end) fs.format = ts->t[j].s;
                        i = end + 1;
                    } else if (h->type == GAL_T_FUNCTION) i = (h->match > i ? h->match : e) + 1;
                    else i++;
                }
                if (i < e) i++;
                if (ok && nv < 64) *PUSH(t, v, nv, cv) = fs;
            }
            ff->src = v;
            ff->nsrc = nv;
        } else if (gal_strieq_(dn->name, S("font-weight"))) {
            i32 w[2] = {0, 0}, nw = 0;
            for (i32 i = a; i < e && nw < 2; i++) {
                gal_ctok const *k = &ts->t[i];
                if (k->type == GAL_T_WS) continue;
                if (k->type == GAL_T_NUMBER && k->num >= 1 && k->num <= 1000) w[nw++] = (i32)k->num;
                else if (gal_vident_(k, "normal")) w[nw++] = 400;
                else if (gal_vident_(k, "bold")) w[nw++] = 700;
                else if (gal_vident_(k, "auto")) { w[0] = w[1] = 0; nw = 0; break; }
                else { nw = -1; break; }
            }
            if (nw == 1) w[1] = w[0];
            if (nw >= 0) { ff->weight[0] = w[0] < w[1] ? w[0] : w[1]; ff->weight[1] = w[0] < w[1] ? w[1] : w[0]; }
        } else if (gal_strieq_(dn->name, S("font-style"))) {
            if (gal_vident_(k0, "italic")) ff->style = GAL_FONTSTYLE_ITALIC;
            else if (gal_vident_(k0, "oblique")) ff->style = GAL_FONTSTYLE_OBLIQUE;
        } else if (gal_strieq_(dn->name, S("font-stretch"))) {
            static char const *const kw[] = {"ultra-condensed", "extra-condensed", "condensed", "semi-condensed", "normal",
                                             "semi-expanded", "expanded", "extra-expanded", "ultra-expanded"};
            static f32 const pc[] = {50, 62.5f, 75, 87.5f, 100, 112.5f, 125, 150, 200};
            f32 v[2] = {100, 100};
            i32 nv = 0;
            for (i32 i = a; i < e && nv < 2; i++) {
                gal_ctok const *k = &ts->t[i];
                if (k->type == GAL_T_WS) continue;
                if (k->type == GAL_T_PERCENTAGE) v[nv++] = (f32)k->num;
                else for (i32 z = 0; z < 9; z++) if (gal_vident_(k, kw[z])) { v[nv++] = pc[z]; break; }
            }
            if (nv == 1) v[1] = v[0];
            if (nv) { ff->stretch[0] = v[0] < v[1] ? v[0] : v[1]; ff->stretch[1] = v[0] < v[1] ? v[1] : v[0]; }
        } else if (gal_strieq_(dn->name, S("font-display"))) {
            static char const *const kw[] = {"auto", "block", "swap", "fallback", "optional"};
            for (i32 z = 0; z < 5; z++) if (gal_vident_(k0, kw[z])) ff->display = (u8)z;
        } else if (gal_strieq_(dn->name, S("unicode-range"))) {
            uint32_t *r;
            i32 nr;
            if (gal_urange_(t, gal_tokstext_(ts, a, e), &r, &nr)) { ff->range = r; ff->nrange = nr; }
        }
    }
    return ff->family.len > 0 && ff->nsrc > 0;
}

static void gal_compsheet_(gal_comp *C, gal_sheetsrc const *src)
{
    gal_t *t = C->t;
    gal_str base0 = t->urlbase;
    // url() in this sheet resolves against the sheet's URL (a <style>:
    // the document's; the UA sheet: left as written)
    if (src->origin == GAL_ORIGIN_UA) t->urlbase = S("");
    else if (src->url.len) t->urlbase = src->url;
    gal_ctoks *ts = gal_ctokenize_(t, src->css, 0);
    i32 cond0 = src->cond;
    if (src->media.data) {
        gal_ctoks *mts = gal_ctokenize_(t, src->media, 0);
        cond0 = gal_condnew_(C, cond0, GAL_COND_MEDIA, 0, mts, 0, mts->n - 1);
    }
    gal_cpar p;
    gal_zero_(&p, (iz)sizeof(p));
    p.t = t;
    p.ts = ts;
    gal_cparse_(&p, 0, ts->n - 1, GAL_CP_STYLESHEET);
    gal_cframe stack[GAL_MAX_CSS_DEPTH];
    i32 sp = 0;
    stack[0].v = p.v; stack[0].n = p.n; stack[0].i = 0;
    stack[0].cond = cond0; stack[0].layer = src->layer;
    b32 importsok = 1;
    while (sp >= 0) {
        gal_cframe *f = &stack[sp];
        if (f->i >= f->n) { sp--; continue; }
        gal_cssnode *n = &f->v[f->i++];
        if (n->kind == GAL_CN_QUALIFIED) {
            importsok = 0;
            gal_comprule_(C, ts, n, f->cond, f->layer, src->origin, src->url);
            continue;
        }
        if (n->kind != GAL_CN_AT) continue;
        gal_str name = n->name;
        i32 pb = n->pre, pe = n->pre + n->npre;
        b32 nest = 0;
        i32 cond = f->cond, layer = f->layer;
        if (gal_strieq_(name, S("import"))) {
            if (!importsok || n->hasblock || !C->d) continue;
            // url or string, then layer, supports(), media
            i32 i = pb;
            while (i < pe && ts->t[i].type == GAL_T_WS) i++;
            gal_str url = {0, 0};
            if (i < pe && (ts->t[i].type == GAL_T_STRING || ts->t[i].type == GAL_T_URL)) url = ts->t[i].s;
            else if (i < pe && gal_isfn_(&ts->t[i], S("url"))) {
                i32 j = i + 1;
                while (j < ts->t[i].match && ts->t[j].type == GAL_T_WS) j++;
                if (j < ts->t[i].match && ts->t[j].type == GAL_T_STRING) url = ts->t[j].s;
                i = ts->t[i].match;
            } else continue;
            i++;
            while (i < pe && ts->t[i].type == GAL_T_WS) i++;
            i32 ilayer = layer;
            if (i < pe && gal_vident_(&ts->t[i], "layer")) {
                gal_layer *anon;
                if (!C->R->nl) gal_layerget_(C, 0, ts, 0, 0);
                anon = PUSH(t, C->R->l, C->R->nl, C->R->cl);
                anon->parent = layer;
                ilayer = C->R->nl - 1;
                i++;
            } else if (i < pe && gal_isfn_(&ts->t[i], S("layer"))) {
                if (!C->R->nl) gal_layerget_(C, 0, ts, 0, 0);
                ilayer = gal_layerget_(C, layer, ts, i + 1, ts->t[i].match);
                i = ts->t[i].match + 1;
            }
            while (i < pe && ts->t[i].type == GAL_T_WS) i++;
            i32 icond = cond;
            if (i < pe && gal_isfn_(&ts->t[i], S("supports"))) {
                b32 ok = gal_supports_(t, C->cx, C->d, ts, i + 1, ts->t[i].match, 0);
                icond = gal_condnew_(C, icond, GAL_COND_FIXED, ok, 0, 0, 0);
                i = ts->t[i].match + 1;
            }
            if (i < pe) icond = gal_condnew_(C, icond, GAL_COND_MEDIA, 0, ts, i, pe);
            if (src->depth + 1 > GAL_MAX_IMPORT_DEPTH || C->nsheets >= GAL_MAX_SHEETS) {
                gal_limit_(t, S("@import depth or sheet count"));
                continue;
            }
            gal_str body;
            gal_host const *h = &C->cx->host;
            if (!h->fetch || !h->fetch(h->ctx, src->url, url, C->d->arena, &body)) {
                gal_diag_(t, GAL_D_LOAD, url, src->url, ts->t[pb].pos);
                continue;
            }
            C->nsheets++;
            gal_sheetsrc in;
            gal_zero_(&in, (iz)sizeof(in));
            in.css = body;
            in.url = gal_urljoin_(t, src->url, url);
            in.origin = src->origin;
            in.depth = src->depth + 1;
            in.cond = icond;
            in.layer = ilayer;
            // imported rules come before the rest of this sheet: compile now
            gal_compsheet_(C, &in);
            continue;
        }
        if (gal_strieq_(name, S("charset")) || gal_strieq_(name, S("namespace"))) continue;
        if (gal_strieq_(name, S("layer"))) {
            if (!C->R->nl) gal_layerget_(C, 0, ts, 0, 0);
            if (!n->hasblock) {
                // statement: declare each name in order
                i32 i = pb;
                for (;;) {
                    i32 j = i;
                    while (j < pe && ts->t[j].type != GAL_T_COMMA) j++;
                    gal_layerget_(C, layer, ts, i, j);
                    if (j >= pe) break;
                    i = j + 1;
                }
                continue;
            }
            i32 i = pb;
            while (i < pe && ts->t[i].type == GAL_T_WS) i++;
            if (i < pe) layer = gal_layerget_(C, layer, ts, pb, pe);
            else {
                gal_layer *anon = PUSH(t, C->R->l, C->R->nl, C->R->cl);
                anon->parent = layer;
                layer = C->R->nl - 1;
            }
            nest = 1;
        } else if (gal_strieq_(name, S("media"))) {
            importsok = 0;
            if (!n->hasblock) continue;
            cond = gal_condnew_(C, cond, GAL_COND_MEDIA, 0, ts, pb, pe);
            nest = 1;
        } else if (gal_strieq_(name, S("supports"))) {
            importsok = 0;
            if (!n->hasblock) continue;
            b32 ok = gal_supports_(t, C->cx, C->d, ts, pb, pe, 0);
            cond = gal_condnew_(C, cond, GAL_COND_FIXED, ok, 0, 0, 0);
            nest = 1;
        } else if (gal_strieq_(name, S("property"))) {
            // @property --name { syntax: "..."; inherits: true; initial-value: ... }
            importsok = 0;
            i32 i = pb;
            while (i < pe && ts->t[i].type == GAL_T_WS) i++;
            if (i >= pe || ts->t[i].type != GAL_T_IDENT || ts->t[i].s.len < 3 || ts->t[i].s.data[0] != '-' ||
                ts->t[i].s.data[1] != '-' || !n->hasblock) continue;
            gal_extprop pr;
            gal_zero_(&pr, (iz)sizeof(pr));
            pr.name = ts->t[i].s;
            pr.syntax = S("*");
            pr.inherits = -1;
            gal_cpar q;
            gal_zero_(&q, (iz)sizeof(q));
            q.t = t;
            q.ts = ts;
            gal_cparse_(&q, n->blk, n->blk + n->nblk, GAL_CP_DECLS);
            b32 hasinit = 0;
            for (i32 k = 0; k < q.n; k++) {
                gal_cssnode *dn = &q.v[k];
                if (dn->kind != GAL_CN_DECL) continue;
                i32 a = dn->pre, e = dn->pre + dn->npre;
                while (a < e && ts->t[a].type == GAL_T_WS) a++;
                while (e > a && ts->t[e-1].type == GAL_T_WS) e--;
                if (gal_strieq_(dn->name, S("syntax")) && a < e && ts->t[a].type == GAL_T_STRING) pr.syntax = ts->t[a].s;
                else if (gal_strieq_(dn->name, S("inherits")) && a < e) pr.inherits = gal_vident_(&ts->t[a], "true");
                else if (gal_strieq_(dn->name, S("initial-value"))) { pr.initial = gal_tokstext_(ts, a, e); hasinit = 1; }
            }
            // required descriptors (initial-value only for "*")
            if (pr.inherits < 0 || (!hasinit && !(pr.syntax.len == 1 && pr.syntax.data[0] == '*'))) continue;
            *PUSH(t, C->R->props, C->R->nprops, C->R->cprops) = pr;
            continue;
        } else if (gal_strieq_(name, S("keyframes")) || gal_strieq_(name, S("-webkit-keyframes"))) {
            importsok = 0;
            if (!n->hasblock) continue;
            i32 i = pb, e2 = pe;
            while (i < e2 && ts->t[i].type == GAL_T_WS) i++;
            while (e2 > i && ts->t[e2-1].type == GAL_T_WS) e2--;
            if (i + 1 != e2 || (ts->t[i].type != GAL_T_IDENT && ts->t[i].type != GAL_T_STRING)) continue;
            gal_kfrule kr;
            kr.name = ts->t[i].s;
            kr.cond = cond;
            kr.b0 = C->R->nkfb;
            kr.nb = 0;
            gal_cpar q;
            gal_zero_(&q, (iz)sizeof(q));
            q.t = t;
            q.ts = ts;
            gal_cparse_(&q, n->blk, n->blk + n->nblk, GAL_CP_RULES);
            for (i32 r = 0; r < q.n; r++) {
                gal_cssnode *kn = &q.v[r];
                if (kn->kind != GAL_CN_QUALIFIED) continue;
                // offsets: from, to, percentages
                f32 *offs = 0;
                i32 no = 0, co = 0;
                b32 ok = 1, want = 1;
                for (i32 a = kn->pre; a < kn->pre + kn->npre && ok; a++) {
                    gal_ctok const *k = &ts->t[a];
                    if (k->type == GAL_T_WS) continue;
                    if (k->type == GAL_T_COMMA) { ok = !want; want = 1; continue; }
                    if (!want) { ok = 0; break; }
                    f32 v;
                    if (gal_vident_(k, "from")) v = 0;
                    else if (gal_vident_(k, "to")) v = 1;
                    else if (k->type == GAL_T_PERCENTAGE && k->num >= 0 && k->num <= 100) v = (f32)(k->num / 100);
                    else { ok = 0; break; }
                    *PUSH(t, offs, no, co) = v;
                    want = 0;
                }
                if (!ok || want || !no) continue;
                gal_cpar dq;
                gal_zero_(&dq, (iz)sizeof(dq));
                dq.t = t;
                dq.ts = ts;
                gal_cparse_(&dq, kn->blk, kn->blk + kn->nblk, GAL_CP_DECLS);
                gal_declv o = {0, 0, 0};
                for (i32 z = 0; z < dq.n; z++) {
                    if (dq.v[z].kind != GAL_CN_DECL || dq.v[z].important) continue;   // !important is ignored in keyframes
                    gal_parsedecl_(t, C->cx, ts, &dq.v[z], &o);
                }
                gal_kfblock kb;
                kb.offs = offs; kb.noffs = no; kb.d = o.v; kb.nd = o.n;
                *PUSH(t, C->R->kfb, C->R->nkfb, C->R->ckfb) = kb;
                kr.nb++;
            }
            *PUSH(t, C->R->kfr, C->R->nkfr, C->R->ckfr) = kr;
            continue;
        } else if (gal_strieq_(name, S("font-face"))) {
            importsok = 0;
            if (!n->hasblock) continue;
            gal_fontface ff;
            if (!gal_fontface_(t, ts, n, src->url, &ff)) continue;
            i32 nff0 = C->R->nff;
            *PUSH(t, C->R->ff, C->R->nff, C->R->cff) = ff;
            C->R->nff = nff0;
            *PUSH(t, C->R->ffcond, C->R->nff, C->R->cffc) = cond;
            continue;
        } else if (gal_strieq_(name, S("container"))) {
            // evaluated per element against its query container's size
            // from layout (gal_layout restyles once sizes are known)
            importsok = 0;
            if (!n->hasblock) continue;
            cond = gal_condnew_(C, cond, GAL_COND_CONTAINER, 0, ts, pb, pe);
            nest = 1;
        } else if (gal_strieq_(name, S("scope")) || gal_strieq_(name, S("starting-style"))) {
            // @scope and @starting-style are not supported: their rules
            // never apply
            importsok = 0;
            continue;
        } else {
            importsok = 0;
            gal_ext_atrule_(C, ts, n);
            continue;
        }
        if (nest) {
            importsok = 0;
            if (sp + 1 >= GAL_MAX_CSS_DEPTH) { gal_limit_(t, S("CSS nesting depth")); continue; }
            gal_cpar q;
            gal_zero_(&q, (iz)sizeof(q));
            q.t = t;
            q.ts = ts;
            gal_cparse_(&q, n->blk, n->blk + n->nblk, GAL_CP_RULES);
            sp++;
            stack[sp].v = q.v; stack[sp].n = q.n; stack[sp].i = 0;
            stack[sp].cond = cond; stack[sp].layer = layer;
        }
    }
    t->urlbase = base0;
}

// gal_compsheet_ as a job (for tools that compile one sheet).
typedef struct { gal_comp *C; gal_sheetsrc *s; } gal_compsheetarg;
static void gal_compsheet_job_(void *arg)
{
    gal_compsheetarg *a = (gal_compsheetarg *)arg;
    gal_compsheet_(a->C, a->s);
}

// Layer ranks: a post-order walk of the layer tree, so sublayers come
// before their parent's own rules and the unlayered root ranks highest.
static void gal_layerranks_(gal_t *t, gal_ruleset *R)
{
    if (!R->nl) {
        gal_layer *root = PUSH(t, R->l, R->nl, R->cl);
        root->parent = -1;
    }
    i32 n = R->nl, rank = 0;
    // children lists in order of creation
    i32 *first = NEW(t, n, i32), *next = NEW(t, n, i32), *last = NEW(t, n, i32);
    for (i32 q = 0; q < n; q++) first[q] = next[q] = last[q] = -1;
    for (i32 q = 1; q < n; q++) {
        i32 p = R->l[q].parent;
        if (p < 0) p = 0;
        if (last[p] < 0) first[p] = q; else next[last[p]] = q;
        last[p] = q;
    }
    // iterative post-order
    i32 *stack = NEW(t, n + 1, i32), *it = NEW(t, n, i32);
    i32 sp = 0;
    stack[0] = 0;
    for (i32 q = 0; q < n; q++) it[q] = first[q];
    while (sp >= 0) {
        i32 x = stack[sp];
        if (it[x] >= 0) {
            i32 c = it[x];
            it[x] = next[c];
            stack[++sp] = c;
            continue;
        }
        R->l[x].rank = rank++;
        sp--;
    }
}

static void gal_ext_atrule_(gal_comp *C, gal_ctoks const *ts, gal_cssnode const *n);

// ---- the cascade ----

// Rule entries in the index: one per complex selector.
typedef struct {
    i32 rule;
    i32 complex;    // in the rule's sels
    u32 spec;
} gal_rentry;

typedef struct {
    gal_rentry *e; i32 ne;
    // CSR buckets by atom: ids, classes, names; and the rest
    i32 *idb, *clb, *tgb;   // offsets (natoms + 1)
    gal_rentry *ide, *cle, *tge, *uni;
    i32 nuni;
    i32 natoms;
} gal_rindex;

// The rules of a style computation: UA rules then the document's, with
// their conditions evaluated for the media.
typedef struct {
    gal_rule *r; i32 nr;
    u8 *active;                    // per rule: 0 off, 1 on, 3 on where its @container conditions hold
    gal_ruleset const **rset;      // per rule: its rule set (for its conditions)
    i32 *layerrank; i32 maxrank;   // per rule
    gal_rindex ix;
} gal_rules;

static b32 gal_condeval_(gal_t *t, gal_ruleset const *R, i32 c, gal_media const *m, u8 *memo)
{
    // memo: 0 unknown, 1 false, 2 true; conditions are evaluated parent
    // first by index order (parents always have lower indices)
    (void)t;
    if (c < 0) return 1;
    if (memo[c]) return memo[c] == 2;
    gal_cond const *k = &R->c[c];
    b32 v = k->parent >= 0 ? gal_condeval_(t, R, k->parent, m, memo) : 1;
    if (v) {
        if (k->kind == GAL_COND_FIXED) v = k->value;
        else if (k->kind == GAL_COND_CONTAINER) v = 1;   // per element: gal_cqrule_
        else {
            gal_mq q;
            q.m = m;
            q.ts = k->ts;
            q.depth = 0;
            q.t = t;
            v = gal_mqlist_(&q, k->beg, k->end);
        }
    }
    memo[c] = (u8)(v ? 2 : 1);
    return v;
}

// The rightmost compound's bucket key: 0 id, 1 class, 2 name, 3 none.
static i32 gal_rkey_(gal_sels const *S, gal_complex const *c, gal_atom *key)
{
    i32 best = 3;
    for (i32 q = 0; q < c->n; q++) {
        gal_simple const *s = &S->s[c->first + q];
        if (s->kind == GAL_SS_COMB) break;
        // ::slotted(), ::part(): the compound's names are the slot's or
        // the host's, not the element's
        if (s->kind == GAL_SS_PSEUDO && (s->op == GAL_PC_SLOTTED || s->op == GAL_PC_PART)) return 3;
        if (s->kind == GAL_SS_CLASS && s->name && best > 1) { *key = s->name; best = 1; }
        if (s->kind == GAL_SS_TYPE && s->lname && s->lname == s->name && !s->ns && best > 2) { *key = s->lname; best = 2; }
    }
    return best;
}

static void gal_buildindex_(gal_t *t, gal_doc *d, gal_rules *RS)
{
    gal_rindex *X = &RS->ix;
    i32 natoms = d->x->atoms.base + d->x->atoms.n + 1;
    X->natoms = natoms;
    X->idb = NEW(t, natoms + 1, i32);
    X->clb = NEW(t, natoms + 1, i32);
    X->tgb = NEW(t, natoms + 1, i32);
    // count
    i32 nid = 0, ncl = 0, ntg = 0, nun = 0;
    for (i32 pass = 0; pass < 2; pass++) {
        if (pass) {
            // offsets
            i32 a = 0, b = 0, c = 0;
            for (i32 q = 0; q <= natoms; q++) {
                i32 x = X->idb[q]; X->idb[q] = a; a += x;
                x = X->clb[q]; X->clb[q] = b; b += x;
                x = X->tgb[q]; X->tgb[q] = c; c += x;
            }
            X->ide = NEW(t, nid + 1, gal_rentry);
            X->cle = NEW(t, ncl + 1, gal_rentry);
            X->tge = NEW(t, ntg + 1, gal_rentry);
            X->uni = NEW(t, nun + 1, gal_rentry);
        }
        for (i32 r = 0; r < RS->nr; r++) {
            if (!RS->active[r]) continue;
            gal_rule const *R = &RS->r[r];
            gal_sellist L = R->S->lists[R->list];
            for (i32 k = 0; k < L.n; k++) {
                gal_complex const *c = &R->S->c[L.first + k];
                gal_atom key = 0;
                i32 kind = gal_rkey_(R->S, c, &key);
                if (key >= natoms) kind = 3;
                gal_rentry e = {r, L.first + k, c->spec};
                if (!pass) {
                    if (kind == 0) { X->idb[key]++; nid++; }
                    else if (kind == 1) { X->clb[key]++; ncl++; }
                    else if (kind == 2) { X->tgb[key]++; ntg++; }
                    else nun++;
                } else {
                    if (kind == 0) X->ide[X->idb[key]++] = e;
                    else if (kind == 1) X->cle[X->clb[key]++] = e;
                    else if (kind == 2) X->tge[X->tgb[key]++] = e;
                    else X->uni[X->nuni++] = e;
                }
            }
        }
    }
    // the fill pass advanced each offset to its bucket's end: shift back
    for (i32 q = natoms; q > 0; q--) { X->idb[q] = X->idb[q-1]; X->clb[q] = X->clb[q-1]; X->tgb[q] = X->tgb[q-1]; }
    X->idb[0] = X->clb[0] = X->tgb[0] = 0;
}

// A matched rule for an element: its cascade key and the rule.
typedef struct { u64 key; i32 rule; u8 imp; u8 pseudo; } gal_match;

// How many shadow roots hold the scope (a shadow root node, 0 for the
// document), at most 3.
static i32 gal_scopedepth_(gal_doc *d, gal_einfo const *E, i32 sc)
{
    i32 n = 0;
    while (sc && n < 3 && (d->nodes[sc].flags & GAL_N_SHADOWROOT)) {
        n++;
        i32 h = d->nodes[d->nodes[sc].parent].elem;
        if (h < 0) break;
        sc = E[h].scope;
    }
    return n;
}

// The cascade's context bits for declarations from a scope this deep:
// the outer context wins for normal declarations, the inner one for
// !important (CSS Cascade 5, 6.1).
static u64 gal_ctxkey_(i32 depth, b32 imp)
{
    return (u64)(imp ? depth : 3 - depth) << 59;
}

// The cascade key: origin and importance level, shadow context (ctx,
// from gal_ctxkey_), layer, style attribute, specificity, and order.
static u64 gal_cascadekey_(gal_rules const *RS, i32 rule, u32 spec, b32 imp, b32 styleattr, u64 ctx)
{
    gal_rule const *R = &RS->r[rule];
    u64 level;
    if (!imp) level = R->origin;                       // 0 UA, 1 user, 2 author
    else level = 5 - R->origin;                        // 3 author!, 4 user!, 5 UA!
    u64 lr = (u64)RS->layerrank[rule];
    if (imp) lr = (u64)RS->maxrank - lr;
    if (lr > 0x3ff) lr = 0x3ff;
    u32 a = spec >> 20, b = spec >> 10 & 1023, c = spec & 1023;
    if (a > 255) a = 255;
    if (b > 255) b = 255;
    if (c > 255) c = 255;
    u64 sp = (u64)a << 16 | (u64)b << 8 | c;
    u64 order = (u64)rule & 0xffffff;
    return level << 61 | ctx | lr << 49 | (u64)(styleattr ? 1 : 0) << 48 | sp << 24 | order;
}

// Sort matches by key (stable merge sort into scratch).
static void gal_sortmatches_(gal_match *v, i32 n, gal_match *tmp)
{
    for (i32 w = 1; w < n; w *= 2) {
        for (i32 lo = 0; lo < n; lo += 2 * w) {
            i32 mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
            i32 a = lo, b = mid, k = lo;
            while (a < mid && b < hi) tmp[k++] = v[b].key < v[a].key ? v[b++] : v[a++];
            while (a < mid) tmp[k++] = v[a++];
            while (b < hi) tmp[k++] = v[b++];
        }
        for (i32 q = 0; q < n; q++) v[q] = tmp[q];
    }
}

// ---- per-document style state ----

typedef struct gal_sstate_ {
    gal_ruleset **sets; i32 nsets;   // UA first, then the document's sheets
    i32 *setfirst;                    // first rule of each set in the merged list
    gal_rules RS;
    gal_einfo *E;
    gal_decl **sattr; i32 *nsattr;    // style attribute declarations by element
    gal_decl **hint; i32 *nhint;      // presentational hints by element
    gal_cstyle init;
    gal_cstyle const **pseudo;        // nelems * GAL_PSEUDO_COUNT
    gal_customs const **customs;      // by element (also in the style)
    gal_media media;
    b32 dark;
    gal_extprop *props; i32 nprops, cprops;   // registered custom properties
    gal_kfrule const **kf; gal_kfblock const **kfb; i32 nkf, ckf, ckfb;   // @keyframes that apply, in order
    // Shadow trees (declarative shadow DOM): per rule, the shadow root its
    // sheet is in (0: the document's or the UA's); per element, the
    // element it inherits from in the flat tree (-1: none); per node, the
    // slot it is assigned to (null: no shadow roots)
    i32 *rscope;
    i32 *fpar;
    i32 const *slotof;
} gal_sstate;

// Scratch for one worker.
typedef struct {
    gal_t t;
    gal_arena arena;
    gal_match *m, *tmp; i32 cm;
    gal_decl const *win[GAL_P_COUNT];
    gal_decl const *prev[GAL_P_COUNT];
    u8 wlev[GAL_P_COUNT];
    gal_decl const **cust; i32 ncust, ccust;
    b32 failed;
    gal_nthcache nth;
} gal_wstate;

typedef struct {
    gal_doc *d;
    gal_sstate *st;
    gal_wstate *w; i32 nw;
    i32 *order;       // elements by level
    i32 *levelstart;  // levels: order[levelstart[l] .. levelstart[l+1])
    i32 level;        // the level being run
    gal_media const *m;
} gal_sjob;

#define GAL_STYLE_CHUNK 64

static gal_cstyle const *gal_parentstyle_(gal_doc *d, gal_sstate *st, i32 e)
{
    i32 p = st->fpar[e];
    return p >= 0 ? &d->styles[p] : &st->init;
}

// Collect winners from sorted matches of one pseudo kind (0: the
// element). Style attribute declarations are added at their place.
static void gal_cascade_(gal_wstate *W, gal_rules const *RS, gal_match const *m, i32 n, i32 pseudo,
                         gal_decl const *sa, i32 nsa, gal_decl const *hn, i32 nhn)
{
    for (i32 q = 0; q < GAL_P_COUNT; q++) { W->win[q] = 0; W->prev[q] = 0; W->wlev[q] = 0; }
    W->ncust = 0;
    for (i32 k = 0; k < n; k++) {
        if (m[k].pseudo != pseudo) continue;
        gal_decl const *dv;
        i32 nd;
        u8 origin;
        if (m[k].rule == -2) { dv = hn; nd = nhn; origin = GAL_ORIGIN_AUTHOR; }
        else if (m[k].rule < 0) { dv = sa; nd = nsa; origin = GAL_ORIGIN_AUTHOR; }
        else { dv = RS->r[m[k].rule].d; nd = RS->r[m[k].rule].nd; origin = RS->r[m[k].rule].origin; }
        for (i32 q = 0; q < nd; q++) {
            gal_decl const *dl = &dv[q];
            if (dl->imp != m[k].imp) continue;
            if (dl->prop == GAL_P_CUSTOM) {
                gal_raw const *r = (gal_raw const *)dl->v.p;
                i32 f = -1;
                for (i32 c = 0; c < W->ncust && f < 0; c++) {
                    if (gal_streq_(((gal_raw const *)W->cust[c]->v.p)->name, r->name)) f = c;
                }
                if (f < 0) *PUSH(&W->t, W->cust, W->ncust, W->ccust) = dl;
                else W->cust[f] = dl;
                continue;
            }
            i32 p = dl->prop;
            u8 lev = (u8)(origin + 1);
            if (W->win[p] && W->wlev[p] < lev) W->prev[p] = W->win[p];
            else if (!W->win[p]) W->prev[p] = 0;
            W->win[p] = dl;
            W->wlev[p] = lev;
        }
    }
}

static void gal_sortstr_(gal_str *names, gal_str *vals, i32 n)
{
    for (i32 i = 1; i < n; i++) {
        gal_str a = names[i], b = vals[i];
        i32 j = i;
        for (; j > 0; j--) {
            gal_str x = names[j-1];
            i32 cmp = 0;
            iz k = 0;
            for (; !cmp && k < x.len && k < a.len; k++) cmp = (i32)(u8)x.data[k] - (i32)(u8)a.data[k];
            if (!cmp) cmp = (i32)(x.len - a.len);
            if (cmp <= 0) break;
            names[j] = names[j-1];
            vals[j] = vals[j-1];
        }
        names[j] = a;
        vals[j] = b;
    }
}

// Registered custom properties: typed values, initial values when unset
// or invalid, no inheritance unless registered so.
static void gal_registered_(gal_cc *c, gal_cvars *V, gal_sstate *st, b32 root)
{
    gal_t *t = c->t;
    gal_customs const *cur = c->s->customs, *par = root ? 0 : c->parent->customs;
    i32 n0 = cur ? cur->n : 0;
    gal_str *names = NEW(t, n0 + st->nprops, gal_str), *vals = NEW(t, n0 + st->nprops, gal_str);
    i32 cnt = 0;
    for (i32 q = 0; q < n0; q++) {
        b32 reg = 0;
        for (i32 r = 0; r < st->nprops && !reg; r++) reg = gal_streq_(st->props[r].name, cur->names[q]);
        if (reg) continue;
        names[cnt] = cur->names[q];
        vals[cnt] = cur->values[q];
        cnt++;
    }
    for (i32 r = 0; r < st->nprops; r++) {
        gal_extprop const *P = &st->props[r];
        // declared on this element?
        b32 own = 0;
        gal_str text = {0, 0};
        for (i32 q = 0; q < V->n; q++) {
            if (!gal_streq_(V->names[q], P->name)) continue;
            if (V->state[q] == 2 && V->decl[q]->wide != GAL_W_INITIAL) { own = 1; text = V->out[q]; }
            else if (V->decl[q]->wide == GAL_W_INHERIT) { own = 0; text.data = 0; }
            break;
        }
        gal_buf b = {0, 0, 0};
        b32 have = 0;
        if (own) have = gal_typedvalue_(c, P->syntax, text, &b);
        if (!have && !own && P->inherits && par) {
            b32 f;
            gal_str pv = gal_customlookup_(par, P->name, &f);
            if (f) { gal_bputs_(t, &b, pv); have = 1; }
        }
        if (!have && P->initial.len) have = gal_typedvalue_(c, P->syntax, P->initial, &b);
        if (!have) continue;
        names[cnt] = P->name;
        vals[cnt].data = b.data ? b.data : "";
        vals[cnt].len = b.len;
        cnt++;
    }
    gal_sortstr_(names, vals, cnt);
    gal_customs *cs = NEW(t, 1, gal_customs);
    cs->n = cnt;
    cs->names = names;
    cs->values = vals;
    c->s->customs = cs;
}

// Compute a style from the winners in W into s.
static b32 gal_monoonly_(gal_cstyle const *s)
{
    return s && s->nfont_family == 1 && gal_strieq_(s->font_family[0], S("monospace"));
}

// Browsers size the generic monospace family smaller: a keyword size (and
// one inherited from a keyword) is 13/16 of the usual when the family is
// monospace alone (HTML's "medium" for <code> and <pre> is 13px).
static void gal_monosize_(gal_cstyle *s, gal_cstyle const *parent, gal_decl const *fs)
{
    b32 kw, declared = 0;
    if (!fs) kw = parent ? parent->font_size_kw : 1;
    else if (fs->wide == GAL_W_INITIAL) { kw = 1; declared = 1; }
    else if (fs->wide == GAL_W_INHERIT || fs->wide == GAL_W_UNSET) kw = parent ? parent->font_size_kw : 1;
    else if (!fs->pending && fs->wide == 0 && fs->v.kind == GAL_V_NUM && fs->v.num > 0) { kw = 1; declared = 1; }
    else kw = 0;
    if (!fs && !parent) declared = 1;
    s->font_size_kw = (u8)kw;
    if (!kw) return;
    b32 mono = gal_monoonly_(s), pmono = !declared && gal_monoonly_(parent);
    if (mono && !pmono) s->font_size = s->font_size * 13 / 16;
    else if (!mono && pmono) s->font_size = s->font_size * 16 / 13;
}

static void gal_computeone_(gal_sjob *J, gal_wstate *W, i32 e, gal_cstyle *s, gal_cstyle const *parent,
                            b32 root, i32 parentdisplay, b32 pseudo)
{
    gal_doc *d = J->d;
    gal_sstate *st = J->st;
    gal_cc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.t = &W->t;
    c.d = d;
    c.m = J->m;
    c.s = s;
    c.parent = parent;
    c.init = &st->init;
    c.root = root ? 0 : &d->styles[d->nodes[d->elems[0]].elem];
    c.node = d->elems[e];
    c.pseudo = pseudo;
    c.dark = st->dark;
    *s = st->init;
    for (i32 p = 0; p < GAL_P_COUNT; p++) if (gal_props_[p].inherited) gal_copyprop_(s, parent, p);
    s->font = parent->font;
    s->lang = parent->lang;
    // custom properties
    gal_customs const *inh = parent->customs;
    gal_cvars V;
    gal_zero_(&V, (iz)sizeof(V));
    if (W->ncust) {
        i32 n = W->ncust;
        V.n = n;
        V.names = NEW(&W->t, n, gal_str);
        V.decl = (gal_decl const **)NEW(&W->t, n, gal_decl *);
        V.out = NEW(&W->t, n, gal_str);
        V.state = NEW(&W->t, n, u8);
        for (i32 q = 0; q < n; q++) { V.decl[q] = W->cust[q]; V.names[q] = ((gal_raw const *)W->cust[q]->v.p)->name; }
        for (i32 q = 0; q < n; q++) { gal_str tmp; gal_varresolve_(&c, &V, inh, V.names[q], &tmp, 0); }
        // merge: inherited ones not overridden, plus the valid own ones
        i32 ni = inh ? inh->n : 0, cnt = 0;
        gal_str *names = NEW(&W->t, ni + n, gal_str), *vals = NEW(&W->t, ni + n, gal_str);
        for (i32 q = 0; q < ni; q++) {
            b32 over = 0;
            for (i32 r = 0; r < n && !over; r++) over = gal_streq_(V.names[r], inh->names[q]);
            if (!over) { names[cnt] = inh->names[q]; vals[cnt] = inh->values[q]; cnt++; }
        }
        for (i32 r = 0; r < n; r++) {
            if (V.state[r] != 2) continue;
            if (V.decl[r]->wide == GAL_W_INITIAL) continue;
            names[cnt] = V.names[r];
            vals[cnt] = V.out[r];
            cnt++;
        }
        gal_sortstr_(names, vals, cnt);
        gal_customs *cs = NEW(&W->t, 1, gal_customs);
        cs->n = cnt;
        cs->names = names;
        cs->values = vals;
        s->customs = cs;
    } else {
        s->customs = inh;
    }

    // order: color, fonts, line-height, then the rest
    static i32 const first[] = {
        GAL_P_COLOR, GAL_P_FONT_SIZE, GAL_P_FONT_FAMILY, GAL_P_FONT_WEIGHT, GAL_P_FONT_STYLE,
        GAL_P_FONT_STRETCH, GAL_P_LINE_HEIGHT,
    };
    u8 done[GAL_P_COUNT];
    for (i32 q = 0; q < GAL_P_COUNT; q++) done[q] = 0;
    for (i32 k = 0; k < countof(first); k++) {
        i32 p = first[k];
        if (p == GAL_P_LINE_HEIGHT) {
            // the font handle before line-height (lh, ex and ch need it)
            gal_cstyle const *pa = parent;
            b32 same = !root && pa->font_family == s->font_family && pa->nfont_family == s->nfont_family &&
                       pa->font_weight == s->font_weight && pa->font_style == s->font_style &&
                       pa->font_stretch == s->font_stretch;
            if (!same && d->cx->host.font) {
                gal_fontreq fr;
                fr.families = s->font_family;
                fr.nfamilies = s->nfont_family;
                fr.weight = s->font_weight;
                fr.style = s->font_style;
                fr.stretch = s->font_stretch;
                s->font = d->cx->host.font(d->cx->host.ctx, &fr);
            }
            c.have = 0;
        }
        if (W->win[p]) gal_ccdecl_(&c, &V, inh, W->win[p], W->prev[p]);
        done[p] = 1;
        if (p == GAL_P_FONT_FAMILY) gal_monosize_(s, root ? 0 : parent, W->win[GAL_P_FONT_SIZE]);
    }
    // registered custom properties compute now (em needs the font), and
    // later var()s see their typed values
    if (st->nprops) {
        gal_registered_(&c, &V, st, root);
        for (i32 q = 0; q < V.n; q++) {
            b32 f;
            gal_str tv = gal_customlookup_(s->customs, V.names[q], &f);
            if (f) { V.out[q] = tv; V.state[q] = 2; }
        }
    }
    for (i32 p = 0; p < GAL_P_COUNT; p++) {
        if (done[p] || !W->win[p]) continue;
        gal_ccdecl_(&c, &V, inh, W->win[p], W->prev[p]);
    }
    // the lang attribute
    if (!pseudo) {
        gal_str l = gal_attr_get(d, d->elems[e], GAL_A_lang);
        if (l.data) s->lang = l;
    }
    gal_fixup_(&c, root, parentdisplay, pseudo);
}

// The settled end state of CSS animations: finite ones that fill
// forwards (or both) end on a keyframe (100%, or 0% when the last
// iteration runs backwards); its declarations override the cascade below
// !important, and the style is computed again. Animations later in the
// list win. Fractional iteration counts end between keyframes: skipped.
static void gal_animend_(gal_sjob *J, gal_wstate *W, i32 e, gal_cstyle *s, gal_cstyle const *parent, b32 root,
                         i32 pdisp, b32 pseudo)
{
    gal_sstate *st = J->st;
    if (!st->nkf || !s->nanimation_name) return;
    gal_decl const *over[GAL_P_COUNT];
    b32 any = 0;
    for (i32 q = 0; q < GAL_P_COUNT; q++) over[q] = 0;
    for (i32 a = 0; a < s->nanimation_name; a++) {
        gal_str nm = s->animation_name[a];
        if (!nm.len) continue;
        u8 fill = s->animation_fill_mode[a % s->nanimation_fill_mode];
        f32 it = s->animation_iteration_count[a % s->nanimation_iteration_count];
        u8 dir = s->animation_direction[a % s->nanimation_direction];
        if (fill != GAL_ANIMFILL_FORWARDS && fill != GAL_ANIMFILL_BOTH) continue;
        if (it < 0 || it != (f32)(i32)it || it > 1e6f) continue;
        // the last iteration's direction
        i32 last = it > 0 ? (i32)it - 1 : 0;
        b32 fwd = dir == GAL_ANIMDIR_NORMAL || (dir == GAL_ANIMDIR_ALTERNATE && !(last & 1)) ||
                  (dir == GAL_ANIMDIR_ALTERNATE_REVERSE && (last & 1));
        f32 at = it == 0 ? (fwd ? 0.0f : 1.0f) : (fwd ? 1.0f : 0.0f);
        i32 k = -1;
        for (i32 q = st->nkf - 1; q >= 0 && k < 0; q--) if (gal_streq_(st->kf[q]->name, nm)) k = q;
        if (k < 0) continue;
        gal_kfrule const *kr = st->kf[k];
        for (i32 b = kr->b0; b < kr->b0 + kr->nb; b++) {
            gal_kfblock const *kb = &st->kfb[k][b];
            b32 hit = 0;
            for (i32 o = 0; o < kb->noffs && !hit; o++) hit = kb->offs[o] == at;
            if (!hit) continue;
            for (i32 q = 0; q < kb->nd; q++) {
                i32 p = kb->d[q].prop;
                if (p == GAL_P_CUSTOM || (p >= GAL_P_ANIMATION_NAME && p <= GAL_P_ANIMATION_FILL_MODE)) continue;
                over[p] = &kb->d[q];
                any = 1;
            }
        }
    }
    if (!any) return;
    for (i32 p = 0; p < GAL_P_COUNT; p++) {
        if (!over[p] || (W->win[p] && W->win[p]->imp)) continue;
        W->prev[p] = W->win[p];
        W->win[p] = over[p];
    }
    gal_computeone_(J, W, e, s, parent, root, pdisp, pseudo);
}

// Style one element: match, cascade, compute; and its pseudo-elements.
// Whether element e (self: one of its pseudo-elements) meets one
// @container condition: [<name>] <condition>, against the nearest
// ancestor query container (of that name), sized by the last layout.
// Unknown sizes and style() queries do not match.
static b32 gal_cqcond_(gal_sjob *J, gal_wstate *W, i32 e, b32 self, gal_cond const *k)
{
    gal_doc *d = J->d;
    gal_ctok const *T = k->ts->t;
    i32 i = k->beg;
    while (i < k->end && T[i].type == GAL_T_WS) i++;
    gal_str name = {0, 0};
    if (i < k->end && T[i].type == GAL_T_IDENT && !gal_vident_(&T[i], "not")) name = T[i++].s;
    i32 n = d->elems[e];
    if (!self) n = d->nodes[n].parent;
    for (i32 guard = 0; n > 0 && guard < (1 << 20); n = d->nodes[n].parent, guard++) {
        i32 a = d->nodes[n].type == GAL_ELEMENT ? d->nodes[n].elem : -1;
        if (a < 0) continue;
        gal_cstyle const *s = &d->styles[a];
        if (s->container_type == GAL_CONTAINER_NORMAL) continue;
        if (name.len) {
            b32 has = 0;
            for (i32 q = 0; q < s->ncontainer_name && !has; q++) has = gal_streq_(s->container_name[q], name);
            if (!has) continue;
        }
        f32 const *cq = d->x->cq;
        if (!cq || cq[2 * a] < 0) return 0;
        gal_media m2 = *J->m;
        m2.width = cq[2 * a];
        m2.height = s->container_type == GAL_CONTAINER_SIZE ? cq[2 * a + 1] : 0;
        m2.font_size = s->font_size;
        gal_mq q;
        q.m = &m2;
        q.ts = k->ts;
        q.depth = 0;
        q.t = &W->t;
        b32 ok = 1;
        b32 v = gal_mqcond_(&q, i, k->end, &ok);
        return ok && v;
    }
    return 0;
}

static b32 gal_cqrule_(gal_sjob *J, gal_wstate *W, i32 e, i32 r, b32 self)
{
    gal_ruleset const *R = J->st->RS.rset[r];
    for (i32 c = J->st->RS.r[r].cond; c >= 0; c = R->c[c].parent)
        if (R->c[c].kind == GAL_COND_CONTAINER && !gal_cqcond_(J, W, e, self, &R->c[c])) return 0;
    return 1;
}

static void gal_styleelem_(gal_sjob *J, gal_wstate *W, i32 e)
{
    gal_doc *d = J->d;
    gal_sstate *st = J->st;
    gal_rules const *RS = &st->RS;
    gal_rindex const *X = &RS->ix;
    gal_einfo const *ei = &st->E[e];
    i32 edepth = ei->scope ? gal_scopedepth_(d, st->E, ei->scope) : 0;   // its shadow context
    gal_node const *nd = &d->nodes[d->elems[e]];
    gal_mctx mc;
    gal_zero_(&mc, (iz)sizeof(mc));
    mc.d = d;
    mc.E = st->E;
    mc.scope = -1;
    mc.host = -1;
    mc.slotof = st->slotof;
    W->nth.t = &W->t;
    mc.nth = &W->nth;
    i32 nm = 0;
    u32 pseudos = 0;
    // candidate buckets
    gal_rentry const *bk[4 + 64];
    i32 bn[4 + 64], nb = 0;
    if (ei->id > 0 && ei->id < X->natoms) { bk[nb] = X->ide + X->idb[ei->id]; bn[nb++] = X->idb[ei->id + 1] - X->idb[ei->id]; }
    for (i32 q = 0; q < ei->ncls && nb < 64; q++) {
        gal_atom a = ei->cls[q];
        b32 dup = 0;
        for (i32 r = 0; r < q && !dup; r++) dup = ei->cls[r] == a;
        if (dup || a <= 0 || a >= X->natoms) continue;
        bk[nb] = X->cle + X->clb[a];
        bn[nb++] = X->clb[a + 1] - X->clb[a];
    }
    if (nd->name > 0 && nd->name < X->natoms) { bk[nb] = X->tge + X->tgb[nd->name]; bn[nb++] = X->tgb[nd->name + 1] - X->tgb[nd->name]; }
    bk[nb] = X->uni;
    bn[nb++] = X->nuni;
    for (i32 b = 0; b < nb; b++) {
        for (i32 k = 0; k < bn[b]; k++) {
            gal_rentry const *en = &bk[b][k];
            gal_rule const *R = &RS->r[en->rule];
            gal_complex const *cx = &R->S->c[en->complex];
            if (cx->pseudo == GAL_PSEUDO_COUNT) continue;   // pseudo-elements galley does not make
            // shadow trees: a sheet styles its own tree, and from there its
            // host (:host) and the light children in its slots (::slotted());
            // the document's author sheets do not reach into shadow trees
            i32 rs = st->rscope[en->rule];
            b32 outer = 0;
            mc.host = -1;
            mc.hscope = 0;
            if (ei->scope != rs && (rs || R->origin == GAL_ORIGIN_AUTHOR) &&
                gal_partat_(R->S->s + cx->first, cx->n, 0) >= 0) {
                // ::part(): an element of a shadow tree below the rule's
                mc.host = rs ? d->nodes[d->nodes[rs].parent].elem : -1;
                mc.hscope = rs;
                outer = 1;
            } else if (rs) {
                i32 host = d->nodes[d->nodes[rs].parent].elem;
                if (ei->scope != rs) {
                    i32 sl = st->slotof ? st->slotof[d->elems[e]] : 0;
                    if (e != host && !(sl && st->E[d->nodes[sl].elem].scope == rs)) continue;
                    outer = 1;
                }
                mc.host = host;
                mc.hscope = rs;
            } else if (ei->scope && R->origin == GAL_ORIGIN_AUTHOR) continue;
            if (!outer && !gal_bloomok_(cx, ei)) continue;
            mc.S = R->S;
            if (!gal_complexmatch_(&mc, cx, e)) continue;
            if (RS->active[en->rule] == 3 && !gal_cqrule_(J, W, e, en->rule, cx->pseudo != 0)) continue;
            for (i32 imp = 0; imp < 2; imp++) {
                if (imp ? !R->hasimp : !R->hasnorm) continue;
                if (nm + 2 > W->cm) {
                    i32 nc = W->cm ? W->cm * 2 : 64;
                    gal_match *a = NEWRAW(&W->t, nc, gal_match), *b2 = NEWRAW(&W->t, nc, gal_match);
                    gal_cpy_(a, W->m, (iz)nm * (iz)sizeof(gal_match));
                    W->m = a;
                    W->tmp = b2;
                    W->cm = nc;
                }
                gal_match *mt = &W->m[nm++];
                mt->key = gal_cascadekey_(RS, en->rule, en->spec, imp, 0,
                                          gal_ctxkey_(rs == ei->scope ? edepth : gal_scopedepth_(d, st->E, rs), imp));
                mt->rule = en->rule;
                mt->imp = (u8)imp;
                mt->pseudo = cx->pseudo;
                pseudos |= 1u << cx->pseudo;
            }
        }
    }
    // presentational hints: author, before every author rule
    gal_decl const *hn = st->hint ? st->hint[e] : 0;
    i32 nhn = st->nhint ? st->nhint[e] : 0;
    if (nhn) {
        if (nm + 2 > W->cm) {
            i32 nc = W->cm ? W->cm * 2 : 64;
            gal_match *a = NEWRAW(&W->t, nc, gal_match), *b2 = NEWRAW(&W->t, nc, gal_match);
            gal_cpy_(a, W->m, (iz)nm * (iz)sizeof(gal_match));
            W->m = a;
            W->tmp = b2;
            W->cm = nc;
        }
        gal_match *mt = &W->m[nm++];
        u64 lr = (u64)RS->maxrank;
        mt->key = (u64)2 << 61 | gal_ctxkey_(edepth, 0) | (lr > 0x3ff ? 0x3ff : lr) << 49;
        mt->rule = -2;
        mt->imp = 0;
        mt->pseudo = 0;
    }
    // the style attribute: author, above every selector
    gal_decl const *sa = st->sattr ? st->sattr[e] : 0;
    i32 nsa = st->nsattr ? st->nsattr[e] : 0;
    if (nsa) {
        for (i32 imp = 0; imp < 2; imp++) {
            if (nm + 2 > W->cm) {
                i32 nc = W->cm ? W->cm * 2 : 64;
                gal_match *a = NEWRAW(&W->t, nc, gal_match), *b2 = NEWRAW(&W->t, nc, gal_match);
                gal_cpy_(a, W->m, (iz)nm * (iz)sizeof(gal_match));
                W->m = a;
                W->tmp = b2;
                W->cm = nc;
            }
            gal_match *mt = &W->m[nm++];
            u64 level = imp ? 3 : 2;
            u64 lr = imp ? 0 : (u64)RS->maxrank;
            mt->key = level << 61 | gal_ctxkey_(edepth, imp) | (lr > 0x3ff ? 0x3ff : lr) << 49 | (u64)1 << 48;
            mt->rule = -1;
            mt->imp = (u8)imp;
            mt->pseudo = 0;
        }
    }
    gal_sortmatches_(W->m, nm, W->tmp);
    // the element
    gal_cascade_(W, RS, W->m, nm, 0, sa, nsa, hn, nhn);
    gal_cstyle *s = &d->styles[e];
    gal_cstyle const *parent = gal_parentstyle_(d, st, e);
    b32 root = st->fpar[e] < 0;
    i32 pdisp = root ? GAL_DISPLAY_BLOCK : parent->display;
    gal_computeone_(J, W, e, s, parent, root, pdisp, 0);
    gal_animend_(J, W, e, s, parent, root, pdisp, 0);
    struct gal_ctxx *XX = d->cx->x;
    for (i32 q = 0; XX && q < XX->nhooks; q++) XX->hooks[q].fn(XX->hooks[q].ctx, d, d->elems[e], 0, s);
    // pseudo-elements: ::before and ::after with content, ::marker on
    // list items, ::placeholder when styled
    b32 listitem = s->display == GAL_DISPLAY_LIST_ITEM || s->display == GAL_DISPLAY_INLINE_LIST_ITEM;
    for (i32 pk = GAL_PSEUDO_BEFORE; pk < GAL_PSEUDO_COUNT; pk++) {
        b32 want = (pseudos >> pk & 1) || (pk == GAL_PSEUDO_MARKER && listitem);
        if (!want || s->display == GAL_DISPLAY_NONE) continue;
        if (pk == GAL_PSEUDO_MARKER && !listitem) continue;
        gal_cascade_(W, RS, W->m, nm, pk, 0, 0, 0, 0);
        gal_cstyle *ps = NEW(&W->t, 1, gal_cstyle);
        gal_computeone_(J, W, e, ps, s, 0, s->display, 1);
        gal_animend_(J, W, e, ps, s, 0, s->display, 1);
        for (i32 q = 0; XX && q < XX->nhooks; q++) XX->hooks[q].fn(XX->hooks[q].ctx, d, d->elems[e], pk, ps);
        if (pk == GAL_PSEUDO_BEFORE || pk == GAL_PSEUDO_AFTER) {
            if (ps->content_kind != GAL_CONTENT_LIST || ps->display == GAL_DISPLAY_NONE) continue;
            if (pk == GAL_PSEUDO_BEFORE) s->has_before = 1; else s->has_after = 1;
        }
        if (pk == GAL_PSEUDO_MARKER) s->has_marker = 1;
        st->pseudo[(iz)e * GAL_PSEUDO_COUNT + pk] = ps;
    }
}

typedef struct { gal_sjob *J; i32 i, w; } gal_sjobarg;

static void gal_stylechunk_(void *arg)
{
    gal_sjobarg *a = (gal_sjobarg *)arg;
    gal_sjob *J = a->J;
    gal_wstate *W = &J->w[a->w];
    i32 l = J->level;
    i32 b = J->levelstart[l] + a->i * GAL_STYLE_CHUNK, e = J->levelstart[l + 1];
    if (b + GAL_STYLE_CHUNK < e) e = b + GAL_STYLE_CHUNK;
    for (i32 k = b; k < e; k++) {
        gal_mark mk = gal_save(W->t.arena);
        (void)mk;
        gal_styleelem_(J, W, J->order[k]);
    }
}

static void gal_stylejob_(void *arg, i32 i, i32 w)
{
    gal_sjob *J = (gal_sjob *)arg;
    gal_wstate *W = &J->w[w];
    if (W->failed) return;
    gal_sjobarg a = {J, i, w};
    if (!gal_run_(&W->t, &J->d->cx->host, gal_stylechunk_, &a)) W->failed = 1;
}

// ---- sheets of a document ----

typedef struct {
    gal_comp C;
    gal_sheetsrc src;
    gal_ruleset *out;
    gal_t t;
    gal_arena arena;
    b32 failed;
} gal_sheetjob;

typedef struct { gal_doc *d; gal_sheetjob *jobs; gal_t *main; b32 workers; } gal_sheetrun;

static void gal_sheetcompile_(void *arg)
{
    gal_sheetjob *j = (gal_sheetjob *)arg;
    j->C.t = &j->t;
    j->out = NEW(&j->t, 1, gal_ruleset);
    j->C.R = j->out;
    gal_compsheet_(&j->C, &j->src);
}

static void gal_sheetjob_(void *arg, i32 i, i32 w)
{
    gal_sheetrun *r = (gal_sheetrun *)arg;
    gal_sheetjob *j = &r->jobs[i];
    (void)w;
    if (!gal_run_(&j->t, &r->d->cx->host, gal_sheetcompile_, j)) j->failed = 1;
}

// The text of an element's text children (for <style>).
static gal_str gal_textof_(gal_t *t, gal_doc *d, i32 node)
{
    gal_node *N = d->nodes;
    i32 c = N[node].first;
    if (c && N[c].type == GAL_TEXT && !N[c].next) return N[c].text;
    gal_buf b = {0, 0, 0};
    for (; c; c = N[c].next) if (N[c].type == GAL_TEXT) gal_bputs_(t, &b, N[c].text);
    gal_str r = {b.data ? b.data : "", b.len};
    return r;
}

static b32 gal_relstylesheet_(gal_str rel)
{
    b32 ok = 0;
    for (iz i = 0; i < rel.len;) {
        while (i < rel.len && gal_isspace_((u8)rel.data[i])) i++;
        iz j = i;
        while (j < rel.len && !gal_isspace_((u8)rel.data[j])) j++;
        gal_str w = {rel.data + i, j - i};
        if (gal_strieq_(w, S("stylesheet"))) ok = 1;
        if (gal_strieq_(w, S("alternate"))) return 0;   // alternative sheets start disabled
        i = j;
    }
    return ok;
}

// A type attribute browsers load as CSS: absent, empty or text/css. As
// Chromium: a style element's must be exactly that (no spaces or
// parameters); a link's is a MIME type whose essence is text/css.
static b32 gal_csstype_(gal_str ty, b32 link)
{
    if (link) {
        iz k = 0;
        while (k < ty.len && ty.data[k] != ';') k++;
        ty = gal_trim_((gal_str){ty.data, k});
    }
    return !ty.len || gal_strieq_(ty, S("text/css"));
}

// The shadow root (template node) a node is in, 0 for the document, or
// -1 inside an inert template's contents (never styles anything).
static i32 gal_sheetscope_(gal_doc *d, i32 node)
{
    i32 scope = 0;
    for (i32 a = d->nodes[node].parent; a; a = d->nodes[a].parent) {
        if (d->nodes[a].ns != GAL_NS_HTML || d->nodes[a].name != GAL_A_template) continue;
        if (!(d->nodes[a].flags & GAL_N_SHADOWROOT)) return -1;
        if (!scope) scope = a;
    }
    return scope;
}

// Host-added sheets (gal_add_sheet), kept on the document.
typedef struct gal_extrasheet { gal_str css, url; u8 origin; struct gal_extrasheet *next; } gal_extrasheet;

// ---- context: the UA sheet ----

typedef struct { gal_t *t; gal_ctx *cx; } gal_uajob;

static void gal_compileua_job_(void *arg)
{
    gal_uajob *j = (gal_uajob *)arg;
    gal_ctx *cx = j->cx;
    struct gal_ctxx *X = gal_ctxx_(cx);
    if (!X) gal_oom_(j->t);
    gal_comp C;
    gal_zero_(&C, (iz)sizeof(C));
    C.t = j->t;
    C.cx = cx;
    C.R = NEW(j->t, 1, gal_ruleset);
    gal_sheetsrc src;
    gal_zero_(&src, (iz)sizeof(src));
    // the sheet is kept in pieces (C99 compilers need only accept string
    // literals up to 4095 bytes)
    gal_buf ua = {0, 0, 0};
    for (i32 q = 0; q < countof(gal_uacss_); q++) {
        iz n = 0;
        while (gal_uacss_[q][n]) n++;
        gal_bput_(j->t, &ua, gal_uacss_[q], n);
    }
    src.css.data = ua.data;
    src.css.len = ua.len;
    src.url = S("galley:ua");
    src.origin = GAL_ORIGIN_UA;
    src.cond = -1;
    gal_compsheet_(&C, &src);
    if (X->uacss.len) {
        src.css.data = X->uacss.data;
        src.css.len = X->uacss.len;
        src.url = S("galley:ua-ext");
        gal_compsheet_(&C, &src);
    }
    X->ua = C.R;
}

// (Re)compile the context's UA rules: at gal_new and after each
// gal_ext_uastyle, before any document exists.
static b32 gal_compileua_(gal_ctx *cx)
{
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_uajob j = {&t, cx};
    return gal_run_(&t, &cx->host, gal_compileua_job_, &j);
}

// Custom at-rules: the extension's callback sees the prelude and block.
static void gal_ext_atrule_(gal_comp *C, gal_ctoks const *ts, gal_cssnode const *n)
{
    struct gal_ctxx *X = C->cx->x;
    if (!X) return;
    for (i32 q = 0; q < X->natrule; q++) {
        if (!gal_strieq_(X->atrule[q].name, n->name)) continue;
        if (!C->d) return;   // not in the UA sheet
        X->atrule[q].fn(X->atrule[q].ctx, C->d, ts, n->pre, n->pre + n->npre,
                        n->hasblock ? n->blk : -1, n->hasblock ? n->blk + n->nblk : -1);
        return;
    }
}

// ---- presentational hints ----

// HTML attributes that style (the rendering section's presentational
// hints), as CSS text for one element; empty when none apply.
static void gal_hintlen_(gal_t *t, gal_buf *b, char const *prop, gal_str v, b32 pctok)
{
    v = gal_trim_(v);
    iz i = 0;
    while (i < v.len && (gal_isdigit_((u8)v.data[i]) || v.data[i] == '.')) i++;
    if (!i) return;
    iz n = 0;
    while (prop[n]) n++;
    gal_bput_(t, b, prop, n);
    gal_bputc_(t, b, ':');
    gal_bput_(t, b, v.data, i);
    if (i < v.len && v.data[i] == '%' && pctok) gal_bputc_(t, b, '%');
    else if (i < v.len && v.data[i] == '%') return;
    else gal_bputs_(t, b, S("px"));
    gal_bputc_(t, b, ';');
}

static void gal_svghint_(gal_t *t, gal_buf *b, char const *prop, gal_str v)
{
    v = gal_trim_(v);
    iz i = 0, j;
    while (i < v.len && (gal_isdigit_((u8)v.data[i]) || v.data[i] == '.')) i++;
    if (!i) return;
    for (j = i; j < v.len; j++) if (!gal_isalpha_((u8)v.data[j]) && v.data[j] != '%') return;
    iz n = 0;
    while (prop[n]) n++;
    gal_bput_(t, b, prop, n);
    gal_bputc_(t, b, ':');
    gal_bput_(t, b, v.data, v.len);
    if (i == v.len) gal_bputs_(t, b, S("px"));
    gal_bputc_(t, b, ';');
}

static void gal_hintcolor_(gal_t *t, gal_buf *b, char const *prop, gal_str v)
{
    v = gal_trim_(v);
    if (!v.len) return;
    iz n = 0;
    while (prop[n]) n++;
    gal_bput_(t, b, prop, n);
    gal_bputc_(t, b, ':');
    // legacy colors: "#rrggbb", "rrggbb" or a name
    b32 hex = v.len == 6 || v.len == 3;
    for (iz i = 0; i < v.len && hex; i++) hex = gal_ishex_((u8)v.data[i]);
    if (hex) gal_bputc_(t, b, '#');
    for (iz i = 0; i < v.len; i++) if (v.data[i] != ';' && v.data[i] != '}' && v.data[i] != '{') gal_bputc_(t, b, v.data[i]);
    gal_bputc_(t, b, ';');
}

static void gal_hintalign_(gal_t *t, gal_buf *b, gal_str v, b32 block)
{
    v = gal_trim_(v);
    if (gal_strieq_(v, S("left"))) gal_bputs_(t, b, block ? S("text-align:-webkit-left;") : S("text-align:left;"));
    else if (gal_strieq_(v, S("right"))) gal_bputs_(t, b, block ? S("text-align:-webkit-right;") : S("text-align:right;"));
    else if (gal_strieq_(v, S("center")) || gal_strieq_(v, S("middle"))) gal_bputs_(t, b, block ? S("text-align:-webkit-center;") : S("text-align:center;"));
    else if (gal_strieq_(v, S("justify"))) gal_bputs_(t, b, S("text-align:justify;"));
}

static gal_str gal_hints_(gal_t *t, gal_doc *d, i32 node)
{
    gal_node const *n = &d->nodes[node];
    gal_buf b = {0, 0, 0};
    // (cells take hints from their table's attributes)
    if (!n->nattr && !(n->ns == GAL_NS_HTML && (n->name == GAL_A_td || n->name == GAL_A_th))) { gal_str none = {0, 0}; return none; }
    gal_atom a = n->name;
    gal_str v;
    if (n->ns == GAL_NS_SVG) {
        // width and height are presentation attributes: CSS lengths, where
        // a bare number is px and a percentage is of the containing block
        if (a == GAL_A_svg) {
            gal_svghint_(t, &b, "width", gal_attr_get(d, node, GAL_A_width));
            gal_svghint_(t, &b, "height", gal_attr_get(d, node, GAL_A_height));
        }
        // the painting presentation attributes (SVG 2): declarations of the
        // same name (bare numbers are px for the lengths)
        static char const *const pres[] = {
            "fill", "stroke", "fill-opacity", "stroke-opacity", "stroke-miterlimit", "stroke-dasharray",
            "stroke-linecap", "stroke-linejoin", "fill-rule", "clip-rule", "opacity", "color", "display",
            "visibility", "font-family", "font-weight", "font-style", "overflow",
            "stroke-width", "stroke-dashoffset", "font-size",   // lengths: last
        };
        for (i32 q = 0; q < n->nattr; q++) {
            gal_attr const *at = &d->attrs[n->attr + q];
            if (at->ns) continue;
            gal_str nm = gal_atom_name(d, at->name), v = at->value;
            b32 bad = 0;
            for (iz k = 0; k < v.len && !bad; k++) bad = v.data[k] == ';' || v.data[k] == '{' || v.data[k] == '}' || v.data[k] == '!';
            if (bad) continue;
            for (i32 r = 0; r < (i32)countof(pres); r++) {
                iz pl = 0;
                while (pres[r][pl]) pl++;
                gal_str z = {pres[r], pl};
                if (!gal_streq_(nm, z)) continue;
                if (r >= (i32)countof(pres) - 3) {
                    // a bare number is px; anything else as written
                    gal_str tv = gal_trim_(v);
                    iz i = 0;
                    while (i < tv.len && (gal_isdigit_((u8)tv.data[i]) || tv.data[i] == '.' || (!i && tv.data[i] == '-'))) i++;
                    gal_bput_(t, &b, z.data, z.len);
                    gal_bputc_(t, &b, ':');
                    gal_bput_(t, &b, tv.data, tv.len);
                    if (i && i == tv.len) gal_bputs_(t, &b, S("px"));
                    gal_bputc_(t, &b, ';');
                } else {
                    gal_bput_(t, &b, z.data, z.len);
                    gal_bputc_(t, &b, ':');
                    gal_bput_(t, &b, v.data, v.len);
                    gal_bputc_(t, &b, ';');
                }
                break;
            }
        }
        gal_str r = {b.data, b.len};
        return r;
    }
    if (n->ns != GAL_NS_HTML) { gal_str none = {0, 0}; return none; }
    // sizes of embedded content
    // (not canvas: its attributes are its natural size, not CSS)
    if (a == GAL_A_img || a == GAL_A_video || a == GAL_A_iframe || a == GAL_A_embed ||
        a == GAL_A_object || a == GAL_A_table || a == GAL_A_td || a == GAL_A_th || a == GAL_A_col ||
        a == GAL_A_hr || (a == GAL_A_input && gal_strieq_(gal_attr_get(d, node, GAL_A_type), S("image")))) {
        if ((v = gal_attr_get(d, node, GAL_A_width)).data) gal_hintlen_(t, &b, "width", v, 1);
        if (a != GAL_A_hr && a != GAL_A_col && (v = gal_attr_get(d, node, GAL_A_height)).data) gal_hintlen_(t, &b, "height", v, 1);
    }
    if (a == GAL_A_img || a == GAL_A_video || a == GAL_A_canvas ||
        (a == GAL_A_input && gal_strieq_(gal_attr_get(d, node, GAL_A_type), S("image")))) {
        // width and height map to aspect-ratio: auto w / h (both numbers)
        gal_str aw = gal_trim_(gal_attr_get(d, node, GAL_A_width)), ah = gal_trim_(gal_attr_get(d, node, GAL_A_height));
        iz i = 0, j = 0;
        while (i < aw.len && (gal_isdigit_((u8)aw.data[i]) || aw.data[i] == '.')) i++;
        while (j < ah.len && (gal_isdigit_((u8)ah.data[j]) || ah.data[j] == '.')) j++;
        if (i && j && !(i < aw.len && aw.data[i] == '%') && !(j < ah.len && ah.data[j] == '%')) {
            gal_bputs_(t, &b, S("aspect-ratio:auto "));
            gal_bput_(t, &b, aw.data, i);
            gal_bputs_(t, &b, S("/"));
            gal_bput_(t, &b, ah.data, j);
            gal_bputc_(t, &b, ';');
        }
    }
    if (a == GAL_A_tr && (v = gal_attr_get(d, node, GAL_A_height)).data) gal_hintlen_(t, &b, "height", v, 1);
    if (a == GAL_A_marquee) {
        if ((v = gal_attr_get(d, node, GAL_A_width)).data) gal_hintlen_(t, &b, "width", v, 1);
        if ((v = gal_attr_get(d, node, GAL_A_height)).data) gal_hintlen_(t, &b, "height", v, 1);
        if ((v = gal_attr_get(d, node, GAL_A_hspace)).data) { gal_hintlen_(t, &b, "margin-left", v, 0); gal_hintlen_(t, &b, "margin-right", v, 0); }
        if ((v = gal_attr_get(d, node, GAL_A_vspace)).data) { gal_hintlen_(t, &b, "margin-top", v, 0); gal_hintlen_(t, &b, "margin-bottom", v, 0); }
        if ((v = gal_attr_get(d, node, GAL_A_bgcolor)).data) gal_hintcolor_(t, &b, "background-color", v);
    }
    if (a == GAL_A_img || a == GAL_A_object || a == GAL_A_iframe) {
        if ((v = gal_attr_get(d, node, GAL_A_hspace)).data) { gal_hintlen_(t, &b, "margin-left", v, 0); gal_hintlen_(t, &b, "margin-right", v, 0); }
        if ((v = gal_attr_get(d, node, GAL_A_vspace)).data) { gal_hintlen_(t, &b, "margin-top", v, 0); gal_hintlen_(t, &b, "margin-bottom", v, 0); }
        if ((v = gal_attr_get(d, node, GAL_A_align)).data) {
            if (gal_strieq_(v, S("left"))) gal_bputs_(t, &b, S("float:left;"));
            else if (gal_strieq_(v, S("right"))) gal_bputs_(t, &b, S("float:right;"));
            else if (gal_strieq_(v, S("middle"))) gal_bputs_(t, &b, S("vertical-align:middle;"));
            else if (gal_strieq_(v, S("top"))) gal_bputs_(t, &b, S("vertical-align:top;"));
            else if (gal_strieq_(v, S("bottom"))) gal_bputs_(t, &b, S("vertical-align:bottom;"));
        }
        if (a == GAL_A_img && (v = gal_attr_get(d, node, GAL_A_border)).data) {
            gal_hintlen_(t, &b, "border-width", v, 0);
            gal_bputs_(t, &b, S("border-style:solid;"));
        }
    }
    // tables
    if (a == GAL_A_table) {
        if ((v = gal_attr_get(d, node, GAL_A_cellspacing)).data) gal_hintlen_(t, &b, "border-spacing", v, 0);
        if ((v = gal_attr_get(d, node, GAL_A_border)).data) {
            gal_str tv = gal_trim_(v);
            if (!tv.len) tv = S("1");
            gal_hintlen_(t, &b, "border-width", tv, 0);
            gal_bputs_(t, &b, S("border-style:outset;"));
        }
        if ((v = gal_attr_get(d, node, GAL_A_align)).data) {
            if (gal_strieq_(v, S("center"))) gal_bputs_(t, &b, S("margin-left:auto;margin-right:auto;"));
            else if (gal_strieq_(v, S("left"))) gal_bputs_(t, &b, S("float:left;"));
            else if (gal_strieq_(v, S("right"))) gal_bputs_(t, &b, S("float:right;"));
        }
    }
    if (a == GAL_A_td || a == GAL_A_th) {
        // the table's cellpadding and border
        i32 tb = n->parent;
        while (tb && !(d->nodes[tb].type == GAL_ELEMENT && d->nodes[tb].name == GAL_A_table)) tb = d->nodes[tb].parent;
        if (tb) {
            if ((v = gal_attr_get(d, tb, GAL_A_cellpadding)).data) gal_hintlen_(t, &b, "padding", v, 1);
            gal_str bv = gal_attr_get(d, tb, GAL_A_border);
            if (bv.data && !(gal_trim_(bv).len == 1 && gal_trim_(bv).data[0] == '0')) gal_bputs_(t, &b, S("border:1px inset gray;"));
        }
        if (gal_attr_get(d, node, GAL_A_nowrap).data) gal_bputs_(t, &b, S("white-space:nowrap;"));
    }
    if (a == GAL_A_td || a == GAL_A_th || a == GAL_A_tr || a == GAL_A_tbody || a == GAL_A_thead || a == GAL_A_tfoot) {
        if ((v = gal_attr_get(d, node, GAL_A_align)).data) gal_hintalign_(t, &b, v, 1);   // aligns nested tables too
        if ((v = gal_attr_get(d, node, GAL_A_valign)).data) {
            v = gal_trim_(v);
            if (gal_strieq_(v, S("top")) || gal_strieq_(v, S("middle")) || gal_strieq_(v, S("bottom")) || gal_strieq_(v, S("baseline"))) {
                gal_bputs_(t, &b, S("vertical-align:"));
                gal_bputs_(t, &b, v);
                gal_bputc_(t, &b, ';');
            }
        }
    }
    if (a == GAL_A_body || a == GAL_A_table || a == GAL_A_td || a == GAL_A_th || a == GAL_A_tr ||
        a == GAL_A_tbody || a == GAL_A_thead || a == GAL_A_tfoot) {
        if ((v = gal_attr_get(d, node, GAL_A_bgcolor)).data) gal_hintcolor_(t, &b, "background-color", v);
        if ((v = gal_trim_(gal_attr_get(d, node, GAL_A_background))).len) {
            gal_bputs_(t, &b, S("background-image:url(\""));
            for (iz i = 0; i < v.len; i++) {
                char c = v.data[i];
                if (c == '"' || c == '\\') { gal_bputc_(t, &b, '\\'); gal_bputc_(t, &b, c); }
                else if (c == '\n' || c == '\r' || c == '\f') gal_bputs_(t, &b, S("\\a "));
                else gal_bputc_(t, &b, c);
            }
            gal_bputs_(t, &b, S("\");"));
        }
    }
    if (a == GAL_A_a && gal_attr_get(d, node, GAL_A_href).data) {
        // <body link>: the color of unvisited links (galley has no visited)
        i32 bd = n->parent;
        while (bd > 0 && !(d->nodes[bd].type == GAL_ELEMENT && d->nodes[bd].name == GAL_A_body && d->nodes[bd].ns == GAL_NS_HTML))
            bd = d->nodes[bd].parent;
        if (bd > 0 && (v = gal_attr_get(d, bd, GAL_A_link)).data) gal_hintcolor_(t, &b, "color", v);
    }
    if (a == GAL_A_body) {
        if ((v = gal_attr_get(d, node, GAL_A_text)).data) gal_hintcolor_(t, &b, "color", v);
        if ((v = gal_attr_get(d, node, GAL_A_marginwidth)).data) { gal_hintlen_(t, &b, "margin-left", v, 0); gal_hintlen_(t, &b, "margin-right", v, 0); }
        if ((v = gal_attr_get(d, node, GAL_A_marginheight)).data) { gal_hintlen_(t, &b, "margin-top", v, 0); gal_hintlen_(t, &b, "margin-bottom", v, 0); }
    }
    if (a == GAL_A_div || a == GAL_A_p || a == GAL_A_h1 || a == GAL_A_h2 || a == GAL_A_h3 || a == GAL_A_h4 ||
        a == GAL_A_h5 || a == GAL_A_h6 || a == GAL_A_caption || a == GAL_A_legend) {
        if ((v = gal_attr_get(d, node, GAL_A_align)).data) gal_hintalign_(t, &b, v, a == GAL_A_div || a == GAL_A_caption);
    }
    if (a == GAL_A_font) {
        if ((v = gal_attr_get(d, node, GAL_A_color)).data) gal_hintcolor_(t, &b, "color", v);
        if ((v = gal_attr_get(d, node, GAL_A_face)).data) {
            gal_bputs_(t, &b, S("font-family:"));
            for (iz i = 0; i < v.len; i++) if (v.data[i] != ';' && v.data[i] != '{' && v.data[i] != '}') gal_bputc_(t, &b, v.data[i]);
            gal_bputc_(t, &b, ';');
        }
        if ((v = gal_trim_(gal_attr_get(d, node, GAL_A_size))).len) {
            // legacy font sizes 1..7, absolute or relative to 3
            i32 rel = v.data[0] == '+' ? 1 : v.data[0] == '-' ? -1 : 0;
            i32 k = 0;
            for (iz i = rel ? 1 : 0; i < v.len && gal_isdigit_((u8)v.data[i]); i++) k = k * 10 + (v.data[i] - '0');
            if (rel) k = 3 + rel * k;
            if (k < 1) k = 1;
            if (k > 7) k = 7;
            static char const *const kw[] = {"x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large"};
            gal_bputs_(t, &b, S("font-size:"));
            iz l = 0;
            while (kw[k - 1][l]) l++;
            gal_bput_(t, &b, kw[k - 1], l);
            gal_bputc_(t, &b, ';');
        }
    }
    if (a == GAL_A_hr) {
        if ((v = gal_attr_get(d, node, GAL_A_size)).data) gal_hintlen_(t, &b, "height", v, 0);
        if (gal_attr_get(d, node, GAL_A_noshade).data) gal_bputs_(t, &b, S("border-style:solid;background-color:gray;"));
        if ((v = gal_attr_get(d, node, GAL_A_align)).data) {
            if (gal_strieq_(v, S("left"))) gal_bputs_(t, &b, S("margin-left:0;margin-right:auto;"));
            else if (gal_strieq_(v, S("right"))) gal_bputs_(t, &b, S("margin-left:auto;margin-right:0;"));
        }
        if ((v = gal_attr_get(d, node, GAL_A_color)).data) gal_hintcolor_(t, &b, "color", v);
    }
    if (a == GAL_A_ol || a == GAL_A_ul || a == GAL_A_li) {
        if ((v = gal_trim_(gal_attr_get(d, node, GAL_A_type))).len) {
            char const *ty = 0;
            if (v.len == 1) {
                switch (v.data[0]) {
                case '1': ty = "decimal"; break;
                case 'a': ty = "lower-alpha"; break;
                case 'A': ty = "upper-alpha"; break;
                case 'i': ty = "lower-roman"; break;
                case 'I': ty = "upper-roman"; break;
                }
            } else if (gal_strieq_(v, S("disc"))) ty = "disc";
            else if (gal_strieq_(v, S("circle"))) ty = "circle";
            else if (gal_strieq_(v, S("square"))) ty = "square";
            if (ty) {
                gal_bputs_(t, &b, S("list-style-type:"));
                iz l = 0;
                while (ty[l]) l++;
                gal_bput_(t, &b, ty, l);
                gal_bputc_(t, &b, ';');
            }
        }
    }
    gal_str r = {b.data, b.len};
    return r;
}

// ---- gal_style ----

typedef struct {
    gal_t *t;
    gal_doc *d;
    gal_media const *m;
} gal_stylearg;

static void gal_mergelayers_(gal_t *t, gal_sstate *st)
{
    gal_ruleset G;
    gal_zero_(&G, (iz)sizeof(G));
    gal_layer *root = PUSH(t, G.l, G.nl, G.cl);
    root->parent = -1;
    i32 **maps = NEW(t, st->nsets, i32 *);
    for (i32 s = 0; s < st->nsets; s++) {
        gal_ruleset *R = st->sets[s];
        i32 nl = R->nl ? R->nl : 1;
        maps[s] = NEW(t, nl, i32);
        for (i32 q = 1; q < R->nl; q++) {
            i32 gp = R->l[q].parent >= 0 ? maps[s][R->l[q].parent] : 0;
            gal_str nm = R->l[q].name;
            i32 found = -1;
            if (nm.len) {
                for (i32 g = 1; g < G.nl && found < 0; g++) {
                    if (G.l[g].parent == gp && G.l[g].name.len && gal_streq_(G.l[g].name, nm)) found = g;
                }
            }
            if (found < 0) {
                gal_layer *l = PUSH(t, G.l, G.nl, G.cl);
                l->parent = gp;
                l->name = nm;
                found = G.nl - 1;
            }
            maps[s][q] = found;
        }
    }
    gal_layerranks_(t, &G);
    st->RS.maxrank = G.l[0].rank;
    for (i32 s = 0; s < st->nsets; s++) {
        gal_ruleset *R = st->sets[s];
        for (i32 q = 0; q < R->nr; q++) {
            i32 lay = R->r[q].layer;
            i32 g = lay > 0 && lay < R->nl ? maps[s][lay] : 0;
            st->RS.layerrank[st->setfirst[s] + q] = G.l[g].rank;
        }
    }
}

static void gal_style_job_(void *arg)
{
    gal_stylearg *A = (gal_stylearg *)arg;
    (void)gal_compsheet_job_;   // (for tools that compile one sheet)
    gal_t *t = A->t;
    gal_doc *d = A->d;
    gal_ctx *cx = d->cx;
    gal_sstate *st = NEW(t, 1, gal_sstate);
    st->media = *A->m;
    if (st->media.dpr <= 0) st->media.dpr = 1;
    gal_media const *m = &st->media;
    st->dark = m->dark;
    d->x->style = st;
    // element facts (interns ids and classes before selectors look them up)
    st->E = NEW(t, d->nelems + 1, gal_einfo);
    gal_einfo_(t, d, st->E);
    // shadow trees: slots, and the flat tree's parents
    st->slotof = d->x->slotof = gal_assignslots_(t, d);
    st->fpar = NEW(t, d->nelems + 1, i32);
    for (i32 e = 0; e < d->nelems; e++) {
        i32 p = st->E[e].parent;
        if (st->slotof) {
            i32 node = d->elems[e], pn = d->nodes[node].parent;
            gal_node const *P = &d->nodes[pn];
            if (P->flags & GAL_N_SHADOWROOT) p = d->nodes[P->parent].elem;            // a shadow tree's top: the host
            else if (st->slotof[node]) p = d->nodes[st->slotof[node]].elem;           // assigned: its slot
        }
        st->fpar[e] = p;
    }

    // sheet sources: host sheets (user, then author), then the document's
    gal_sheetsrc *srcs = 0;
    i32 ns = 0, cs = 0;
    for (i32 origin = GAL_ORIGIN_USER; origin <= GAL_ORIGIN_AUTHOR; origin++) {
        for (gal_extrasheet *x = d->x->extra; x; x = x->next) {
            if (x->origin != origin) continue;
            gal_sheetsrc *s = PUSH(t, srcs, ns, cs);
            s->css = x->css; s->url = x->url; s->origin = (u8)origin; s->cond = -1;
        }
    }
    gal_node *N = d->nodes;
    gal_str preferred = {0, 0};
    for (i32 e = 0; e < d->nelems; e++) {
        i32 node = d->elems[e];
        gal_node *n = &N[node];
        if (n->ns != GAL_NS_HTML && !(n->ns == GAL_NS_SVG && n->name == GAL_A_style)) continue;
        if (n->name != GAL_A_style && n->name != GAL_A_link) continue;
        i32 scope = gal_sheetscope_(d, node);
        if (!gal_csstype_(gal_attr_get(d, node, GAL_A_type), n->name == GAL_A_link) || scope < 0) continue;
        // titled sheets: the first title is the preferred set, other
        // titles are alternatives and start disabled
        gal_str title = n->ns == GAL_NS_HTML ? gal_attr_get(d, node, GAL_A_title) : (gal_str){0, 0};
        if (title.len && n->name == GAL_A_link && !gal_relstylesheet_(gal_attr_get(d, node, GAL_A_rel))) title.len = 0;
        if (title.len) {
            if (!preferred.data) preferred = title;
            else if (!gal_streq_(title, preferred)) continue;
        }
        gal_str css = {0, 0}, url = d->url, media = {0, 0};
        if (n->name == GAL_A_style) {
            css = gal_textof_(t, d, node);
            media = gal_attr_get(d, node, GAL_A_media);
        } else if (n->name == GAL_A_link && n->ns == GAL_NS_HTML) {
            gal_str rel = gal_attr_get(d, node, GAL_A_rel), href = gal_attr_get(d, node, GAL_A_href);
            if (!gal_relstylesheet_(rel) || !href.data || gal_attr_get(d, node, GAL_A_disabled).data) continue;
            href = gal_urlclean_(t, href);
            if (ns >= GAL_MAX_SHEETS) { gal_limit_(t, S("style sheets")); continue; }
            gal_host const *h = &cx->host;
            if (!h->fetch || !h->fetch(h->ctx, d->url, href, d->arena, &css)) {
                gal_diag_(t, GAL_D_LOAD, href, d->url, -1);
                continue;
            }
            url = gal_urljoin_(t, d->url, href);
            media = gal_attr_get(d, node, GAL_A_media);
        } else continue;
        if (ns >= GAL_MAX_SHEETS) { gal_limit_(t, S("style sheets")); continue; }
        gal_sheetsrc *s = PUSH(t, srcs, ns, cs);
        s->css = css; s->url = url; s->origin = GAL_ORIGIN_AUTHOR; s->cond = -1;
        s->layer = 0;
        s->scope = scope;
        s->media = media;   // the media attribute: a condition made when compiling
    }
    // style attributes
    st->sattr = NEW(t, d->nelems + 1, gal_decl *);
    st->nsattr = NEW(t, d->nelems + 1, i32);
    for (i32 e = 0; e < d->nelems; e++) {
        i32 node = d->elems[e];
        gal_str sv = gal_attr_get(d, node, GAL_A_style);
        if (!sv.data || !sv.len || d->nodes[node].ns == GAL_NS_MATHML) continue;
        gal_ctoks *ts = gal_ctokenize_(t, sv, 0);
        gal_cpar p;
        gal_zero_(&p, (iz)sizeof(p));
        p.t = t;
        p.ts = ts;
        gal_cparse_(&p, 0, ts->n - 1, GAL_CP_DECLS);
        gal_declv o = {0, 0, 0};
        for (i32 q = 0; q < p.n; q++) {
            if (p.v[q].kind != GAL_CN_DECL) continue;
            if (!gal_parsedecl_(t, cx, ts, &p.v[q], &o)) gal_diag_(t, GAL_D_DECL, p.v[q].name, S("style attribute"), -1);
        }
        st->sattr[e] = o.v;
        st->nsattr[e] = o.n;
    }

    // presentational hints
    st->hint = NEW(t, d->nelems + 1, gal_decl *);
    st->nhint = NEW(t, d->nelems + 1, i32);
    for (i32 e = 0; e < d->nelems; e++) {
        gal_str hv = gal_hints_(t, d, d->elems[e]);
        if (!hv.len) continue;
        gal_ctoks *ts = gal_ctokenize_(t, hv, 0);
        gal_cpar p;
        gal_zero_(&p, (iz)sizeof(p));
        p.t = t;
        p.ts = ts;
        gal_cparse_(&p, 0, ts->n - 1, GAL_CP_DECLS);
        gal_declv o = {0, 0, 0};
        for (i32 q = 0; q < p.n; q++) if (p.v[q].kind == GAL_CN_DECL) gal_parsedecl_(t, cx, ts, &p.v[q], &o);
        st->hint[e] = o.v;
        st->nhint[e] = o.n;
    }

    // compile the sheets, one job each
    gal_sheetjob *jobs = NEW(t, ns + 1, gal_sheetjob);
    b32 par = cx->workers.run && d->arena->grow && ns > 1;
    for (i32 q = 0; q < ns; q++) {
        gal_sheetjob *j = &jobs[q];
        j->src = srcs[q];
        j->C.cx = cx;
        j->C.d = d;
        j->C.m = m;
        j->C.nsheets = ns;
        j->t.cx = cx;
        j->t.doc = d;
        j->t.worker = par ? 1 : 0;
        j->t.urlbase = d->url;
        if (par) {
            j->arena.grow = d->arena->grow;
            j->arena.drop = d->arena->drop;
            j->arena.ctx = d->arena->ctx;
            j->t.arena = &j->arena;
        } else {
            j->t.arena = t->arena;
        }
    }
    gal_sheetrun run = {d, jobs, t, par};
    if (par) cx->workers.run(cx->workers.ctx, ns, gal_sheetjob_, &run);
    else for (i32 q = 0; q < ns; q++) gal_sheetjob_(&run, q, 0);
    for (i32 q = 0; q < ns; q++) {
        if (par) gal_splice_(d->arena, &jobs[q].arena);
        if (jobs[q].failed) gal_oom_(t);
    }

    // merge: UA rules, then each sheet's
    st->nsets = ns + 1;
    st->sets = NEW(t, ns + 1, gal_ruleset *);
    st->setfirst = NEW(t, ns + 2, i32);
    st->sets[0] = cx->x->ua;
    for (i32 q = 0; q < ns; q++) st->sets[q + 1] = jobs[q].out;
    i32 nr = 0;
    for (i32 s = 0; s < st->nsets; s++) { st->setfirst[s] = nr; nr += st->sets[s]->nr; }
    st->setfirst[st->nsets] = nr;
    if (nr >= (1 << 24)) gal_oom_(t);
    st->RS.r = NEW(t, nr + 1, gal_rule);
    st->RS.nr = nr;
    st->RS.active = NEW(t, nr + 1, u8);
    st->RS.rset = NEW(t, nr + 1, gal_ruleset const *);
    st->RS.layerrank = NEW(t, nr + 1, i32);
    st->rscope = NEW(t, nr + 1, i32);
    for (i32 s = 0; s < st->nsets; s++) {
        gal_ruleset *R = st->sets[s];
        u8 *memo = NEW(t, R->nc + 1, u8);
        for (i32 q = 0; q < R->nr; q++) {
            st->rscope[st->setfirst[s] + q] = s ? srcs[s - 1].scope : 0;
            st->RS.r[st->setfirst[s] + q] = R->r[q];
            i32 rq = st->setfirst[s] + q;
            st->RS.active[rq] = (u8)gal_condeval_(t, R, R->r[q].cond, m, memo);
            st->RS.rset[rq] = R;
            if (st->RS.active[rq])
                for (i32 c = R->r[q].cond; c >= 0; c = R->c[c].parent)
                    if (R->c[c].kind == GAL_COND_CONTAINER) { st->RS.active[rq] = 3; break; }
        }
    }
    gal_mergelayers_(t, st);
    gal_buildindex_(t, d, &st->RS);
    // :has() with simple arguments, once for the document (the UA sheet
    // has none, and its selectors are shared between documents)
    for (i32 s0 = 1; s0 < st->nsets; s0++) gal_hasprecompute_(t, d, st->E, &st->sets[s0]->S);
    // registered custom properties: the context's, then @property rules
    // (a later registration of the same name is ignored, as CSS does)
    {
        struct gal_ctxx *XX = cx->x;
        for (i32 s0 = -1; s0 < st->nsets; s0++) {
            gal_extprop const *v = s0 < 0 ? (XX ? XX->props : 0) : st->sets[s0]->props;
            i32 nv = s0 < 0 ? (XX ? XX->nprops : 0) : st->sets[s0]->nprops;
            for (i32 q = 0; q < nv; q++) {
                b32 dup = 0;
                for (i32 r = 0; r < st->nprops && !dup; r++) dup = gal_streq_(st->props[r].name, v[q].name);
                if (!dup) *PUSH(t, st->props, st->nprops, st->cprops) = v[q];
            }
        }
    }

    // @keyframes that apply (a later rule of the same name wins)
    for (i32 s0 = 0; s0 < st->nsets; s0++) {
        gal_ruleset *R = st->sets[s0];
        if (!R->nkfr) continue;
        u8 *memo = NEW(t, R->nc + 1, u8);
        for (i32 q = 0; q < R->nkfr; q++) {
            if (!gal_condeval_(t, R, R->kfr[q].cond, m, memo)) continue;
            i32 nk = st->nkf;
            *PUSH(t, st->kf, st->nkf, st->ckf) = &R->kfr[q];
            st->nkf = nk;
            *PUSH(t, st->kfb, st->nkf, st->ckfb) = R->kfb;
        }
    }

    // @font-face rules that apply, for the host to load before matching
    {
        gal_fontface *v = 0;
        i32 nv = 0, cv = 0;
        for (i32 s0 = 0; s0 < st->nsets; s0++) {
            gal_ruleset *R = st->sets[s0];
            if (!R->nff) continue;
            u8 *memo = NEW(t, R->nc + 1, u8);
            for (i32 q = 0; q < R->nff; q++)
                if (gal_condeval_(t, R, R->ffcond[q], m, memo)) *PUSH(t, v, nv, cv) = R->ff[q];
        }
        d->fontfaces = v;
        d->nfontfaces = nv;
        if (cx->host.fontface && !d->x->restyle) for (i32 q = 0; q < nv; q++) cx->host.fontface(cx->host.ctx, &v[q]);
    }

    // initial style, then levels
    gal_initstyle_(&st->init, m);
    d->styles = NEW(t, d->nelems + 1, gal_cstyle);
    st->pseudo = (gal_cstyle const **)NEW(t, (iz)(d->nelems + 1) * GAL_PSEUDO_COUNT, gal_cstyle *);
    i32 *depth = NEW(t, d->nelems + 1, i32);
    i32 maxd = 0;
    // (flat-tree parents may come later in tree order: a slot after the
    // light children assigned to it)
    for (i32 e = 0; e < d->nelems; e++) depth[e] = -1;
    for (i32 e = 0; e < d->nelems; e++) {
        if (depth[e] >= 0) continue;
        i32 n0 = 0, x = e;
        while (x >= 0 && depth[x] < 0 && n0 <= d->nelems) { n0++; x = st->fpar[x]; }
        i32 base = x >= 0 && depth[x] >= 0 ? depth[x] : -1;
        // set the chain from its top down
        for (i32 k = n0; k > 0; k--) {
            i32 y = e;
            for (i32 j = 1; j < k; j++) y = st->fpar[y];
            depth[y] = ++base;
        }
    }
    for (i32 e = 0; e < d->nelems; e++) if (depth[e] > maxd) maxd = depth[e];
    i32 *ls = NEW(t, maxd + 3, i32), *order = NEW(t, d->nelems + 1, i32);
    for (i32 e = 0; e < d->nelems; e++) ls[depth[e] + 1]++;
    for (i32 l = 1; l <= maxd + 2; l++) ls[l] += ls[l - 1];
    i32 *fill = NEW(t, maxd + 2, i32);
    for (i32 e = 0; e < d->nelems; e++) order[ls[depth[e]] + fill[depth[e]]++] = e;

    gal_sjob J;
    gal_zero_(&J, (iz)sizeof(J));
    J.d = d;
    J.st = st;
    J.m = m;
    J.order = order;
    J.levelstart = ls;
    b32 threads = cx->workers.run && d->arena->grow;
    J.nw = threads ? cx->workers.nworkers : 1;
    J.w = NEW(t, J.nw, gal_wstate);
    for (i32 w = 0; w < J.nw; w++) {
        gal_wstate *W = &J.w[w];
        W->t.cx = cx;
        W->t.doc = d;
        W->t.worker = threads ? 1 + w : 0;
        W->t.urlbase = d->url;
        if (threads) {
            W->arena.grow = d->arena->grow;
            W->arena.drop = d->arena->drop;
            W->arena.ctx = d->arena->ctx;
            W->t.arena = &W->arena;
        } else W->t.arena = t->arena;
    }
    for (i32 l = 0; l <= maxd; l++) {
        J.level = l;
        i32 cnt = ls[l + 1] - ls[l];
        i32 nj = (cnt + GAL_STYLE_CHUNK - 1) / GAL_STYLE_CHUNK;
        if (threads && nj > 1) cx->workers.run(cx->workers.ctx, nj, gal_stylejob_, &J);
        else for (i32 q = 0; q < nj; q++) gal_stylejob_(&J, q, 0);
        for (i32 w = 0; w < J.nw; w++) if (J.w[w].failed) goto done;
    }
done:
    for (i32 w = 0; w < J.nw; w++) {
        if (threads) gal_splice_(d->arena, &J.w[w].arena);
        if (J.w[w].failed) gal_oom_(t);
    }
}

int32_t gal_style(gal_doc *d, gal_media const *m)
{
    if (!d || d->failed || !m) return 0;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = d->cx;
    t.arena = d->arena;
    t.doc = d;
    t.urlbase = d->url;
    gal_stylearg a = {&t, d, m};
    if (!gal_run_(&t, &d->cx->host, gal_style_job_, &a)) {
        d->failed = 1;
        d->styles = 0;
        gal_diag_(&t, GAL_D_OOM, S("gal_style"), S(""), -1);
        return 0;
    }
    d->x->smedia = *m;
    d->x->hascq = 0;
    for (i32 e = 0; e < d->nelems && !d->x->hascq; e++) d->x->hascq = d->styles[e].container_type != GAL_CONTAINER_NORMAL;
    return 1;
}

typedef struct { gal_t *t; gal_doc *d; gal_str css, url; i32 origin; } gal_addsheetarg;

static void gal_addsheet_job_(void *arg)
{
    gal_addsheetarg *a = (gal_addsheetarg *)arg;
    gal_extrasheet *x = NEW(a->t, 1, gal_extrasheet);
    x->css = a->css;
    x->url = a->url;
    x->origin = (u8)a->origin;
    gal_extrasheet **p = &a->d->x->extra;
    while (*p) p = &(*p)->next;
    *p = x;
}

int32_t gal_add_sheet(gal_doc *d, gal_str css, gal_str url, int32_t origin)
{
    if (!d || d->failed || origin < GAL_ORIGIN_USER || origin > GAL_ORIGIN_AUTHOR) return 0;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = d->cx;
    t.arena = d->arena;
    gal_addsheetarg a = {&t, d, css, url, origin};
    return gal_run_(&t, &d->cx->host, gal_addsheet_job_, &a);
}

gal_cstyle const *gal_style_of(gal_doc *d, int32_t node)
{
    if (!d || !d->styles || node <= 0 || node >= d->nnodes || d->nodes[node].type != GAL_ELEMENT) return 0;
    return &d->styles[d->nodes[node].elem];
}

gal_cstyle const *gal_pseudo_style(gal_doc *d, int32_t node, int32_t pseudo)
{
    if (!gal_style_of(d, node) || pseudo <= 0 || pseudo >= GAL_PSEUDO_COUNT) return 0;
    gal_sstate *st = d->x->style;
    return st->pseudo[(iz)d->nodes[node].elem * GAL_PSEUDO_COUNT + pseudo];
}

gal_str gal_custom_get(gal_doc *d, int32_t node, gal_str name)
{
    gal_str none = {0, 0};
    gal_cstyle const *s = gal_style_of(d, node);
    if (!s) return none;
    b32 f;
    gal_str v = gal_customlookup_(s->customs, name, &f);
    return f ? v : none;
}

gal_media gal_screen(float width, float height)
{
    gal_media m;
    gal_zero_(&m, (iz)sizeof(m));
    m.width = width;
    m.height = height;
    m.dpr = 1;
    m.type = GAL_MEDIA_SCREEN;
    m.hover = 1;
    m.pointer = 2;
    m.color = 8;
    m.font_size = 16;
    return m;
}

// ---- dumping computed values ----

static void gal_outnum_(gal_out *o, f64 v)
{
    char tmp[64];
    i32 n = 0;
    if (!(v == v)) v = 0;
    if (v < 0) { tmp[n++] = '-'; v = -v; }
    if (v > 1e15) v = 1e15;   // dumps stay finite text
    u64 w = (u64)(v * 1000 + 0.5);
    u64 ip = w / 1000, fp = w % 1000;
    if (n && !w) n = 0;
    char rev[24];
    i32 r = 0;
    do { rev[r++] = (char)('0' + ip % 10); ip /= 10; } while (ip);
    while (r) tmp[n++] = rev[--r];
    if (fp) {
        tmp[n++] = '.';
        tmp[n++] = (char)('0' + fp / 100);
        tmp[n++] = (char)('0' + fp / 10 % 10);
        tmp[n++] = (char)('0' + fp % 10);
        while (tmp[n-1] == '0') n--;
    }
    gal_out_(o, tmp, n);
}

static void gal_outlen_(gal_out *o, gal_len const *l)
{
    switch (l->kind) {
    case GAL_L_AUTO: gal_outz_(o, "auto"); return;
    case GAL_L_NONE: gal_outz_(o, "none"); return;
    case GAL_L_NORMAL: gal_outz_(o, "normal"); return;
    case GAL_L_MIN_CONTENT: gal_outz_(o, "min-content"); return;
    case GAL_L_MAX_CONTENT: gal_outz_(o, "max-content"); return;
    case GAL_L_CONTENT: gal_outz_(o, "content"); return;
    case GAL_L_STRETCH: gal_outz_(o, "stretch"); return;
    case GAL_L_FR: gal_outnum_(o, l->px); gal_outz_(o, "fr"); return;
    case GAL_L_CALC: gal_outz_(o, "calc(...)"); return;
    case GAL_L_FIT_CONTENT:
        if (!l->hasarg) { gal_outz_(o, "fit-content"); return; }
        gal_outz_(o, "fit-content(");
        break;
    }
    if (l->haspct && l->px != 0) {
        gal_outz_(o, "calc(");
        gal_outnum_(o, l->pct);
        gal_outz_(o, "% + ");
        gal_outnum_(o, l->px);
        gal_outz_(o, "px)");
    } else if (l->haspct) {
        gal_outnum_(o, l->pct);
        gal_outz_(o, "%");
    } else {
        gal_outnum_(o, l->px);
        gal_outz_(o, "px");
    }
    if (l->kind == GAL_L_FIT_CONTENT) gal_outz_(o, ")");
}

static void gal_outcolor_(gal_out *o, gal_color c)
{
    b32 a = c.a < 1;
    gal_outz_(o, a ? "rgba(" : "rgb(");
    f32 v[3] = {c.r, c.g, c.b};
    for (i32 q = 0; q < 3; q++) {
        if (q) gal_outz_(o, ", ");
        f64 x = v[q] * 255;
        gal_outnum_(o, (f64)(i64)(x + (x < 0 ? -0.5 : 0.5)));
    }
    if (a) { gal_outz_(o, ", "); gal_outnum_(o, c.a); }
    gal_outz_(o, ")");
}

static void gal_outkw_(gal_out *o, i32 set, i32 v)
{
    if (v >= 0 && v < gal_kwsets_[set].n) gal_outs_(o, gal_kwsets_[set].s[v]);
    else gal_outnum_(o, v);
}

static void gal_outtracks_(gal_out *o, gal_tracks const *T)
{
    if (T->subgrid) { gal_outz_(o, "subgrid"); return; }
    if (!T->n) { gal_outz_(o, "none"); return; }
    for (i32 q = 0; q < T->n; q++) {
        if (q) gal_outz_(o, " ");
        if (q == T->rep) gal_outz_(o, T->autorep == 1 ? "repeat(auto-fill, " : "repeat(auto-fit, ");
        if (T->maxnames && T->nnames[q]) {
            gal_outz_(o, "[");
            for (i32 k = 0; k < T->nnames[q]; k++) {
                if (k) gal_outz_(o, " ");
                gal_outs_(o, T->names[q * T->maxnames + k]);
            }
            gal_outz_(o, "] ");
        }
        gal_track const *t = &T->t[q];
        b32 same = t->min.kind == t->max.kind && t->min.px == t->max.px && t->min.pct == t->max.pct;
        if (t->max.kind == GAL_L_FR && t->min.kind == GAL_L_AUTO) gal_outlen_(o, &t->max);
        else if (same) gal_outlen_(o, &t->min);
        else if (t->max.kind == GAL_L_FIT_CONTENT) gal_outlen_(o, &t->max);
        else {
            gal_outz_(o, "minmax(");
            gal_outlen_(o, &t->min);
            gal_outz_(o, ", ");
            gal_outlen_(o, &t->max);
            gal_outz_(o, ")");
        }
        if (q == T->rep + T->nrep - 1 && T->rep >= 0) gal_outz_(o, ")");
    }
}

// One property's computed value as CSS text.
static void gal_outprop_(gal_doc *d, gal_out *o, gal_cstyle const *s, i32 p)
{
    gal_propdef const *pd = &gal_props_[p];
    char const *f = (char const *)s + pd->off;
    switch (pd->type) {
    case GAL_PT_KW: gal_outkw_(o, pd->arg, *(u8 const *)f); break;
    case GAL_PT_DISPLAY: {
        i32 v = *(u8 const *)f;
        if (v >= GAL_DISPLAY_CUSTOM && d->cx->x && v - GAL_DISPLAY_CUSTOM < d->cx->x->ndisp) gal_outs_(o, d->cx->x->disp[v - GAL_DISPLAY_CUSTOM].name);
        else gal_outkw_(o, GAL_KS_DISPLAY, v);
        break;
    }
    case GAL_PT_ALIGN: {
        i32 v = *(u8 const *)f;
        if (v & GAL_ALIGN_SAFE) gal_outz_(o, "safe ");
        if (v & GAL_ALIGN_UNSAFE) gal_outz_(o, "unsafe ");
        if (v & GAL_ALIGN_LEGACYF) gal_outz_(o, "legacy ");
        gal_outkw_(o, GAL_KS_ALIGN, v & 0x1f);
        break;
    }
    case GAL_PT_LP: case GAL_PT_SVGLEN: gal_outlen_(o, (gal_len const *)f); break;
    case GAL_PT_BWIDTH: case GAL_PT_SPACING: case GAL_PT_PXLEN:
        gal_outnum_(o, *(f32 const *)f); gal_outz_(o, "px"); break;
    case GAL_PT_RADIUS: {
        gal_len const *r = (gal_len const *)f;
        gal_outlen_(o, &r[0]);
        gal_outz_(o, " ");
        gal_outlen_(o, &r[1]);
        break;
    }
    case GAL_PT_CURSOR: gal_outkw_(o, GAL_KS_CURSOR, s->cursor); break;
    case GAL_PT_DECOLINE:
        if (!s->text_decoration_line) gal_outz_(o, "none");
        else {
            b32 sp = 0;
            static char const *const nm[] = {"underline", "overline", "line-through", "blink"};
            for (i32 q = 0; q < 4; q++) if (s->text_decoration_line >> q & 1) { if (sp) gal_outz_(o, " "); gal_outz_(o, nm[q]); sp = 1; }
        }
        break;
    case GAL_PT_IMAGES:
        for (i32 q = 0; q < *GAL_LISTN_(s, pd); q++) {
            gal_image const *im = &(*GAL_LISTP_(s, pd, gal_image))[q];
            if (q) gal_outz_(o, ", ");
            if (im->kind == GAL_IMAGE_NONE) { gal_outz_(o, "none"); continue; }
            if (im->kind == GAL_IMAGE_URL) { gal_outz_(o, "url(\""); gal_outs_(o, im->url); gal_outz_(o, "\")"); continue; }
            if (im->repeating) gal_outz_(o, "repeating-");
            gal_outz_(o, im->kind == GAL_IMAGE_LINEAR ? "linear-gradient(" : im->kind == GAL_IMAGE_RADIAL ? "radial-gradient(" : "conic-gradient(");
            if (im->kind == GAL_IMAGE_LINEAR) { gal_outnum_(o, im->angle); gal_outz_(o, "deg, "); }
            else if (im->kind == GAL_IMAGE_CONIC) { gal_outz_(o, "from "); gal_outnum_(o, im->angle); gal_outz_(o, "deg, "); }
            else gal_outz_(o, im->circle ? "circle, " : "ellipse, ");
            for (i32 r = 0; r < im->nstops; r++) {
                if (r) gal_outz_(o, ", ");
                gal_outcolor_(o, im->stops[r].color);
                if (im->stops[r].pos.kind != GAL_L_AUTO) { gal_outz_(o, " "); gal_outlen_(o, &im->stops[r].pos); }
            }
            gal_outz_(o, ")");
        }
        break;
    case GAL_PT_BGPOS:
        for (i32 q = 0; q < *GAL_LISTN_(s, pd); q++) {
            gal_len const *ps = *GAL_LISTP_(s, pd, gal_len);
            if (q) gal_outz_(o, ", ");
            gal_outlen_(o, &ps[2*q]);
            gal_outz_(o, " ");
            gal_outlen_(o, &ps[2*q+1]);
        }
        break;
    case GAL_PT_BGSIZE:
        for (i32 q = 0; q < *GAL_LISTN_(s, pd); q++) {
            gal_bgsize const *z = &(*GAL_LISTP_(s, pd, gal_bgsize))[q];
            if (q) gal_outz_(o, ", ");
            if (z->kind == GAL_BGSIZE_COVER) gal_outz_(o, "cover");
            else if (z->kind == GAL_BGSIZE_CONTAIN) gal_outz_(o, "contain");
            else { gal_outlen_(o, &z->w); gal_outz_(o, " "); gal_outlen_(o, &z->h); }
        }
        break;
    case GAL_PT_BGREPEAT:
        for (i32 q = 0; q < *GAL_LISTN_(s, pd); q++) {
            u8 const *rp = *GAL_LISTP_(s, pd, u8);
            if (q) gal_outz_(o, ", ");
            gal_outkw_(o, GAL_KS_BGREPEAT, rp[2*q]);
            gal_outz_(o, " ");
            gal_outkw_(o, GAL_KS_BGREPEAT, rp[2*q+1]);
        }
        break;
    case GAL_PT_KWLIST: {
        u8 const *v = *GAL_LISTP_(s, pd, u8);
        i32 n = *GAL_LISTN_(s, pd);
        for (i32 q = 0; q < n; q++) { if (q) gal_outz_(o, ", "); gal_outkw_(o, pd->arg, v[q]); }
        break;
    }
    case GAL_PT_SHADOW: {
        gal_shadow const *v = p == GAL_P_BOX_SHADOW ? s->box_shadow : s->text_shadow;
        i32 n = p == GAL_P_BOX_SHADOW ? s->nbox_shadow : s->ntext_shadow;
        if (!n) gal_outz_(o, "none");
        for (i32 q = 0; q < n; q++) {
            if (q) gal_outz_(o, ", ");
            gal_outcolor_(o, v[q].color);
            gal_outz_(o, " ");
            gal_outnum_(o, v[q].x); gal_outz_(o, "px ");
            gal_outnum_(o, v[q].y); gal_outz_(o, "px ");
            gal_outnum_(o, v[q].blur); gal_outz_(o, "px");
            if (p == GAL_P_BOX_SHADOW) { gal_outz_(o, " "); gal_outnum_(o, v[q].spread); gal_outz_(o, "px"); }
            if (v[q].inset) gal_outz_(o, " inset");
        }
        break;
    }
    case GAL_PT_FILTER: {
        gal_filterfn const *v = p == GAL_P_FILTER ? s->filter : s->backdrop_filter;
        i32 n = p == GAL_P_FILTER ? s->nfilter : s->nbackdrop_filter;
        static char const *const nm[] = {"blur", "brightness", "contrast", "grayscale", "hue-rotate", "invert", "opacity",
                                         "saturate", "sepia", "drop-shadow"};
        if (!n) gal_outz_(o, "none");
        for (i32 q = 0; q < n; q++) {
            if (q) gal_outz_(o, " ");
            if (v[q].kind == GAL_FILTER_URL) { gal_outz_(o, "url(\""); gal_outs_(o, v[q].url); gal_outz_(o, "\")"); continue; }
            gal_outz_(o, nm[v[q].kind]);
            gal_outz_(o, "(");
            if (v[q].kind == GAL_FILTER_DROP_SHADOW) {
                gal_outcolor_(o, v[q].shadow.color);
                gal_outz_(o, " "); gal_outnum_(o, v[q].shadow.x); gal_outz_(o, "px ");
                gal_outnum_(o, v[q].shadow.y); gal_outz_(o, "px ");
                gal_outnum_(o, v[q].shadow.blur); gal_outz_(o, "px");
            } else {
                gal_outnum_(o, v[q].v);
                if (v[q].kind == GAL_FILTER_BLUR) gal_outz_(o, "px");
                if (v[q].kind == GAL_FILTER_HUE_ROTATE) gal_outz_(o, "deg");
            }
            gal_outz_(o, ")");
        }
        break;
    }
    case GAL_PT_CLIPPATH: {
        gal_clippath const *c = s->clip_path;
        static char const *const boxes[] = {"border-box", "padding-box", "content-box", "margin-box", "fill-box", "stroke-box", "view-box"};
        if (!c) { gal_outz_(o, "none"); break; }
        if (c->kind == GAL_CLIP_URL) { gal_outz_(o, "url(\""); gal_outs_(o, c->url); gal_outz_(o, "\")"); break; }
        if (c->kind == GAL_CLIP_INSET) {
            gal_outz_(o, "inset(");
            for (i32 q = 0; q < 4; q++) { if (q) gal_outz_(o, " "); gal_outlen_(o, &c->a[q]); }
            gal_outz_(o, " round ");
            for (i32 q = 0; q < 4; q++) { if (q) gal_outz_(o, " "); gal_outlen_(o, &c->radius[q][0]); }
            gal_outz_(o, " /");
            for (i32 q = 0; q < 4; q++) { gal_outz_(o, " "); gal_outlen_(o, &c->radius[q][1]); }
            gal_outz_(o, ")");
        } else if (c->kind == GAL_CLIP_CIRCLE || c->kind == GAL_CLIP_ELLIPSE) {
            gal_outz_(o, c->kind == GAL_CLIP_CIRCLE ? "circle(" : "ellipse(");
            for (i32 q = 0; q < (c->kind == GAL_CLIP_CIRCLE ? 1 : 2); q++) {
                if (c->rkind[q] == GAL_SHAPER_CLOSEST_SIDE) gal_outz_(o, "closest-side");
                else if (c->rkind[q] == GAL_SHAPER_FARTHEST_SIDE) gal_outz_(o, "farthest-side");
                else gal_outlen_(o, &c->a[q]);
                gal_outz_(o, " ");
            }
            gal_outz_(o, "at ");
            gal_outlen_(o, &c->center[0]); gal_outz_(o, " "); gal_outlen_(o, &c->center[1]);
            gal_outz_(o, ")");
        } else if (c->kind == GAL_CLIP_POLYGON) {
            gal_outz_(o, c->evenodd ? "polygon(evenodd, " : "polygon(");
            for (i32 q = 0; q < c->npts; q++) {
                if (q) gal_outz_(o, ", ");
                gal_outlen_(o, &c->pts[2*q]); gal_outz_(o, " "); gal_outlen_(o, &c->pts[2*q+1]);
            }
            gal_outz_(o, ")");
        }
        if (c->kind == GAL_CLIP_BOX || c->box) { if (c->kind != GAL_CLIP_BOX) gal_outz_(o, " "); gal_outz_(o, boxes[c->box]); }
        break;
    }
    case GAL_PT_CONTAIN: {
        static char const *const nm[] = {"size", "inline-size", "layout", "style", "paint"};
        b32 any = 0;
        for (i32 q = 0; q < 5; q++) if (s->contain >> q & 1) { if (any) gal_outz_(o, " "); gal_outz_(o, nm[q]); any = 1; }
        if (!any) gal_outz_(o, "none");
        break;
    }
    case GAL_PT_NAMELIST: {
        i32 n = *GAL_LISTN_(s, pd);
        if (!n) gal_outz_(o, "none");
        for (i32 q = 0; q < n; q++) { if (q) gal_outz_(o, " "); gal_outs_(o, (*GAL_LISTP_(s, pd, gal_str))[q]); }
        break;
    }
    case GAL_PT_STRLIST: case GAL_PT_TIMELIST: case GAL_PT_ITERLIST: {
        i32 n = *GAL_LISTN_(s, pd);
        for (i32 q = 0; q < n; q++) {
            if (q) gal_outz_(o, ", ");
            if (pd->type == GAL_PT_STRLIST) { gal_str v = (*GAL_LISTP_(s, pd, gal_str))[q]; if (v.len) gal_outs_(o, v); else gal_outz_(o, "none"); }
            else {
                f32 v = (*GAL_LISTP_(s, pd, f32))[q];
                if (pd->type == GAL_PT_ITERLIST && v < 0) gal_outz_(o, "infinite");
                else { gal_outnum_(o, v); if (pd->type == GAL_PT_TIMELIST) gal_outz_(o, "s"); }
            }
        }
        break;
    }
    case GAL_PT_TRANSFORM:
        if (!s->ntransform) gal_outz_(o, "none");
        for (i32 q = 0; q < s->ntransform; q++) {
            gal_transformfn const *t = &s->transform[q];
            if (q) gal_outz_(o, " ");
            if (t->kind == GAL_TF_TRANSLATE) {
                gal_outz_(o, t->z ? "translate3d(" : "translate(");
                gal_outlen_(o, &t->x); gal_outz_(o, ", "); gal_outlen_(o, &t->y);
                if (t->z) { gal_outz_(o, ", "); gal_outnum_(o, t->z); gal_outz_(o, "px"); }
                gal_outz_(o, ")");
            } else {
                f32 const *m = t->m;
                b32 is2d = !m[2] && !m[3] && !m[6] && !m[7] && !m[8] && !m[9] && m[10] == 1 && !m[11] && !m[14] && m[15] == 1;
                static i32 const ix2[6] = {0, 1, 4, 5, 12, 13};
                gal_outz_(o, is2d ? "matrix(" : "matrix3d(");
                for (i32 r = 0; r < (is2d ? 6 : 16); r++) { if (r) gal_outz_(o, ", "); gal_outnum_(o, m[is2d ? ix2[r] : r]); }
                gal_outz_(o, ")");
            }
        }
        break;
    case GAL_PT_CLIPRECT:
        if (s->clip_auto & 0x10) { gal_outz_(o, "auto"); break; }
        gal_outz_(o, "rect(");
        for (i32 q = 0; q < 4; q++) {
            if (q) gal_outz_(o, ", ");
            if (s->clip_auto >> q & 1) gal_outz_(o, "auto");
            else gal_outlen_(o, &s->clip_rect[q]);
        }
        gal_outz_(o, ")");
        break;
    case GAL_PT_POSITION: {
        gal_len const *l = (gal_len const *)f;
        gal_outlen_(o, &l[0]); gal_outz_(o, " "); gal_outlen_(o, &l[1]);
        break;
    }
    case GAL_PT_TORIGIN:
        gal_outlen_(o, &s->transform_origin[0]); gal_outz_(o, " "); gal_outlen_(o, &s->transform_origin[1]);
        if (s->transform_origin_z) { gal_outz_(o, " "); gal_outnum_(o, s->transform_origin_z); gal_outz_(o, "px"); }
        break;
    case GAL_PT_TRANSLATE:
        if (s->translate[0].kind == GAL_L_NONE) { gal_outz_(o, "none"); break; }
        gal_outlen_(o, &s->translate[0]); gal_outz_(o, " "); gal_outlen_(o, &s->translate[1]);
        if (s->translate_z) { gal_outz_(o, " "); gal_outnum_(o, s->translate_z); gal_outz_(o, "px"); }
        break;
    case GAL_PT_ROTATE:
        if (!s->rotate[4]) { gal_outz_(o, "none"); break; }
        for (i32 q = 0; q < 3; q++) { gal_outnum_(o, s->rotate[q]); gal_outz_(o, " "); }
        gal_outnum_(o, s->rotate[3]); gal_outz_(o, "deg");
        break;
    case GAL_PT_SCALE:
        if (!s->scale[3]) { gal_outz_(o, "none"); break; }
        for (i32 q = 0; q < 3; q++) { if (q) gal_outz_(o, " "); gal_outnum_(o, s->scale[q]); }
        break;
    case GAL_PT_COLOR: gal_outcolor_(o, *(gal_color const *)f); break;
    case GAL_PT_NUM: gal_outnum_(o, *(f32 const *)f); break;
    case GAL_PT_INT: gal_outnum_(o, *(i32 const *)f); break;
    case GAL_PT_CLAMP: if (*(i32 const *)f) gal_outnum_(o, *(i32 const *)f); else gal_outz_(o, "none"); break;
    case GAL_PT_COLCOUNT: if (!s->column_count) gal_outz_(o, "auto"); else gal_outnum_(o, s->column_count); break;
    case GAL_PT_ZINDEX: if (s->z_auto) gal_outz_(o, "auto"); else gal_outnum_(o, s->z_index); break;
    case GAL_PT_OPACITY: gal_outnum_(o, *(f32 const *)f); break;
    case GAL_PT_PAINT: {
        gal_paint const *pt = (gal_paint const *)f;
        if (pt->kind == GAL_PAINT_NONE) { gal_outz_(o, "none"); break; }
        if (pt->kind == GAL_PAINT_URL) {
            gal_outz_(o, "url(\""); gal_outs_(o, pt->url); gal_outz_(o, "\")");
            if (pt->fallback == GAL_PAINT_NONE) break;
            gal_outz_(o, " ");
        }
        gal_outcolor_(o, pt->color);
        break;
    }
    case GAL_PT_DASH: {
        if (!s->nstroke_dasharray) gal_outz_(o, "none");
        for (i32 q = 0; q < s->nstroke_dasharray; q++) { if (q) gal_outz_(o, ", "); gal_outlen_(o, &s->stroke_dasharray[q]); }
        break;
    }
    case GAL_PT_ASPECT:
        if (s->aspect_auto && s->aspect_ratio <= 0) gal_outz_(o, "auto");
        else { if (s->aspect_auto) gal_outz_(o, "auto "); gal_outnum_(o, s->aspect_ratio); gal_outz_(o, " / 1"); }
        break;
    case GAL_PT_FFAMILY:
        for (i32 q = 0; q < s->nfont_family; q++) { if (q) gal_outz_(o, ", "); gal_outs_(o, s->font_family[q]); }
        break;
    case GAL_PT_FSIZE: gal_outnum_(o, s->font_size); gal_outz_(o, "px"); break;
    case GAL_PT_FWEIGHT: gal_outnum_(o, s->font_weight); break;
    case GAL_PT_FSTYLE: gal_outkw_(o, GAL_KS_FONTSTYLE, s->font_style); break;
    case GAL_PT_FSTRETCH: gal_outnum_(o, s->font_stretch); gal_outz_(o, "%"); break;
    case GAL_PT_LHEIGHT:
        if (s->line_height_isnum) gal_outnum_(o, s->line_height_num);
        else gal_outlen_(o, &s->line_height);
        break;
    case GAL_PT_VALIGN:
        if (s->vertical_align == GAL_VALIGN_LENGTH) gal_outlen_(o, &s->vertical_align_len);
        else gal_outkw_(o, GAL_KS_VALIGN, s->vertical_align);
        break;
    case GAL_PT_TABSIZE: gal_outnum_(o, s->tab_size); if (!s->tab_size_isnum) gal_outz_(o, "px"); break;
    case GAL_PT_LISTTYPE:
        if (s->list_style_type_isstr) { gal_outz_(o, "\""); gal_outs_(o, s->list_style_type); gal_outz_(o, "\""); }
        else gal_outs_(o, s->list_style_type);
        break;
    case GAL_PT_IMAGE:
        if (!s->list_style_image.len) gal_outz_(o, "none");
        else { gal_outz_(o, "url(\""); gal_outs_(o, s->list_style_image); gal_outz_(o, "\")"); }
        break;
    case GAL_PT_CONTENT:
        if (s->content_kind == GAL_CONTENT_NORMAL) { gal_outz_(o, "normal"); break; }
        if (s->content_kind == GAL_CONTENT_NONE) { gal_outz_(o, "none"); break; }
        for (i32 q = 0; q < s->ncontent; q++) {
            gal_content const *c = &s->content[q];
            if (q) gal_outz_(o, " ");
            switch (c->kind) {
            case GAL_CONTENT_STRING: gal_outz_(o, "\""); gal_outs_(o, c->s); gal_outz_(o, "\""); break;
            case GAL_CONTENT_ATTR: gal_outz_(o, "attr("); gal_outs_(o, c->s); gal_outz_(o, ")"); break;
            case GAL_CONTENT_COUNTER: gal_outz_(o, "counter("); gal_outs_(o, c->s); gal_outz_(o, ")"); break;
            case GAL_CONTENT_COUNTERS: gal_outz_(o, "counters("); gal_outs_(o, c->s); gal_outz_(o, ")"); break;
            case GAL_CONTENT_OPEN_QUOTE: gal_outz_(o, "open-quote"); break;
            case GAL_CONTENT_CLOSE_QUOTE: gal_outz_(o, "close-quote"); break;
            case GAL_CONTENT_NO_OPEN_QUOTE: gal_outz_(o, "no-open-quote"); break;
            case GAL_CONTENT_NO_CLOSE_QUOTE: gal_outz_(o, "no-close-quote"); break;
            case GAL_CONTENT_URL: gal_outz_(o, "url(\""); gal_outs_(o, c->s); gal_outz_(o, "\")"); break;
            }
        }
        break;
    case GAL_PT_COUNTERS: {
        gal_counter const *v = p == GAL_P_COUNTER_RESET ? s->counter_reset : p == GAL_P_COUNTER_INCREMENT ? s->counter_increment : s->counter_set;
        i32 n = p == GAL_P_COUNTER_RESET ? s->ncounter_reset : p == GAL_P_COUNTER_INCREMENT ? s->ncounter_increment : s->ncounter_set;
        if (!n) gal_outz_(o, "none");
        for (i32 q = 0; q < n; q++) {
            if (q) gal_outz_(o, " ");
            if (v[q].reversed) gal_outz_(o, "reversed(");
            gal_outs_(o, v[q].name);
            if (v[q].reversed) gal_outz_(o, ")");
            gal_outz_(o, " ");
            gal_outnum_(o, v[q].value);
        }
        break;
    }
    case GAL_PT_QUOTES:
        if (s->nquotes < 0) gal_outz_(o, "auto");
        else if (!s->nquotes) gal_outz_(o, "none");
        for (i32 q = 0; q < s->nquotes; q++) { if (q) gal_outz_(o, " "); gal_outz_(o, "\""); gal_outs_(o, s->quotes[q]); gal_outz_(o, "\""); }
        break;
    case GAL_PT_TRACKS: gal_outtracks_(o, (gal_tracks const *)f); break;
    case GAL_PT_AREAS:
        if (!s->ngrid_areas) { gal_outz_(o, "none"); break; }
        for (i32 q = 0; q < s->ngrid_areas; q++) {
            gal_area const *a = &s->grid_areas[q];
            if (q) gal_outz_(o, ", ");
            gal_outs_(o, a->name);
            gal_outz_(o, " ");
            gal_outnum_(o, a->row0); gal_outz_(o, "/"); gal_outnum_(o, a->col0); gal_outz_(o, "/");
            gal_outnum_(o, a->row1); gal_outz_(o, "/"); gal_outnum_(o, a->col1);
        }
        break;
    case GAL_PT_GRIDFLOW: gal_outkw_(o, GAL_KS_GRIDFLOW, s->grid_auto_flow); break;
    case GAL_PT_GRIDLINE: {
        gal_gridline const *g = (gal_gridline const *)f;
        if (g->kind == GAL_GRIDLINE_AUTO) { gal_outz_(o, "auto"); break; }
        if (g->kind == GAL_GRIDLINE_SPAN) gal_outz_(o, "span ");
        if (g->n) gal_outnum_(o, g->n);
        if (g->name.len) {
            if (g->n) gal_outz_(o, " ");
            gal_outs_(o, g->name);
        }
        break;
    }
    case GAL_PT_BSPACING:
        gal_outnum_(o, s->border_spacing[0]); gal_outz_(o, "px ");
        gal_outnum_(o, s->border_spacing[1]); gal_outz_(o, "px");
        break;
    }
}

ptrdiff_t gal_dump_style(gal_doc *d, int32_t node, int32_t all, char *buf, ptrdiff_t cap)
{
    gal_out o = {buf, cap < 0 ? 0 : cap, 0};
    gal_cstyle const *s = gal_style_of(d, node);
    if (!s) return 0;
    gal_sstate *st = d->x->style;
    // the initial values as this element would compute them: border widths
    // and outline width zero (their styles are none), currentcolor as its color
    gal_cstyle init = st->init;
    for (i32 q = 0; q < 4; q++) init.border_width[q] = 0;
    init.outline_width = 0;
    init.column_rule_width = 0;
    for (i32 p = 0; p < GAL_P_COUNT; p++) {
        gal_propdef const *pd = &gal_props_[p];
        if (pd->type != GAL_PT_COLOR || pd->size != (u16)sizeof(gal_color)) continue;
        gal_color *c = (gal_color *)((char *)&init + pd->off);
        if (gal_iscurcolor_(*c)) *c = s->color;
    }
    for (i32 p = 0; p < GAL_P_COUNT; p++) {
        gal_propdef const *pd = &gal_props_[p];
        if (!all) {
            char const *a = (char const *)s + pd->off, *b = (char const *)&init + pd->off;
            b32 same = 1;
            for (i32 k = 0; k < pd->size && same; k++) same = a[k] == b[k];
            if (same) continue;
        }
        gal_outs_(&o, pd->name);
        gal_outz_(&o, ": ");
        gal_outprop_(d, &o, s, p);
        gal_outz_(&o, ";\n");
    }
    if (s->customs) {
        for (i32 q = 0; q < s->customs->n; q++) {
            gal_outs_(&o, s->customs->names[q]);
            gal_outz_(&o, ": ");
            gal_outs_(&o, s->customs->values[q]);
            gal_outz_(&o, ";\n");
        }
    }
    return o.len;
}
