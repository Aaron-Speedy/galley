// ----------------------------------------------------------------------
// Selectors Level 4
// ----------------------------------------------------------------------

// A complex selector is compiled to an array of simple selectors read
// right to left: the rightmost compound first, then a combinator entry,
// then the compound to its left, and so on. "div > p.x" is
// [p, .x, >, div]. Matching walks it from the start.
enum {
    GAL_SS_TYPE,        // name/lname: element name (as written, lowered)
    GAL_SS_UNIVERSAL,
    GAL_SS_ID, GAL_SS_CLASS,
    GAL_SS_ATTR,        // op: GAL_SA_; value; flags: GAL_SF_
    GAL_SS_PSEUDO,      // op: GAL_PC_
    GAL_SS_PSEUDOELEM,  // op: GAL_PSEUDO_
    GAL_SS_COMB,        // op: GAL_SC_ (the combinator to the left)
    GAL_SS_NEVER,       // never matches (unknown names, unsupported states)
};
enum { GAL_SC_DESC, GAL_SC_CHILD, GAL_SC_NEXT, GAL_SC_SUBSEQ };
enum { GAL_SA_EXISTS, GAL_SA_EQ, GAL_SA_INCLUDES, GAL_SA_DASH, GAL_SA_PREFIX,
       GAL_SA_SUFFIX, GAL_SA_SUBSTR };
enum { GAL_SF_ICASE = 1, GAL_SF_SCASE = 2, GAL_SF_ANYNS = 4, GAL_SF_NONS = 8 };

#define GAL_PSEUDOCLASSES(X) \
    X(ROOT, "root") X(EMPTY, "empty") X(FIRST_CHILD, "first-child") \
    X(LAST_CHILD, "last-child") X(ONLY_CHILD, "only-child") X(FIRST_OF_TYPE, "first-of-type") \
    X(LAST_OF_TYPE, "last-of-type") X(ONLY_OF_TYPE, "only-of-type") \
    X(NTH_CHILD, "nth-child") X(NTH_LAST_CHILD, "nth-last-child") \
    X(NTH_OF_TYPE, "nth-of-type") X(NTH_LAST_OF_TYPE, "nth-last-of-type") \
    X(NOT, "not") X(IS, "is") X(WHERE, "where") X(HAS, "has") \
    X(ANY_LINK, "any-link") X(LINK, "link") X(VISITED, "visited") \
    X(CHECKED, "checked") X(DISABLED, "disabled") X(ENABLED, "enabled") \
    X(REQUIRED, "required") X(OPTIONAL, "optional") X(READ_ONLY, "read-only") \
    X(READ_WRITE, "read-write") X(PLACEHOLDER_SHOWN, "placeholder-shown") \
    X(DEFAULT, "default") X(INDETERMINATE, "indeterminate") X(LANG, "lang") \
    X(DIR, "dir") X(SCOPE, "scope") X(DEFINED, "defined") X(HOVER, "hover") \
    X(INTERNAL_QUIRKS, "-internal-quirks") X(HOST, "host") X(HOST_CONTEXT, "host-context") \
    X(ACTIVE, "active") X(FOCUS, "focus") X(FOCUS_VISIBLE, "focus-visible") \
    X(FOCUS_WITHIN, "focus-within") X(TARGET, "target") X(OPEN, "open") \
    X(POPOVER_OPEN, "popover-open") X(MODAL, "modal") X(FULLSCREEN, "fullscreen") \
    X(AUTOFILL, "autofill") X(INVALID, "invalid") X(VALID, "valid") \
    X(IN_RANGE, "in-range") X(OUT_OF_RANGE, "out-of-range") X(USER_INVALID, "user-invalid") \
    X(USER_VALID, "user-valid") X(PLAYING, "playing") X(PAUSED, "paused") \
    X(SLOTTED, "-galley-slotted") X(PART, "-galley-part") X(CUSTOM, "-galley-custom")
enum {
#define X(id, s) GAL_PC_##id,
    GAL_PSEUDOCLASSES(X)
#undef X
};
static gal_str const gal_pcnames_[] = {
#define X(id, s) {s, (iz)sizeof(s)-1},
    GAL_PSEUDOCLASSES(X)
#undef X
};

typedef struct {
    u8  kind, op, flags, ns;   // ns: GAL_NS_ + 1 for type selectors with a namespace, 0 any
    gal_atom name, lname;
    gal_str value;
    i32 a, b;                  // An+B
    i32 sub;                   // nested selector list (index in gal_sels.lists), -1 none
} gal_simple;

typedef struct {
    i32 first, n;              // simple selectors [first, first+n) in gal_sels.s
    u32 spec;                  // specificity a<<20 | b<<10 | c (each saturating at 1023)
    u8  pseudo;                // GAL_PSEUDO_ of a trailing pseudo-element
    u8  relative;              // :has() argument: starts with an implied anchor
    u8  pad[2];
    u32 bloom[4];              // hashes of names ancestors must have (0 unused)
} gal_complex;

typedef struct { i32 first, n; } gal_sellist;   // complex selectors [first, first+n)

// Selectors of a style sheet (or of the context's UA sheet).
typedef struct {
    gal_simple  *s;   i32 ns, cs;
    gal_complex *c;   i32 nc, cc;
    gal_sellist *lists; i32 nl, cl;
    u8 **hasbits;     // per list: precomputed :has() results by element (or null)
} gal_sels;

// Per-element facts used by matching, computed once per document.
typedef struct {
    gal_atom  id;
    gal_atom const *cls; i32 ncls;
    i32 parent;          // parent element (index), -1 for none
    i32 idx, nsib;       // 1-based index among element siblings, and their count
    i32 tidx, ntsib;     // the same among siblings with the same name
    u64 bloom[4];        // ancestors' ids, classes and names
    i32 scope;           // the template node whose contents hold it (a
                         // shadow root, or inert), 0 for the document
} gal_einfo;

// ---- parsing ----

typedef struct {
    gal_t *t;
    gal_ctx *cx;
    gal_doc *d;          // null: compiling for the context (UA sheet)
    gal_ctoks const *ts;
    gal_sels *S;
    i32 depth;
    b32 bad;
    b32 forgiving;
    // the complex selector being built (nested lists finish first, so
    // their simple selectors never interleave with the outer one's)
    gal_simple *cs; i32 ncs, ccs;
} gal_spar;

// An atom for a name, without making one in a document (a selector
// naming something no element has can never match: 0). For the
// context's own sheets, names are made.
static gal_atom gal_selatom_(gal_spar *p, gal_str s)
{
    if (!p->d) return gal_atoms_find_(&p->cx->atoms, s, gal_hash_(s)) ?
        gal_atoms_find_(&p->cx->atoms, s, gal_hash_(s)) :
        gal_atoms_add_(p->t, &p->cx->atoms, s, gal_hash_(s));
    return gal_atom_find2_(p->cx, p->d->x, s);
}

static gal_atom gal_selatomlower_(gal_spar *p, gal_str s)
{
    char tmp[128];
    if (s.len > (iz)sizeof(tmp)) {
        char *q = NEWRAW(p->t, s.len, char);
        for (iz i = 0; i < s.len; i++) q[i] = (char)gal_lower_((u8)s.data[i]);
        gal_str l = {q, s.len};
        return gal_selatom_(p, l);
    }
    for (iz i = 0; i < s.len; i++) tmp[i] = (char)gal_lower_((u8)s.data[i]);
    gal_str l = {tmp, s.len};
    if (!p->d) {
        // the context keeps the name: copy it
        return gal_selatom_(p, gal_strdup_(p->t, l));
    }
    return gal_selatom_(p, l);
}

static gal_simple *gal_spush_(gal_spar *p, i32 kind)
{
    if (p->S->ns + p->ncs >= (1 << 24)) { p->bad = 1; gal_oom_(p->t); }
    gal_simple *s = PUSH(p->t, p->cs, p->ncs, p->ccs);
    s->kind = (u8)kind;
    s->sub = -1;
    return s;
}

static i32 gal_sellist_(gal_spar *p, i32 beg, i32 end, b32 relative, b32 forgiving);

// HTML attributes whose values match case-insensitively in selectors.
static b32 gal_attr_icase_(gal_str name)
{
    static char const *const names[] = {
        "accept", "accept-charset", "align", "alink", "axis", "bgcolor", "charset", "checked",
        "clear", "codetype", "color", "compact", "declare", "defer", "dir", "direction",
        "disabled", "enctype", "face", "frame", "hreflang", "http-equiv", "lang", "language",
        "link", "media", "method", "multiple", "nohref", "noresize", "noshade", "nowrap",
        "readonly", "rel", "rev", "rules", "scope", "scrolling", "selected", "shape",
        "target", "text", "type", "valign", "valuetype", "vlink",
    };
    for (i32 i = 0; i < countof(names); i++) {
        iz n = 0;
        while (names[i][n]) n++;
        gal_str z = {names[i], n};
        if (gal_streq_(name, z)) return 1;
    }
    return 0;
}

// Pseudo-classes Chromium accepts that never match here (no scripts, no
// media playing, no fullscreen, no view transitions).
static b32 gal_pcnever_(gal_str name, b32 fn)
{
    static char const *const plain[] = {
        "-webkit-full-screen-ancestor", "-webkit-full-screen-document", "-webkit-full-screen-controls-hidden",
        "-webkit-drag", "picture-in-picture", "xr-overlay", "muted", "volume-locked", "seeking", "stalled",
        "buffering", "has-slotted", "active-view-transition",
    };
    static char const *const func[] = { "state", "active-view-transition-type" };
    char const *const *names = fn ? func : plain;
    i32 count = fn ? countof(func) : countof(plain);
    for (i32 i = 0; i < count; i++) {
        iz n = 0;
        while (names[i][n]) n++;
        if (gal_strieq_(name, (gal_str){names[i], n})) return 1;
    }
    return 0;
}

// A compound selector at p's position [*pi, end). Simple selectors are
// pushed in order; returns 0 if there were none. Its specificity adds to
// *spec. A pseudo-element sets *pseudo.
static b32 gal_scompound_(gal_spar *p, i32 *pi, i32 end, u32 *spec, u8 *pseudo)
{
    gal_ctoks const *ts = p->ts;
    i32 i = *pi, count = 0;
    b32 sbar = 0;   // after ::-webkit-scrollbar* or ::selection: their states may follow
    gal_ctok const *T = ts->t;
    // type or universal, with an optional namespace prefix
    {
        i32 j = i;
        i32 ns = -1;   // -1: none given (any); 0: any (*|); 1+: GAL_NS_+1; -2: no namespace (|E)
        if (j < end && T[j].type == GAL_T_COLUMN) { p->bad = 1; return 0; }
        if (j + 1 < end && T[j+1].type == GAL_T_DELIM && T[j+1].s.data[0] == '|' &&
            (T[j].type == GAL_T_IDENT || gal_vdelim_(&T[j], '*')) &&
            j + 2 < end && (T[j+2].type == GAL_T_IDENT || gal_vdelim_(&T[j+2], '*'))) {
            if (gal_vdelim_(&T[j], '*')) ns = 0;
            else if (gal_strieq_(T[j].s, S("svg"))) ns = 1 + GAL_NS_SVG;
            else if (gal_strieq_(T[j].s, S("html"))) ns = 1 + GAL_NS_HTML;
            else if (gal_strieq_(T[j].s, S("math"))) ns = 1 + GAL_NS_MATHML;
            else { p->bad = 1; return 0; }   // undeclared prefix
            j += 2;
        } else if (gal_vdelim_(&T[j], '|') && j + 1 < end && (T[j+1].type == GAL_T_IDENT || gal_vdelim_(&T[j+1], '*'))) {
            ns = -2;
            j += 1;
        }
        if (j < end && T[j].type == GAL_T_IDENT) {
            gal_simple *s = gal_spush_(p, GAL_SS_TYPE);
            s->name = gal_selatom_(p, T[j].s);
            s->lname = gal_selatomlower_(p, T[j].s);
            s->ns = (u8)(ns > 0 ? ns : ns == -2 ? 255 : 0);
            if (!s->name && !s->lname) s->kind = GAL_SS_NEVER;
            *spec += 1;
            i = j + 1;
            count++;
        } else if (j < end && gal_vdelim_(&T[j], '*')) {
            if (ns > 0 || ns == -2) {
                gal_simple *s = gal_spush_(p, GAL_SS_UNIVERSAL);
                s->ns = (u8)(ns > 0 ? ns : 255);
                count++;
            } else count++;   // * alone adds nothing to match
            i = j + 1;
        } else if (ns != -1) { p->bad = 1; return 0; }
    }
    for (;;) {
        if (i >= end) break;
        gal_ctok const *k = &T[i];
        if (k->type == GAL_T_HASH) {
            if (!(k->flags & GAL_TF_ID)) { p->bad = 1; return 0; }
            gal_simple *s = gal_spush_(p, GAL_SS_ID);
            s->name = gal_selatom_(p, k->s);
            if (!s->name) s->kind = GAL_SS_NEVER;
            *spec += 1u << 20;
            i++;
        } else if (gal_vdelim_(k, '.')) {
            if (i + 1 >= end || T[i+1].type != GAL_T_IDENT) { p->bad = 1; return 0; }
            gal_simple *s = gal_spush_(p, GAL_SS_CLASS);
            s->name = gal_selatom_(p, T[i+1].s);
            if (!s->name) s->kind = GAL_SS_NEVER;
            *spec += 1u << 10;
            i += 2;
        } else if (k->type == GAL_T_LBRACKET) {
            i32 close = k->match;
            if (close > end || T[close].type != GAL_T_RBRACKET) { p->bad = 1; return 0; }
            gal_vp v;
            gal_zero_(&v, (iz)sizeof(v));
            v.t = p->t; v.ts = ts; v.i = i + 1; v.end = close;
            gal_ctok const *n = gal_vpeek_(&v);
            u8 flags = 0;
            // [ns|attr]
            if (n && (gal_vdelim_(n, '*') || n->type == GAL_T_IDENT) && v.i + 2 < close &&
                gal_vdelim_(&T[v.i+1], '|') && T[v.i+2].type == GAL_T_IDENT) {
                if (gal_vdelim_(n, '*')) flags |= GAL_SF_ANYNS;
                v.i += 2;
                n = &T[v.i];
            } else if (n && gal_vdelim_(n, '|') && v.i + 1 < close && T[v.i+1].type == GAL_T_IDENT) {
                flags |= GAL_SF_NONS;
                v.i += 1;
                n = &T[v.i];
            }
            if (!n || n->type != GAL_T_IDENT) { p->bad = 1; return 0; }
            gal_simple *s = gal_spush_(p, GAL_SS_ATTR);
            s->name = gal_selatom_(p, n->s);
            s->lname = gal_selatomlower_(p, n->s);
            b32 icasedefault = gal_attr_icase_(n->s);
            v.i++;
            n = gal_vpeek_(&v);
            s->op = GAL_SA_EXISTS;
            if (n) {
                i32 op = -1;
                if (gal_vdelim_(n, '=')) op = GAL_SA_EQ;
                else if (n->type == GAL_T_INCLUDES) op = GAL_SA_INCLUDES;
                else if (n->type == GAL_T_DASHMATCH) op = GAL_SA_DASH;
                else if (n->type == GAL_T_PREFIX) op = GAL_SA_PREFIX;
                else if (n->type == GAL_T_SUFFIX) op = GAL_SA_SUFFIX;
                else if (n->type == GAL_T_SUBSTRING) op = GAL_SA_SUBSTR;
                if (op < 0) { p->bad = 1; return 0; }
                v.i++;
                n = gal_vpeek_(&v);
                if (!n || (n->type != GAL_T_IDENT && n->type != GAL_T_STRING)) { p->bad = 1; return 0; }
                s->op = (u8)op;
                s->value = n->s;
                v.i++;
                n = gal_vpeek_(&v);
                if (gal_vident_(n, "i")) { flags |= GAL_SF_ICASE; v.i++; }
                else if (gal_vident_(n, "s")) { flags |= GAL_SF_SCASE; v.i++; }
                else if (icasedefault) flags |= GAL_SF_ICASE;
                if (!gal_vdone_(&v)) { p->bad = 1; return 0; }
            }
            s->flags = flags;
            if (!s->name && !s->lname) s->kind = GAL_SS_NEVER;
            *spec += 1u << 10;
            i = close + 1;
        } else if (k->type == GAL_T_COLON) {
            b32 elem = i + 1 < end && T[i+1].type == GAL_T_COLON;
            i32 j = i + (elem ? 2 : 1);
            if (j >= end) { p->bad = 1; return 0; }
            gal_ctok const *n = &T[j];
            gal_str name = n->s;
            if (n->type != GAL_T_IDENT && n->type != GAL_T_FUNCTION) { p->bad = 1; return 0; }
            // pseudo-elements, and the legacy single-colon four
            i32 pe = -1;
            if (n->type == GAL_T_IDENT) {
                if (gal_strieq_(name, S("before"))) pe = GAL_PSEUDO_BEFORE;
                else if (gal_strieq_(name, S("after"))) pe = GAL_PSEUDO_AFTER;
                else if (gal_strieq_(name, S("first-line")) || gal_strieq_(name, S("first-letter"))) pe = GAL_PSEUDO_COUNT;
                else if (elem && gal_strieq_(name, S("marker"))) pe = GAL_PSEUDO_MARKER;
                else if (elem && gal_strieq_(name, S("placeholder"))) pe = GAL_PSEUDO_PLACEHOLDER;
                else if (elem && (gal_strieq_(name, S("selection")) || gal_strieq_(name, S("backdrop")) ||
                                  gal_strieq_(name, S("file-selector-button")) || gal_strieq_(name, S("cue")) ||
                                  gal_strieq_(name, S("target-text")) || gal_strieq_(name, S("spelling-error")) ||
                                  gal_strieq_(name, S("grammar-error")) || gal_strieq_(name, S("search-text")) ||
                                  gal_strieq_(name, S("details-content")) || gal_strieq_(name, S("scroll-marker")) ||
                                  gal_strieq_(name, S("scroll-marker-group")) || gal_strieq_(name, S("column")) ||
                                  gal_strieq_(name, S("checkmark")) || gal_strieq_(name, S("picker-icon")) ||
                                  (name.len > 1 && name.data[0] == '-'))) {
                    pe = GAL_PSEUDO_COUNT;
                    sbar = gal_strieq_(name, S("selection")) ||
                           (name.len >= 17 && gal_strieq_((gal_str){name.data, 17}, S("-webkit-scrollbar")));
                }
                if (elem && pe < 0) { p->bad = 1; return 0; }
            } else if (elem && gal_strieq_(name, S("slotted"))) {
                // ::slotted(compound): matches light children assigned to a
                // slot; the rest of its compound and what is left of it
                // match the slot (see gal_matchfrom_)
                if (*pseudo) { p->bad = 1; return 0; }
                i32 close = n->match > end ? end : n->match;
                if (++p->depth > GAL_MAX_SELECTOR_DEPTH) { p->bad = 1; return 0; }
                i32 l = gal_sellist_(p, j + 1, close, 0, 0);
                p->depth--;
                if (l < 0 || p->S->lists[l].n != 1) { p->bad = 1; return 0; }
                gal_simple *s = gal_spush_(p, GAL_SS_PSEUDO);
                s->op = GAL_PC_SLOTTED;
                s->sub = l;
                *spec += 1 + p->S->c[p->S->lists[l].first].spec;
                i = close + 1;
                count++;
                continue;
            } else if (elem && gal_strieq_(name, S("part"))) {
                // ::part(a b): an element in a shadow tree below the
                // compound's host whose part names (through exportparts)
                // include them all; one entry per name (see gal_partmatch_)
                if (*pseudo) { p->bad = 1; return 0; }
                i32 close = n->match > end ? end : n->match;
                i32 nn = 0;
                for (i32 q = j + 1; q < close; q++) {
                    if (T[q].type == GAL_T_WS) continue;
                    if (T[q].type != GAL_T_IDENT) { p->bad = 1; return 0; }
                    gal_simple *s = gal_spush_(p, GAL_SS_PSEUDO);
                    s->op = GAL_PC_PART;
                    s->value = T[q].s;
                    nn++;
                }
                if (!nn) { p->bad = 1; return 0; }
                *spec += 1;
                i = close + 1;
                count++;
                continue;
            } else if (elem) {
                pe = GAL_PSEUDO_COUNT;   // ::highlight(): never matches
            }
            if (pe >= 0) {
                if (*pseudo) { p->bad = 1; return 0; }
                // GAL_PSEUDO_COUNT marks pseudo-elements galley does not
                // generate: the rule is kept (valid) but never applies.
                *pseudo = (u8)pe;
                *spec += 1;
                i = n->type == GAL_T_FUNCTION ? n->match + 1 : j + 1;
                count++;
                continue;
            }
            if (*pseudo) {
                // only user-action pseudo-classes may follow a pseudo-element,
                // and Chromium's scrollbar states (:vertical, :window-inactive...)
                // after its scrollbar parts and ::selection
                static char const *const sbstates[] = {
                    "horizontal", "vertical", "decrement", "increment", "start", "end", "double-button",
                    "single-button", "no-button", "corner-present", "window-inactive", "enabled", "disabled",
                };
                b32 ok = gal_strieq_(name, S("hover")) || gal_strieq_(name, S("focus")) || gal_strieq_(name, S("active"));
                for (i32 q = 0; sbar && !ok && n->type == GAL_T_IDENT && q < countof(sbstates); q++) {
                    iz l = 0;
                    while (sbstates[q][l]) l++;
                    ok = gal_strieq_(name, (gal_str){sbstates[q], l});
                }
                if (!ok) {
                    p->bad = 1;
                    return 0;
                }
                gal_spush_(p, GAL_SS_NEVER);
                i = j + 1;
                continue;
            }
            i32 pc = -1;
            for (i32 q = 0; q < countof(gal_pcnames_); q++) {
                if (gal_strieq_(name, gal_pcnames_[q])) { pc = q; break; }
            }
            // :-internal-quirks (the document is in quirks mode) is for the
            // user-agent sheet only
            if (pc == GAL_PC_INTERNAL_QUIRKS && p->d) pc = -1;
            if (pc < 0 && (gal_strieq_(name, S("matches")) || gal_strieq_(name, S("-webkit-any")))) pc = GAL_PC_IS;
            // Chromium's prefixed aliases
            if (pc < 0 && n->type == GAL_T_IDENT) {
                if (gal_strieq_(name, S("-webkit-any-link"))) pc = GAL_PC_ANY_LINK;
                else if (gal_strieq_(name, S("-webkit-autofill"))) pc = GAL_PC_AUTOFILL;
                else if (gal_strieq_(name, S("-webkit-full-screen"))) pc = GAL_PC_FULLSCREEN;
            }
            if (pc < 0 && gal_pcnever_(name, n->type == GAL_T_FUNCTION)) {
                // states Chromium knows that a page without scripts or media
                // is never in: valid, so they do not void a selector list
                gal_spush_(p, GAL_SS_NEVER);
                *spec += 1u << 10;
                i = n->type == GAL_T_FUNCTION ? (n->match > end ? end : n->match) + 1 : j + 1;
                continue;
            }
            if (pc < 0) {
                // an extension's pseudo-class?
                i32 x = gal_ext_pcfind_(p->cx, name);
                if (x < 0) { p->bad = 1; return 0; }
                gal_simple *s = gal_spush_(p, GAL_SS_PSEUDO);
                s->op = GAL_PC_CUSTOM;
                s->a = x;
                if (n->type == GAL_T_FUNCTION) {
                    // the argument, as source text
                    i32 close = n->match > end ? end : n->match;
                    i32 a0 = T[j].pos + T[j].len, a1 = T[close].pos;
                    s->value.data = ts->src.data + a0;
                    s->value.len = a1 > a0 ? a1 - a0 : 0;
                    i = close + 1;
                } else i = j + 1;
                *spec += 1u << 10;
                continue;
            }
            b32 fn = n->type == GAL_T_FUNCTION;
            if (pc == GAL_PC_SLOTTED || pc == GAL_PC_PART) pc = -1;   // internal
            if (pc == GAL_PC_HOST || pc == GAL_PC_HOST_CONTEXT) {
                // shadow hosts, from their shadow tree's style sheets; the
                // argument is a compound selector
                if (pc == GAL_PC_HOST_CONTEXT && !fn) { p->bad = 1; return 0; }
                gal_simple *s = gal_spush_(p, GAL_SS_PSEUDO);
                s->op = (u8)pc;
                i32 sidx = (i32)(s - p->cs);
                *spec += 1u << 10;
                if (fn) {
                    i32 close = n->match > end ? end : n->match;
                    if (++p->depth > GAL_MAX_SELECTOR_DEPTH) { p->bad = 1; return 0; }
                    i32 l = gal_sellist_(p, j + 1, close, 0, 0);
                    p->depth--;
                    if (l < 0 || p->S->lists[l].n != 1) { p->bad = 1; return 0; }
                    p->cs[sidx].sub = l;
                    *spec += p->S->c[p->S->lists[l].first].spec;
                    i = close + 1;
                } else i = j + 1;
                continue;
            }
            b32 wantfn = pc == GAL_PC_NTH_CHILD || pc == GAL_PC_NTH_LAST_CHILD || pc == GAL_PC_NTH_OF_TYPE ||
                         pc == GAL_PC_NTH_LAST_OF_TYPE || pc == GAL_PC_NOT || pc == GAL_PC_IS ||
                         pc == GAL_PC_WHERE || pc == GAL_PC_HAS || pc == GAL_PC_LANG || pc == GAL_PC_DIR;
            if (fn != wantfn) { p->bad = 1; return 0; }
            gal_simple *s = gal_spush_(p, GAL_SS_PSEUDO);
            s->op = (u8)pc;
            i32 sidx = (i32)(s - p->cs);
            if (!fn) {
                *spec += 1u << 10;
                i = j + 1;
                continue;
            }
            i32 close = n->match, ab = j + 1;
            if (close > end) close = end;
            if (pc == GAL_PC_NOT || pc == GAL_PC_IS || pc == GAL_PC_WHERE || pc == GAL_PC_HAS) {
                if (++p->depth > GAL_MAX_SELECTOR_DEPTH) { p->bad = 1; return 0; }
                if (pc == GAL_PC_HAS && p->cs[sidx].kind == GAL_SS_PSEUDO) {
                    // :has() cannot nest :has()
                }
                i32 l = gal_sellist_(p, ab, close, pc == GAL_PC_HAS, pc == GAL_PC_IS || pc == GAL_PC_WHERE);
                p->depth--;
                if (l < 0) { p->bad = 1; return 0; }
                p->cs[sidx].sub = l;
                if (pc != GAL_PC_WHERE) {
                    u32 mx = 0;
                    gal_sellist L = p->S->lists[l];
                    for (i32 q = 0; q < L.n; q++) if (p->S->c[L.first + q].spec > mx) mx = p->S->c[L.first + q].spec;
                    *spec += mx;
                }
            } else if (pc == GAL_PC_LANG || pc == GAL_PC_DIR) {
                gal_vp v;
                gal_zero_(&v, (iz)sizeof(v));
                v.t = p->t; v.ts = ts; v.i = ab; v.end = close;
                gal_ctok const *a = gal_vpeek_(&v);
                if (!a || (a->type != GAL_T_IDENT && a->type != GAL_T_STRING)) { p->bad = 1; return 0; }
                p->cs[sidx].value = a->s;
                v.i++;
                if (pc == GAL_PC_DIR) {
                    if (gal_strieq_(a->s, S("ltr"))) p->cs[sidx].a = 0;
                    else if (gal_strieq_(a->s, S("rtl"))) p->cs[sidx].a = 1;
                    else { p->bad = 1; return 0; }
                }
                if (!gal_vdone_(&v)) { p->bad = 1; return 0; }
                *spec += 1u << 10;
            } else {
                // An+B [of S]
                i32 of = close;
                if (pc == GAL_PC_NTH_CHILD || pc == GAL_PC_NTH_LAST_CHILD) {
                    for (i32 q = ab; q < close; q++) {
                        if (T[q].type == GAL_T_IDENT && gal_strieq_(T[q].s, S("of"))) { of = q; break; }
                    }
                }
                i32 a, b;
                if (!gal_css_anb(ts, ab, of, &a, &b)) { p->bad = 1; return 0; }
                p->cs[sidx].a = a;
                p->cs[sidx].b = b;
                *spec += 1u << 10;
                if (of < close) {
                    if (++p->depth > GAL_MAX_SELECTOR_DEPTH) { p->bad = 1; return 0; }
                    i32 l = gal_sellist_(p, of + 1, close, 0, 0);
                    p->depth--;
                    if (l < 0) { p->bad = 1; return 0; }
                    p->cs[sidx].sub = l;
                    u32 mx = 0;
                    gal_sellist L = p->S->lists[l];
                    for (i32 q = 0; q < L.n; q++) if (p->S->c[L.first + q].spec > mx) mx = p->S->c[L.first + q].spec;
                    *spec += mx;
                }
            }
            i = close + 1;
        } else {
            break;
        }
        count++;
    }
    // anything consumed (some branches above continue past count++)
    count += i > *pi;
    *pi = i;
    return count > 0;
}

static u32 gal_bloomhash_(gal_atom a, u32 salt) { return ((u32)a * 2654435761u) ^ salt; }

static b32 gal_scomplex2_(gal_spar *p, i32 i, i32 end, b32 relative, gal_complex *out);

// A complex selector from tokens [beg, end). Compounds are parsed left to
// right, then the array is reversed by compound into matching order.
static b32 gal_scomplex_(gal_spar *p, i32 beg, i32 end, b32 relative, gal_complex *out)
{
    gal_ctok const *T = p->ts->t;
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    while (end > i && T[end-1].type == GAL_T_WS) end--;
    if (i >= end) return 0;
    gal_simple *savecs = p->cs;
    i32 savencs = p->ncs, saveccs = p->ccs;
    p->cs = 0; p->ncs = 0; p->ccs = 0;
    b32 ok = gal_scomplex2_(p, i, end, relative, out);
    p->cs = savecs; p->ncs = savencs; p->ccs = saveccs;
    return ok;
}

static b32 gal_scomplex2_(gal_spar *p, i32 i, i32 end, b32 relative, gal_complex *out)
{
    gal_ctok const *T = p->ts->t;
    u32 spec = 0;
    u8 pseudo = 0;
    // compound boundaries: start index of each compound and the
    // combinator after it
    i32 starts[GAL_MAX_SELECTOR + 1], combs[GAL_MAX_SELECTOR + 1], nb = 0;
    i32 lead = -1;   // relative selectors: leading combinator
    if (relative) {
        gal_ctok const *k = &T[i];
        if (gal_vdelim_(k, '>')) lead = GAL_SC_CHILD;
        else if (gal_vdelim_(k, '+')) lead = GAL_SC_NEXT;
        else if (gal_vdelim_(k, '~')) lead = GAL_SC_SUBSEQ;
        if (lead >= 0) { i++; while (i < end && T[i].type == GAL_T_WS) i++; }
        else lead = GAL_SC_DESC;
    }
    for (;;) {
        if (nb >= GAL_MAX_SELECTOR) return 0;
        starts[nb] = p->ncs;
        if (pseudo) return 0;   // nothing may follow a pseudo-element's compound
        if (!gal_scompound_(p, &i, end, &spec, &pseudo) || p->bad) return 0;
        // combinator
        b32 ws = 0;
        while (i < end && T[i].type == GAL_T_WS) { i++; ws = 1; }
        if (i >= end) { combs[nb++] = -1; break; }
        i32 c = -1;
        if (gal_vdelim_(&T[i], '>')) c = GAL_SC_CHILD;
        else if (gal_vdelim_(&T[i], '+')) c = GAL_SC_NEXT;
        else if (gal_vdelim_(&T[i], '~')) c = GAL_SC_SUBSEQ;
        if (c >= 0) { i++; while (i < end && T[i].type == GAL_T_WS) i++; }
        else if (ws) c = GAL_SC_DESC;
        else return 0;
        combs[nb++] = c;
    }
    // Reorder: compounds right to left, each followed by the combinator
    // that joins it to the one on its left.
    i32 total = p->ncs;
    gal_simple *tmp = NEWRAW(p->t, total + nb + 1, gal_simple);
    i32 n = 0;
    for (i32 k = nb - 1; k >= 0; k--) {
        i32 s0 = starts[k], s1 = k + 1 < nb ? starts[k + 1] : p->ncs;
        for (i32 q = s0; q < s1; q++) tmp[n++] = p->cs[q];
        if (k > 0) {
            gal_simple c;
            gal_zero_(&c, (iz)sizeof(c));
            c.kind = GAL_SS_COMB;
            c.op = (u8)combs[k - 1];
            c.sub = -1;
            tmp[n++] = c;
        }
    }
    if (relative) {
        // the anchor: a combinator to an implicit compound that is the
        // :has() subject itself (matched by position, see gal_hasmatch_)
        gal_simple c;
        gal_zero_(&c, (iz)sizeof(c));
        c.kind = GAL_SS_COMB;
        c.op = (u8)lead;
        c.sub = -1;
        tmp[n++] = c;
    }
    i32 first = p->S->ns;
    GROW(p->t, p->S->s, p->S->cs, first + n);
    for (i32 q = 0; q < n; q++) p->S->s[first + q] = tmp[q];
    p->S->ns = first + n;
    out->first = first;
    out->n = n;
    out->spec = spec;
    out->pseudo = pseudo;
    out->relative = (u8)relative;
    // ancestor bloom hashes: ids, classes and names in compounds left of
    // descendant or child combinators (not past sibling combinators)
    i32 nh = 0;
    b32 anc = 0;
    gal_zero_(out->bloom, (iz)sizeof(out->bloom));
    if (!relative) {
        for (i32 q = 0; q < n && nh < 4; q++) {
            gal_simple *s = &p->S->s[first + q];
            if (s->kind == GAL_SS_COMB) {
                if (s->op == GAL_SC_DESC || s->op == GAL_SC_CHILD) anc = 1;
                else break;
                continue;
            }
            if (!anc) continue;
            if (s->kind == GAL_SS_ID && s->name) out->bloom[nh++] = gal_bloomhash_(s->name, 0x1d);
            else if (s->kind == GAL_SS_CLASS && s->name) out->bloom[nh++] = gal_bloomhash_(s->name, 0xc1);
            else if (s->kind == GAL_SS_TYPE && s->lname && s->ns == 0 && s->name == s->lname) out->bloom[nh++] = gal_bloomhash_(s->lname, 0x7a);
        }
    }
    return 1;
}

// A selector list from [beg, end); its index in S->lists, or -1 if
// invalid. Forgiving lists (:is, :where) drop invalid entries.
static i32 gal_sellist_(gal_spar *p, i32 beg, i32 end, b32 relative, b32 forgiving)
{
    gal_ctok const *T = p->ts->t;
    // complex selectors are added at the end of S->c, after any nested
    // ones made while parsing them: collect first, append after
    gal_complex buf[16], *cs = buf;
    i32 n = 0, cap = 16;
    i32 i = beg;
    for (;;) {
        i32 j = i;
        while (j < end && T[j].type != GAL_T_COMMA) j = gal_cnext_(p->ts, j, end);
        gal_complex c;
        gal_zero_(&c, (iz)sizeof(c));
        b32 bad0 = p->bad;
        p->bad = 0;
        i32 mark = p->S->ns;
        b32 ok = gal_scomplex_(p, i, j, relative, &c) && !p->bad;
        p->bad = bad0;
        if (ok) {
            if (n == cap) {
                gal_complex *nc = NEWRAW(p->t, cap * 2, gal_complex);
                gal_cpy_(nc, cs, (iz)n * (iz)sizeof(*cs));
                cs = nc;
                cap *= 2;
            }
            cs[n++] = c;
        } else {
            p->S->ns = mark;
            if (!forgiving) return -1;
        }
        if (j >= end) break;
        i = j + 1;
    }
    if (!n && !forgiving) return -1;
    i32 first = p->S->nc;
    for (i32 q = 0; q < n; q++) *PUSH(p->t, p->S->c, p->S->nc, p->S->cc) = cs[q];
    gal_sellist *L = PUSH(p->t, p->S->lists, p->S->nl, p->S->cl);
    L->first = first;
    L->n = n;
    return (i32)(L - p->S->lists);
}

// ---- matching ----

// :nth-child(An+B of S) counts per sibling list, computed once per
// (parent, list) and kept by the worker (a pure function of the tree, so
// every worker gets the same answers).
typedef struct { i32 parent, list; void const *S; i32 *fwd; i32 total; } gal_nthent;
typedef struct { gal_t *t; gal_nthent *v; i32 n, cap; } gal_nthcache;

typedef struct {
    gal_doc *d;
    gal_sels const *S;
    gal_einfo const *E;
    i32 scope;            // :scope element, -1 for the root
    // Matching a shadow tree's rules: its host element (featureless, the
    // ancestor of the tree's top elements) and shadow root node; -1, 0
    // for document rules. slotof: per node, its assigned slot node (0).
    i32 host, hscope;
    i32 const *slotof;
    i32 hasdepth;
    gal_nthcache *nth;    // may be null
} gal_mctx;

enum { GAL_M_YES, GAL_M_LOCAL, GAL_M_ALLSIB, GAL_M_ALL };

static b32 gal_listmatch_(gal_mctx *m, i32 list, i32 e);
static b32 gal_hasmatch_(gal_mctx *m, i32 list, i32 e);

static gal_node const *gal_enode_(gal_doc *d, i32 e) { return &d->nodes[d->elems[e]]; }

// Attribute value test.
static b32 gal_attrtest_(gal_simple const *s, gal_str v)
{
    gal_str w = s->value;
    b32 ic = (s->flags & GAL_SF_ICASE) != 0;
#define EQ_(a, b) (ic ? gal_lower_((u8)(a)) == gal_lower_((u8)(b)) : (a) == (b))
    switch (s->op) {
    case GAL_SA_EXISTS: return 1;
    case GAL_SA_EQ:
        if (v.len != w.len) return 0;
        for (iz i = 0; i < v.len; i++) if (!EQ_(v.data[i], w.data[i])) return 0;
        return 1;
    case GAL_SA_INCLUDES: {
        if (!w.len) return 0;
        for (iz i = 0; i < w.len; i++) if (gal_isspace_((u8)w.data[i])) return 0;
        iz i = 0;
        while (i < v.len) {
            while (i < v.len && gal_isspace_((u8)v.data[i])) i++;
            iz j = i;
            while (j < v.len && !gal_isspace_((u8)v.data[j])) j++;
            if (j - i == w.len) {
                b32 ok = 1;
                for (iz q = 0; q < w.len && ok; q++) ok = EQ_(v.data[i + q], w.data[q]);
                if (ok) return 1;
            }
            i = j;
        }
        return 0;
    }
    case GAL_SA_DASH:
        if (v.len < w.len) return 0;
        for (iz i = 0; i < w.len; i++) if (!EQ_(v.data[i], w.data[i])) return 0;
        return v.len == w.len || v.data[w.len] == '-';
    case GAL_SA_PREFIX:
        if (!w.len || v.len < w.len) return 0;
        for (iz i = 0; i < w.len; i++) if (!EQ_(v.data[i], w.data[i])) return 0;
        return 1;
    case GAL_SA_SUFFIX:
        if (!w.len || v.len < w.len) return 0;
        for (iz i = 0; i < w.len; i++) if (!EQ_(v.data[v.len - w.len + i], w.data[i])) return 0;
        return 1;
    case GAL_SA_SUBSTR:
        if (!w.len || v.len < w.len) return 0;
        for (iz i = 0; i + w.len <= v.len; i++) {
            b32 ok = 1;
            for (iz q = 0; q < w.len && ok; q++) ok = EQ_(v.data[i + q], w.data[q]);
            if (ok) return 1;
        }
        return 0;
    }
#undef EQ_
    return 0;
}

static b32 gal_nth_(i32 a, i32 b, i32 idx)
{
    if (!a) return idx == b;
    i64 n = (i64)idx - b;
    if (n % a) return 0;
    return n / a >= 0;
}

static b32 gal_hasattr_(gal_doc *d, gal_node const *n, gal_atom a)
{
    for (i32 i = 0; i < n->nattr; i++) {
        if (d->attrs[n->attr + i].name == a && d->attrs[n->attr + i].ns == GAL_NS_NONE) return 1;
    }
    return 0;
}

// The content language of an element: the nearest lang attribute.
static gal_str gal_langof_(gal_doc *d, gal_einfo const *E, i32 e)
{
    gal_str none = {"", 0};
    for (i32 q = e; q >= 0; q = E[q].parent) {
        gal_node const *n = gal_enode_(d, q);
        for (i32 i = 0; i < n->nattr; i++) {
            gal_attr const *a = &d->attrs[n->attr + i];
            if ((a->name == GAL_A_lang && a->ns == GAL_NS_NONE) || (a->name == GAL_A_lang && a->ns == GAL_NS_XML)) return a->value;
        }
    }
    return none;
}

static b32 gal_isformcontrol_(gal_atom name)
{
    return name == GAL_A_input || name == GAL_A_button || name == GAL_A_select ||
           name == GAL_A_textarea || name == GAL_A_optgroup || name == GAL_A_option ||
           name == GAL_A_fieldset;
}

static b32 gal_pcmatch_(gal_mctx *m, gal_simple const *s, i32 e)
{
    gal_doc *d = m->d;
    gal_einfo const *E = m->E;
    gal_node const *n = gal_enode_(d, e);
    b32 html = n->ns == GAL_NS_HTML;
    switch (s->op) {
    case GAL_PC_INTERNAL_QUIRKS: return d->mode == GAL_QUIRKS;
    case GAL_PC_ROOT: return E[e].parent < 0 && d->nodes[d->elems[e]].parent == 0;
    case GAL_PC_SCOPE: return m->scope < 0 ? (E[e].parent < 0 && d->nodes[d->elems[e]].parent == 0) : e == m->scope;
    case GAL_PC_EMPTY: {
        for (i32 c = n->first; c; c = d->nodes[c].next) {
            i32 ty = d->nodes[c].type;
            if (ty == GAL_ELEMENT) return 0;
            if (ty == GAL_TEXT && d->nodes[c].text.len) return 0;
        }
        return 1;
    }
    case GAL_PC_FIRST_CHILD: return E[e].idx == 1;
    case GAL_PC_LAST_CHILD: return E[e].idx == E[e].nsib;
    case GAL_PC_ONLY_CHILD: return E[e].nsib == 1;
    case GAL_PC_FIRST_OF_TYPE: return E[e].tidx == 1;
    case GAL_PC_LAST_OF_TYPE: return E[e].tidx == E[e].ntsib;
    case GAL_PC_ONLY_OF_TYPE: return E[e].ntsib == 1;
    case GAL_PC_NTH_CHILD: case GAL_PC_NTH_LAST_CHILD: {
        b32 last = s->op == GAL_PC_NTH_LAST_CHILD;
        if (s->sub < 0) return gal_nth_(s->a, s->b, last ? E[e].nsib - E[e].idx + 1 : E[e].idx);
        if (!gal_listmatch_(m, s->sub, e)) return 0;
        if (m->nth) {
            // count matching siblings once per sibling list
            gal_nthcache *C = m->nth;
            i32 pnode = d->nodes[d->elems[e]].parent;
            gal_nthent *f = 0;
            for (i32 q = C->n - 1; q >= 0 && q >= C->n - 64 && !f; q--) {
                if (C->v[q].parent == pnode && C->v[q].list == s->sub && C->v[q].S == m->S) f = &C->v[q];
            }
            if (!f) {
                f = PUSH(C->t, C->v, C->n, C->cap);
                f->parent = pnode;
                f->list = s->sub;
                f->S = m->S;
                f->fwd = NEW(C->t, E[e].nsib + 1, i32);
                i32 k = 0, cnt = 0;
                for (i32 c = d->nodes[pnode].first; c; c = d->nodes[c].next) {
                    if (d->nodes[c].type != GAL_ELEMENT) continue;
                    if (gal_listmatch_(m, s->sub, d->nodes[c].elem)) cnt++;
                    if (k <= E[e].nsib) f->fwd[k] = cnt;
                    k++;
                }
                f->total = cnt;
            }
            i32 at = f->fwd[E[e].idx - 1];
            return gal_nth_(s->a, s->b, last ? f->total - at + 1 : at);
        }
        // count matching siblings before (or after) e
        i32 idx = 1;
        i32 node = d->elems[e];
        for (i32 c = last ? d->nodes[node].next : d->nodes[node].prev; c;
             c = last ? d->nodes[c].next : d->nodes[c].prev) {
            if (d->nodes[c].type == GAL_ELEMENT && gal_listmatch_(m, s->sub, d->nodes[c].elem)) idx++;
        }
        return gal_nth_(s->a, s->b, idx);
    }
    case GAL_PC_NTH_OF_TYPE: return gal_nth_(s->a, s->b, E[e].tidx);
    case GAL_PC_NTH_LAST_OF_TYPE: return gal_nth_(s->a, s->b, E[e].ntsib - E[e].tidx + 1);
    case GAL_PC_NOT: return !gal_listmatch_(m, s->sub, e);
    case GAL_PC_IS: case GAL_PC_WHERE: return gal_listmatch_(m, s->sub, e);
    case GAL_PC_HAS: return gal_hasmatch_(m, s->sub, e);
    case GAL_PC_ANY_LINK: case GAL_PC_LINK:
        return html && (n->name == GAL_A_a || n->name == GAL_A_area) && gal_hasattr_(d, n, GAL_A_href);
    case GAL_PC_CHECKED:
        if (!html) return 0;
        if (n->name == GAL_A_input) {
            gal_str ty = gal_attr_get(d, d->elems[e], GAL_A_type);
            return (gal_strieq_(ty, S("checkbox")) || gal_strieq_(ty, S("radio"))) && gal_hasattr_(d, n, GAL_A_checked);
        }
        return n->name == GAL_A_option && gal_hasattr_(d, n, GAL_A_selected);
    case GAL_PC_DISABLED: case GAL_PC_ENABLED: {
        if (!html || !gal_isformcontrol_(n->name)) return 0;
        b32 dis = gal_hasattr_(d, n, GAL_A_disabled);
        if (!dis) {
            // inside a disabled fieldset (not in its first legend)
            for (i32 q = E[e].parent; q >= 0 && !dis; q = E[q].parent) {
                gal_node const *f = gal_enode_(d, q);
                if (f->name == GAL_A_fieldset && f->ns == GAL_NS_HTML && gal_hasattr_(d, f, GAL_A_disabled)) dis = 1;
            }
        }
        return s->op == GAL_PC_DISABLED ? dis : !dis;
    }
    case GAL_PC_REQUIRED: case GAL_PC_OPTIONAL: {
        if (!html || !(n->name == GAL_A_input || n->name == GAL_A_select || n->name == GAL_A_textarea)) return 0;
        b32 req = gal_hasattr_(d, n, GAL_A_required);
        return s->op == GAL_PC_REQUIRED ? req : !req;
    }
    case GAL_PC_READ_ONLY: case GAL_PC_READ_WRITE: {
        b32 rw = 0;
        if (html && (n->name == GAL_A_input || n->name == GAL_A_textarea))
            rw = !gal_hasattr_(d, n, GAL_A_readonly) && !gal_hasattr_(d, n, GAL_A_disabled);
        if (gal_hasattr_(d, n, GAL_A_contenteditable)) rw = 1;
        return s->op == GAL_PC_READ_WRITE ? rw : !rw;
    }
    case GAL_PC_PLACEHOLDER_SHOWN:
        return html && (n->name == GAL_A_input || n->name == GAL_A_textarea) &&
               gal_hasattr_(d, n, GAL_A_placeholder) && !gal_attr_get(d, d->elems[e], GAL_A_value).len;
    case GAL_PC_DEFAULT:
        return html && ((n->name == GAL_A_option && gal_hasattr_(d, n, GAL_A_selected)) ||
                        (n->name == GAL_A_input && gal_hasattr_(d, n, GAL_A_checked)));
    case GAL_PC_OPEN:
        return html && (n->name == GAL_A_details || n->name == GAL_A_dialog) && gal_hasattr_(d, n, GAL_A_open);
    case GAL_PC_DEFINED: return 1;
    case GAL_PC_HOST: case GAL_PC_HOST_CONTEXT: {
        if (m->host < 0 || e != m->host) return 0;
        if (s->sub < 0) return 1;
        // the argument matches the host (or, for :host-context(), it or
        // an ancestor) in the document's context
        gal_mctx o = *m;
        o.host = -1;
        o.hscope = 0;
        for (i32 a = e; a >= 0; a = s->op == GAL_PC_HOST_CONTEXT ? E[a].parent : -1)
            if (gal_listmatch_(&o, s->sub, a)) return 1;
        return 0;
    }
    case GAL_PC_SLOTTED: return 1;   // checked by gal_matchfrom_
    case GAL_PC_PART: return 1;      // checked by gal_matchfrom_
    case GAL_PC_LANG: {
        gal_str l = gal_langof_(d, E, e), w = s->value;
        if (w.len == 1 && w.data[0] == '*') return l.len > 0;
        if (l.len < w.len) return 0;
        for (iz i = 0; i < w.len; i++) if (gal_lower_((u8)l.data[i]) != gal_lower_((u8)w.data[i])) return 0;
        return l.len == w.len || l.data[w.len] == '-';
    }
    case GAL_PC_DIR: {
        // the dir attribute, inherited; ltr by default
        for (i32 q = e; q >= 0; q = E[q].parent) {
            gal_str v = gal_attr_get(d, d->elems[q], GAL_A_dir);
            if (gal_strieq_(v, S("rtl"))) return s->a == 1;
            if (gal_strieq_(v, S("ltr"))) return s->a == 0;
        }
        return s->a == 0;
    }
    case GAL_PC_CUSTOM: {
        gal_extpc const *x = &d->cx->x->pc[s->a];
        return x->fn(x->ctx, d, d->elems[e], s->value) != 0;
    }
    }
    // user-action and other dynamic states: false (no interaction here)
    return 0;
}

// Does the compound at S->s[k ..] match element e? *next is set to the
// index of the combinator entry after it (or the end).
static b32 gal_compoundmatch_(gal_mctx *m, gal_simple const *s, i32 n, i32 k, i32 e, i32 *next)
{
    gal_doc *d = m->d;
    gal_node const *nd = gal_enode_(d, e);
    gal_einfo const *ei = &m->E[e];
    if (m->host >= 0 && e == m->host) {
        // the host is featureless in its shadow tree's rules: only a
        // compound of :host() and :host-context() matches it
        b32 any = 0;
        for (i32 q = k; q < n && s[q].kind != GAL_SS_COMB; q++) {
            if (s[q].kind == GAL_SS_PSEUDO && (s[q].op == GAL_PC_HOST || s[q].op == GAL_PC_HOST_CONTEXT)) any = 1;
            else if (s[q].kind != GAL_SS_UNIVERSAL) return 0;
        }
        if (!any) return 0;
    }
    for (; k < n; k++) {
        gal_simple const *x = &s[k];
        switch (x->kind) {
        case GAL_SS_COMB: *next = k; return 1;
        case GAL_SS_NEVER: return 0;
        case GAL_SS_TYPE:
            if (nd->ns == GAL_NS_HTML ? nd->name != x->lname : nd->name != x->name) return 0;
            if (x->ns && x->ns != 255 && x->ns != nd->ns + 1) return 0;
            if (x->ns == 255) return 0;   // |E: elements with no namespace (none in HTML)
            break;
        case GAL_SS_UNIVERSAL:
            if (x->ns == 255) return 0;
            if (x->ns && x->ns != nd->ns + 1) return 0;
            break;
        case GAL_SS_ID:
            if (ei->id != x->name || !x->name) return 0;
            break;
        case GAL_SS_CLASS: {
            b32 f = 0;
            for (i32 q = 0; q < ei->ncls && !f; q++) f = ei->cls[q] == x->name;
            if (!f) return 0;
            break;
        }
        case GAL_SS_ATTR: {
            b32 f = 0;
            for (i32 q = 0; q < nd->nattr && !f; q++) {
                gal_attr const *a = &d->attrs[nd->attr + q];
                gal_atom want = nd->ns == GAL_NS_HTML ? x->lname : x->name;
                if (a->name != want) continue;
                if ((x->flags & GAL_SF_NONS) && a->ns != GAL_NS_NONE) continue;
                if (!(x->flags & GAL_SF_ANYNS) && a->ns != GAL_NS_NONE) continue;
                f = gal_attrtest_(x, a->value);
            }
            if (!f) return 0;
            break;
        }
        case GAL_SS_PSEUDO:
            if (!gal_pcmatch_(m, x, e)) return 0;
            break;
        case GAL_SS_PSEUDOELEM:
            break;
        }
    }
    *next = n;
    return 1;
}

static i32 gal_prevelem_(gal_doc *d, i32 e)
{
    for (i32 c = d->nodes[d->elems[e]].prev; c; c = d->nodes[c].prev) {
        // (a shadow root's template is not one of its host's children)
        if (d->nodes[c].type == GAL_ELEMENT && !(d->nodes[c].flags & GAL_N_SHADOWROOT)) return d->nodes[c].elem;
    }
    return -1;
}

// The parent element for matching: in a shadow tree's rules its top
// elements have the host above them, and nothing is above the host.
static i32 gal_mparent_(gal_mctx const *m, i32 e)
{
    if (m->host < 0) return m->E[e].parent;
    if (e == m->host) return -1;
    i32 p = m->E[e].parent;
    if (p < 0 && m->E[e].scope == m->hscope) return m->host;
    return p;
}

// Does the compound starting at k have ::slotted()? Its index, or -1.
static i32 gal_slottedat_(gal_simple const *s, i32 n, i32 k)
{
    for (; k < n && s[k].kind != GAL_SS_COMB; k++)
        if (s[k].kind == GAL_SS_PSEUDO && s[k].op == GAL_PC_SLOTTED) return k;
    return -1;
}

// Does the compound starting at k have ::part()? Its first entry, or -1.
static i32 gal_partat_(gal_simple const *s, i32 n, i32 k)
{
    for (; k < n && s[k].kind != GAL_SS_COMB; k++)
        if (s[k].kind == GAL_SS_PSEUDO && s[k].op == GAL_PC_PART) return k;
    return -1;
}

// The next whitespace-separated token of v from *i (len 0 at the end).
static gal_str gal_nexttok_(gal_str v, iz *i)
{
    while (*i < v.len && gal_isspace_((u8)v.data[*i])) (*i)++;
    iz b = *i;
    while (*i < v.len && !gal_isspace_((u8)v.data[*i])) (*i)++;
    return (gal_str){v.data + b, *i - b};
}

// ::part(): e's part names, forwarded through each enclosing host's
// exportparts ("inner" or "inner: outer", comma-separated), must
// include every name of the PART entries from pt, at the host in the
// rule's scope (m->hscope); *host gets that host.
static b32 gal_partmatch_(gal_mctx const *m, gal_simple const *s, i32 n, i32 pt, i32 e, i32 *host)
{
    gal_doc *d = m->d;
    enum { MAXP = 32 };
    gal_str nm[MAXP], nx[MAXP];
    i32 nn = 0;
    gal_str v = gal_attr_get(d, d->elems[e], GAL_A_part);
    for (iz i = 0; nn < MAXP;) {
        gal_str t = gal_nexttok_(v, &i);
        if (!t.len) break;
        nm[nn++] = t;
    }
    for (i32 sc = m->E[e].scope; nn && sc && (d->nodes[sc].flags & GAL_N_SHADOWROOT);) {
        i32 h = d->nodes[d->nodes[sc].parent].elem;
        if (h < 0) return 0;
        if (m->E[h].scope == m->hscope) {
            for (i32 k = pt; k < n && s[k].kind != GAL_SS_COMB; k++) {
                if (s[k].kind != GAL_SS_PSEUDO || s[k].op != GAL_PC_PART) continue;
                b32 f = 0;
                for (i32 q = 0; q < nn && !f; q++) f = gal_streq_(nm[q], s[k].value);
                if (!f) return 0;
            }
            *host = h;
            return 1;
        }
        // forward to the next host out: only the names it exports
        gal_str x = gal_attr_get(d, d->nodes[sc].parent, GAL_A_exportparts);
        i32 nnx = 0;
        for (iz i = 0; i < x.len && nnx < MAXP;) {
            iz b = i;
            while (i < x.len && x.data[i] != ',') i++;
            gal_str item = gal_trim_((gal_str){x.data + b, i - b});
            i++;
            gal_str in = item, out = item;
            for (iz c = 0; c < item.len; c++) {
                if (item.data[c] != ':') continue;
                in = gal_trim_((gal_str){item.data, c});
                out = gal_trim_((gal_str){item.data + c + 1, item.len - c - 1});
                break;
            }
            if (!in.len || !out.len) continue;
            for (i32 q = 0; q < nn; q++) {
                if (!gal_streq_(nm[q], in)) continue;
                nx[nnx++] = out;
                break;
            }
        }
        for (i32 q = 0; q < nnx; q++) nm[q] = nx[q];
        nn = nnx;
        sc = m->E[h].scope;
    }
    return 0;
}

// Match the selector entries [k, n) against e, right to left. Returns
// GAL_M_YES, or how widely it failed, so that the combinator loops above
// stop early (the result is the same, the cost linear).
static i32 gal_matchfrom_(gal_mctx *m, gal_simple const *s, i32 n, i32 k, i32 e)
{
    i32 nx;
    i32 pt = gal_partat_(s, n, k);
    if (pt >= 0) {
        // ::part(): the compound's other selectors match the host
        if (!gal_partmatch_(m, s, n, pt, e, &e)) return GAL_M_LOCAL;
    }
    i32 sl = m->host >= 0 ? gal_slottedat_(s, n, k) : -1;
    if (sl >= 0 || (m->host < 0 && gal_slottedat_(s, n, k) >= 0)) {
        // ::slotted(X): e is a light child of the host matching X, assigned
        // to a slot of this shadow tree; the compound's other selectors and
        // everything to their left match that slot
        if (sl < 0 || !m->slotof) return GAL_M_LOCAL;
        i32 slot = m->slotof[m->d->elems[e]];
        if (!slot || m->d->nodes[slot].elem < 0) return GAL_M_LOCAL;
        i32 se = m->d->nodes[slot].elem;
        if (m->E[se].scope != m->hscope) return GAL_M_LOCAL;
        gal_mctx o = *m;
        o.host = -1;
        o.hscope = 0;
        if (!gal_listmatch_(&o, s[sl].sub, e)) return GAL_M_LOCAL;
        e = se;
    }
    if (!gal_compoundmatch_(m, s, n, k, e, &nx)) return GAL_M_LOCAL;
    if (nx >= n) return GAL_M_YES;
    i32 comb = s[nx].op;
    k = nx + 1;
    if (k >= n) return GAL_M_YES;   // relative selector anchor handled by caller
    switch (comb) {
    case GAL_SC_DESC:
        for (i32 a = gal_mparent_(m, e); a >= 0; a = gal_mparent_(m, a)) {
            i32 r = gal_matchfrom_(m, s, n, k, a);
            if (r == GAL_M_YES || r == GAL_M_ALL) return r;
        }
        return GAL_M_ALL;
    case GAL_SC_CHILD: {
        i32 a = gal_mparent_(m, e);
        if (a < 0) return GAL_M_ALL;
        i32 r = gal_matchfrom_(m, s, n, k, a);
        return r == GAL_M_ALLSIB ? GAL_M_LOCAL : r;
    }
    case GAL_SC_NEXT: {
        if (m->host >= 0 && e == m->host) return GAL_M_ALLSIB;
        i32 a = gal_prevelem_(m->d, e);
        if (a < 0) return GAL_M_ALLSIB;
        return gal_matchfrom_(m, s, n, k, a);
    }
    case GAL_SC_SUBSEQ:
        if (m->host >= 0 && e == m->host) return GAL_M_ALLSIB;
        for (i32 a = gal_prevelem_(m->d, e); a >= 0; a = gal_prevelem_(m->d, a)) {
            i32 r = gal_matchfrom_(m, s, n, k, a);
            if (r == GAL_M_YES || r == GAL_M_ALLSIB || r == GAL_M_ALL) return r;
        }
        return GAL_M_ALLSIB;
    }
    return GAL_M_LOCAL;
}

static b32 gal_complexmatch_(gal_mctx *m, gal_complex const *c, i32 e)
{
    return gal_matchfrom_(m, m->S->s + c->first, c->first + c->n - c->first, 0, e) == GAL_M_YES;
}

static b32 gal_listmatch_(gal_mctx *m, i32 list, i32 e)
{
    gal_sellist L = m->S->lists[list];
    for (i32 q = 0; q < L.n; q++) {
        gal_complex const *c = &m->S->c[L.first + q];
        if (c->pseudo) continue;   // pseudo-elements never match inside :is()
        if (gal_complexmatch_(m, c, e)) return 1;
    }
    return 0;
}

// :has(): does some element related to e by the relative selector match?
// The relative selector's entries end with the anchor combinator; the
// candidates are e's descendants, children, next sibling, or following
// siblings (and their descendants for compound chains), tested by
// matching right to left with e's position checked at the anchor.
typedef struct { gal_mctx *m; i32 anchor; } gal_hasctx;

static i32 gal_relmatch_(gal_mctx *m, gal_simple const *s, i32 n, i32 k, i32 e, i32 anchor)
{
    i32 nx;
    if (!gal_compoundmatch_(m, s, n, k, e, &nx)) return GAL_M_LOCAL;
    i32 comb = s[nx].op;
    k = nx + 1;
    b32 atanchor = k >= n;   // the next compound is the anchor itself
    switch (comb) {
    case GAL_SC_DESC:
        for (i32 a = m->E[e].parent; a >= 0; a = m->E[a].parent) {
            if (atanchor) { if (a == anchor) return GAL_M_YES; continue; }
            i32 r = gal_relmatch_(m, s, n, k, a, anchor);
            if (r == GAL_M_YES || r == GAL_M_ALL) return r;
            if (a == anchor) break;
        }
        return GAL_M_ALL;
    case GAL_SC_CHILD: {
        i32 a = m->E[e].parent;
        if (a < 0) return GAL_M_ALL;
        if (atanchor) return a == anchor ? GAL_M_YES : GAL_M_LOCAL;
        i32 r = gal_relmatch_(m, s, n, k, a, anchor);
        return r == GAL_M_ALLSIB ? GAL_M_LOCAL : r;
    }
    case GAL_SC_NEXT: {
        i32 a = gal_prevelem_(m->d, e);
        if (a < 0) return GAL_M_ALLSIB;
        if (atanchor) return a == anchor ? GAL_M_YES : GAL_M_LOCAL;
        return gal_relmatch_(m, s, n, k, a, anchor);
    }
    case GAL_SC_SUBSEQ:
        for (i32 a = gal_prevelem_(m->d, e); a >= 0; a = gal_prevelem_(m->d, a)) {
            if (atanchor) { if (a == anchor) return GAL_M_YES; continue; }
            i32 r = gal_relmatch_(m, s, n, k, a, anchor);
            if (r == GAL_M_YES || r == GAL_M_ALLSIB || r == GAL_M_ALL) return r;
        }
        return GAL_M_ALLSIB;
    }
    return GAL_M_LOCAL;
}

static b32 gal_hasmatch_(gal_mctx *m, i32 list, i32 e)
{
    gal_doc *d = m->d;
    if (m->S->hasbits && m->S->hasbits[list]) return m->S->hasbits[list][e];
    gal_sellist L = m->S->lists[list];
    if (m->hasdepth > 0) return 0;   // :has() inside :has() is invalid; be safe
    m->hasdepth++;
    b32 found = 0;
    for (i32 q = 0; q < L.n && !found; q++) {
        gal_complex const *c = &m->S->c[L.first + q];
        gal_simple const *s = m->S->s + c->first;
        i32 n = c->n;
        // does the selector cross sibling combinators? then candidates are
        // following siblings and their subtrees; else e's subtree
        b32 sib = 0, desc = 0;
        for (i32 k = 0; k < n; k++) {
            if (s[k].kind != GAL_SS_COMB) continue;
            if (s[k].op == GAL_SC_NEXT || s[k].op == GAL_SC_SUBSEQ) sib = 1; else desc = 1;
        }
        i32 root = d->elems[e];
        // walk the candidates: e's subtree, or e's following siblings and
        // (when there are descendant combinators too) their subtrees
        i32 start = sib ? d->nodes[root].next : d->nodes[root].first;
        for (i32 c0 = start; c0 && !found; c0 = d->nodes[c0].next) {
            i32 x = c0;
            for (;;) {
                if (d->nodes[x].type == GAL_ELEMENT) {
                    if (gal_relmatch_(m, s, n, 0, d->nodes[x].elem, e) == GAL_M_YES) { found = 1; break; }
                }
                b32 down = d->nodes[x].first && (!sib || desc) &&
                           !(d->nodes[x].ns == GAL_NS_HTML && d->nodes[x].name == GAL_A_template);
                if (down) { x = d->nodes[x].first; continue; }
                while (x != c0 && !d->nodes[x].next) x = d->nodes[x].parent;
                if (x == c0) break;
                x = d->nodes[x].next;
            }
        }
    }
    m->hasdepth--;
    return found;
}

// Element facts for matching: ids, classes, sibling indices, ancestor
// blooms. One pass in tree order (elems are in tree order, so a parent's
// entry is done before its children's).
// Declarative shadow DOM: the shadow root (template node) of a host
// node, or 0.
static i32 gal_shadowof_(gal_doc const *d, i32 host)
{
    if (!(d->nodes[host].flags & GAL_N_SHADOWHOST)) return 0;
    for (i32 c = d->nodes[host].first; c; c = d->nodes[c].next)
        if (d->nodes[c].flags & GAL_N_SHADOWROOT) return c;
    return 0;
}

// Slot assignment: per node, the slot node a host's light child (element
// or text) is assigned to, by its slot attribute's name (text: the
// default slot), the first slot of that name in tree order in the shadow
// tree; 0 for none. Null when the document has no shadow roots.
static i32 *gal_assignslots_(gal_t *t, gal_doc *d)
{
    gal_node const *N = d->nodes;
    i32 *slotof = 0;
    for (i32 h = 1; h < d->nnodes; h++) {
        i32 root = gal_shadowof_(d, h);
        if (!root) continue;
        if (!slotof) slotof = NEW(t, d->nnodes + 1, i32);
        // the shadow tree's slots in tree order (not inside nested templates)
        i32 *sl = 0, ns = 0, cs = 0;
        for (i32 x = N[root].first; x;) {
            gal_node const *n = &N[x];
            b32 tmpl = n->type == GAL_ELEMENT && n->ns == GAL_NS_HTML && n->name == GAL_A_template;
            if (n->type == GAL_ELEMENT && n->ns == GAL_NS_HTML && n->name == GAL_A_slot) *PUSH(t, sl, ns, cs) = x;
            if (n->first && !tmpl) { x = n->first; continue; }
            while (x != root && !N[x].next) x = N[x].parent;
            if (x == root) break;
            x = N[x].next;
        }
        if (!ns) continue;
        for (i32 c = N[h].first; c; c = N[c].next) {
            if (c == root || (N[c].type != GAL_ELEMENT && N[c].type != GAL_TEXT)) continue;
            gal_str name = N[c].type == GAL_ELEMENT ? gal_attr_get(d, c, GAL_A_slot) : (gal_str){0, 0};
            for (i32 q = 0; q < ns; q++) {
                gal_str sn = gal_attr_get(d, sl[q], GAL_A_name);
                if (sn.len == name.len && (!sn.len || gal_streq_(sn, name))) { slotof[c] = sl[q]; break; }
            }
        }
    }
    return slotof;
}

static void gal_einfo_(gal_t *t, gal_doc *d, gal_einfo *E)
{
    gal_node *N = d->nodes;
    for (i32 e = 0; e < d->nelems; e++) {
        gal_einfo *ei = &E[e];
        gal_node *n = &N[d->elems[e]];
        i32 p = n->parent;
        ei->parent = (p && N[p].type == GAL_ELEMENT) ? N[p].elem : -1;
        ei->scope = ei->parent < 0 ? 0 : N[p].ns == GAL_NS_HTML && N[p].name == GAL_A_template ? p : E[ei->parent].scope;
        // a template's contents are a fragment of their own: no ancestors
        // to match, and no part of the template's subtree for :has()
        if (ei->parent >= 0 && N[p].ns == GAL_NS_HTML && N[p].name == GAL_A_template) ei->parent = -1;
        if (ei->parent >= 0) {
            gal_einfo *pe = &E[ei->parent];
            gal_node *pn = &N[d->elems[ei->parent]];
            for (i32 w = 0; w < 4; w++) ei->bloom[w] = pe->bloom[w];
            u32 hs[8];
            i32 nh = 0;
            hs[nh++] = gal_bloomhash_(pn->name, 0x7a);
            if (pe->id) hs[nh++] = gal_bloomhash_(pe->id, 0x1d);
            for (i32 q = 0; q < pe->ncls && nh < 8; q++) hs[nh++] = gal_bloomhash_(pe->cls[q], 0xc1);
            for (i32 q = 0; q < nh; q++) {
                u32 h = hs[q];
                ei->bloom[(h >> 6) & 3] |= 1ull << (h & 63);
                ei->bloom[(h >> 14) & 3] |= 1ull << ((h >> 8) & 63);
            }
            // classes past 6 are not in the filter: the filter only rejects,
            // so a missing name would make it reject wrongly. Mark it full.
            if (pe->ncls > 6) for (i32 w = 0; w < 4; w++) ei->bloom[w] = ~0ull;
        }
        // id and classes
        for (i32 q = 0; q < n->nattr; q++) {
            gal_attr *a = &d->attrs[n->attr + q];
            if (a->ns != GAL_NS_NONE) continue;
            if (a->name == GAL_A_id && a->value.len) ei->id = gal_intern_(t, d, a->value);
            if (a->name == GAL_A_class) {
                gal_str v = a->value;
                i32 cnt = 0;
                for (iz i = 0; i < v.len;) {
                    while (i < v.len && gal_isspace_((u8)v.data[i])) i++;
                    if (i >= v.len) break;
                    while (i < v.len && !gal_isspace_((u8)v.data[i])) i++;
                    cnt++;
                }
                gal_atom *cls = NEW(t, cnt ? cnt : 1, gal_atom);
                cnt = 0;
                for (iz i = 0; i < v.len;) {
                    while (i < v.len && gal_isspace_((u8)v.data[i])) i++;
                    if (i >= v.len) break;
                    iz j = i;
                    while (j < v.len && !gal_isspace_((u8)v.data[j])) j++;
                    gal_str w = {v.data + i, j - i};
                    cls[cnt++] = gal_intern_(t, d, w);
                    i = j;
                }
                ei->cls = cls;
                ei->ncls = cnt;
            }
        }
    }
    // sibling indices: per parent, count element children and per-name
    // counts with a stamp array indexed by atom
    i32 natoms = d->x->atoms.base + d->x->atoms.n;
    i32 *cnt = NEW(t, natoms + 1, i32), *stamp = NEW(t, natoms + 1, i32);
    for (i32 pnode = 0; pnode < d->nnodes; pnode++) {
        gal_node *pn = &N[pnode];
        if (pn->type != GAL_ELEMENT && pn->type != GAL_DOCUMENT) continue;
        if (!pn->first) continue;
        i32 k = 0;
        for (i32 c = pn->first; c; c = N[c].next) {
            if (N[c].type != GAL_ELEMENT || (N[c].flags & GAL_N_SHADOWROOT)) continue;
            gal_atom a = N[c].name;
            if (stamp[a] != pnode + 1) { stamp[a] = pnode + 1; cnt[a] = 0; }
            E[N[c].elem].idx = ++k;
            E[N[c].elem].tidx = ++cnt[a];
        }
        for (i32 c = pn->first; c; c = N[c].next) {
            if (N[c].type != GAL_ELEMENT || (N[c].flags & GAL_N_SHADOWROOT)) continue;
            E[N[c].elem].nsib = k;
            E[N[c].elem].ntsib = cnt[N[c].name];
        }
    }
}

// Quick rejection by the ancestor bloom filter.
static b32 gal_bloomok_(gal_complex const *c, gal_einfo const *ei)
{
    for (i32 q = 0; q < 4 && c->bloom[q]; q++) {
        u32 h = c->bloom[q];
        if (!(ei->bloom[(h >> 6) & 3] >> (h & 63) & 1)) return 0;
        if (!(ei->bloom[(h >> 14) & 3] >> ((h >> 8) & 63) & 1)) return 0;
    }
    return 1;
}

// Precompute :has() for relative selectors that are one compound after
// their combinator (":has(> img)", ":has(.x)", ":has(+ p)", ":has(~ p)"):
// the compound's matches do not depend on the anchor, so each kind is one
// pass over the tree (children before parents, later siblings first)
// instead of a search per element. Other :has() arguments are searched.
static void gal_hasprecompute_(gal_t *t, gal_doc *d, gal_einfo const *E, gal_sels *S)
{
    for (i32 k = 0; k < S->ns; k++) {
        gal_simple const *sp = &S->s[k];
        if (sp->kind != GAL_SS_PSEUDO || sp->op != GAL_PC_HAS || sp->sub < 0) continue;
        i32 list = sp->sub;
        if (S->hasbits && S->hasbits[list]) continue;
        gal_sellist L = S->lists[list];
        b32 simple = 1;
        for (i32 q = 0; q < L.n && simple; q++) {
            gal_complex const *c = &S->c[L.first + q];
            for (i32 r = 0; r < c->n - 1 && simple; r++) if (S->s[c->first + r].kind == GAL_SS_COMB) simple = 0;
            if (S->s[c->first + c->n - 1].kind != GAL_SS_COMB) simple = 0;
            // a nested :has() keeps the search (it is invalid anyway)
            for (i32 r = 0; r < c->n && simple; r++) {
                gal_simple const *x = &S->s[c->first + r];
                if (x->kind == GAL_SS_PSEUDO && x->op == GAL_PC_HAS) simple = 0;
            }
        }
        if (!simple) continue;
        if (!S->hasbits) S->hasbits = NEW(t, S->nl + 1, u8 *);
        i32 n = d->nelems;
        u8 *res = NEW(t, n + 1, u8), *mt = NEW(t, n + 1, u8), *sub = NEW(t, n + 1, u8);
        gal_mctx m;
        gal_zero_(&m, (iz)sizeof(m));
        m.d = d;
        m.S = S;
        m.E = E;
        m.scope = -1;
        m.host = -1;
        m.hasdepth = 1;   // nested :has() inside the compound never matches
        for (i32 q = 0; q < L.n; q++) {
            gal_complex const *c = &S->c[L.first + q];
            i32 comb = S->s[c->first + c->n - 1].op;
            for (i32 e = 0; e < n; e++) {
                i32 nx;
                mt[e] = (u8)gal_compoundmatch_(&m, S->s + c->first, c->n, 0, e, &nx);
            }
            if (comb == GAL_SC_DESC) {
                gal_zero_(sub, n + 1);
                // children come after parents in tree order: walk backwards
                for (i32 e = n - 1; e >= 0; e--) {
                    i32 p = E[e].parent;
                    if (p >= 0 && (mt[e] || sub[e])) sub[p] = 1;
                }
                for (i32 e = 0; e < n; e++) res[e] |= sub[e];
            } else if (comb == GAL_SC_CHILD) {
                for (i32 e = 0; e < n; e++) if (mt[e] && E[e].parent >= 0) res[E[e].parent] = 1;
            } else {
                // siblings: the next element sibling, or any later one
                for (i32 e = n - 1; e >= 0; e--) {
                    i32 nxs = -1;
                    for (i32 x = d->nodes[d->elems[e]].next; x; x = d->nodes[x].next) {
                        if (d->nodes[x].type == GAL_ELEMENT) { nxs = d->nodes[x].elem; break; }
                    }
                    if (nxs < 0) { sub[e] = 0; continue; }
                    if (comb == GAL_SC_NEXT) res[e] |= mt[nxs];
                    else { sub[e] = (u8)(mt[nxs] || sub[nxs]); res[e] |= sub[e]; }
                }
            }
        }
        S->hasbits[list] = res;
    }
}
