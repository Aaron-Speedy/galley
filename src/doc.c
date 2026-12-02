// ----------------------------------------------------------------------
// Context, atoms, documents
// ----------------------------------------------------------------------

static gal_str const gal_atomnames_[] = {
    {"", 0},
#define GAL_X_(id, s) {s, (iz)sizeof(s)-1},
    GAL_ATOMS(GAL_X_)
#undef GAL_X_
};

// An atom table: names by number, and an open-addressed hash of them.
typedef struct {
    gal_str *names;  i32 n, cap;   // names[i] is atom base+i
    i32     *slots;  i32 nslots;   // atom numbers, 0 empty; power of two
    i32      base;
} gal_atoms;

static i32 gal_atoms_find_(gal_atoms const *A, gal_str s, u32 h)
{
    if (!A->nslots) return 0;
    u32 mask = (u32)A->nslots - 1;
    for (u32 i = h & mask;; i = (i + 1) & mask) {
        i32 a = A->slots[i];
        if (!a) return 0;
        if (gal_streq_(A->names[a - A->base], s)) return a;
    }
}

static i32 gal_atoms_add_(gal_t *t, gal_atoms *A, gal_str s, u32 h)
{
    if ((A->n + 1) * 2 > A->nslots) {
        i32 ns = A->nslots ? A->nslots * 2 : 256;
        i32 *slots = NEW(t, ns, i32);
        u32 mask = (u32)ns - 1;
        for (i32 k = 0; k < A->nslots; k++) {
            i32 a = A->slots[k];
            if (!a) continue;
            u32 j = gal_hash_(A->names[a - A->base]) & mask;
            while (slots[j]) j = (j + 1) & mask;
            slots[j] = a;
        }
        A->slots = slots;
        A->nslots = ns;
    }
    i32 a = A->base + A->n;
    *PUSH(t, A->names, A->n, A->cap) = gal_strdup_(t, s);
    u32 mask = (u32)A->nslots - 1, j = h & mask;
    while (A->slots[j]) j = (j + 1) & mask;
    A->slots[j] = a;
    return a;
}

static b32 gal_compileua_(gal_ctx *cx);

struct gal_ctx {
    gal_host    host;
    gal_arena  *arena;
    gal_workers workers;
    b32         sealed;     // a document has used it: no more changes
    gal_atoms   atoms;      // known names, then names from extensions
    struct gal_ctxx *x;     // style and extension state (later sections)
};

typedef struct gal_docx gal_docx;
struct gal_docx {
    gal_atoms atoms;        // the document's own names, after the context's
    char     *tb;           // text block being filled
    iz        tblen, tbcap;
    i32       nodecap, attrcap;
    i32       nfreed;
    i32       fragment;     // fragment parsing: the root html element
    gal_t     t;            // the calling thread's work state
    struct gal_sstate_ *style;          // style state (gal_style)
    i32      *slotof;       // per node: its assigned slot node, 0 (null: no shadow roots)
    struct gal_extrasheet *extra;       // sheets from gal_add_sheet
    // Container queries: each query container's content box size (w, h
    // per element) from the last layout, -1 before; gal_layout styles
    // and lays out again while they change (see gal_layout).
    f32      *cq;
    gal_media smedia;       // the media of the last gal_style
    u8        hascq;        // the last gal_style made a query container
    u8        restyle;      // gal_layout is restyling: report nothing twice
    u8        scripting;    // parsed with scripting on (gal_parseopts): canvas is then replaced
};

static void gal_ctxinit_(void *arg)
{
    gal_t *t = (gal_t *)arg;
    gal_ctx *cx = t->cx;
    cx->atoms.base = 0;
    for (i32 i = 0; i < countof(gal_atomnames_); i++) {
        gal_str s = gal_atomnames_[i];
        if (i == 0) { *PUSH(t, cx->atoms.names, cx->atoms.n, cx->atoms.cap) = s; continue; }
        gal_atoms_add_(t, &cx->atoms, s, gal_hash_(s));
    }
}

gal_ctx *gal_new(gal_arena *a, gal_host const *h)
{
    if (!a) return 0;
    gal_ctx *cx = (gal_ctx *)gal_alloc(a, (iz)sizeof(gal_ctx), (iz)gal_alignof_(gal_ctx));
    if (!cx) return 0;
    if (h) cx->host = *h;
    cx->arena = a;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = a;
    if (!gal_run_(&t, &cx->host, gal_ctxinit_, &t)) return 0;
    if (!gal_compileua_(cx)) return 0;
    return cx;
}

void gal_threads(gal_ctx *cx, gal_workers const *w)
{
    if (!cx) return;
    if (w && w->run && w->nworkers > 1) cx->workers = *w;
    else gal_zero_(&cx->workers, (iz)sizeof(cx->workers));
}

static void gal_raise_(gal_t *t)
{
    gal_host const *h = &t->cx->host;
    if (h->raise) h->raise(t->env);
#ifdef GAL_BUILTIN_UNWIND
    gal_braise_(t->env);
#endif
    // A host that gives execute must give raise; with neither and no
    // builtins there is nowhere to go.
    for (;;) {}
}

static void gal_diag_(gal_t *t, i32 code, gal_str msg, gal_str src, iz where)
{
    if (t->worker) return;   // workers report through their results
    gal_host const *h = &t->cx->host;
    if (!h->diag) return;
    gal_diag d;
    d.code = code;
    d.msg = msg;
    d.src = src;
    d.where = where;
    h->diag(h->ctx, &d);
}

// A limit was reached: reported once per entry point.
static void gal_limit_(gal_t *t, gal_str what)
{
    if (t->limit) return;
    t->limit = 1;
    gal_diag_(t, GAL_D_LIMIT, what, S(""), -1);
}

// The atom of a name, made if new (in the document's table).
static gal_atom gal_intern_(gal_t *t, gal_doc *d, gal_str s)
{
    u32 h = gal_hash_(s);
    i32 a = gal_atoms_find_(&d->cx->atoms, s, h);
    if (a) return a;
    gal_atoms *A = &d->x->atoms;
    a = gal_atoms_find_(A, s, h);
    if (a) return a;
    return gal_atoms_add_(t, A, s, h);
}

gal_atom gal_atom_find(gal_doc *d, gal_str s)
{
    if (!d) return 0;
    u32 h = gal_hash_(s);
    i32 a = gal_atoms_find_(&d->cx->atoms, s, h);
    if (!a && d->x) a = gal_atoms_find_(&d->x->atoms, s, h);
    return a;
}

// Lookup in both tables without a document (the context alone).
static gal_atom gal_atom_find2_(gal_ctx *cx, gal_docx *x, gal_str s)
{
    u32 h = gal_hash_(s);
    i32 a = gal_atoms_find_(&cx->atoms, s, h);
    if (!a && x) a = gal_atoms_find_(&x->atoms, s, h);
    return a;
}

gal_str gal_atom_name(gal_doc *d, gal_atom a)
{
    gal_str none = {"", 0};
    if (!d || a <= 0) return none;
    if (a < d->cx->atoms.n) return d->cx->atoms.names[a];
    a -= d->x->atoms.base;
    if (a < d->x->atoms.n) return d->x->atoms.names[a];
    return none;
}

int32_t gal_failed(gal_doc *d) { return !d || d->failed; }

// A new document with its node 0, under t (t->arena is the document's).
static gal_doc *gal_docnew_(gal_t *t, gal_ctx *cx, gal_arena *a)
{
    gal_doc *d = NEW(t, 1, gal_doc);
    d->cx = cx;
    d->arena = a;
    d->x = NEW(t, 1, gal_docx);
    d->x->atoms.base = cx->atoms.n;
    GROW(t, d->nodes, d->x->nodecap, 64);
    d->nnodes = 1;
    d->nodes[0].type = GAL_DOCUMENT;
    t->doc = d;
    cx->sealed = 1;
    return d;
}

static i32 gal_nodenew_(gal_t *t, gal_doc *d, i32 type)
{
    if (d->nnodes >= GAL_MAX_NODES) gal_oom_(t);
    gal_node *n = PUSH(t, d->nodes, d->nnodes, d->x->nodecap);
    gal_zero_(n, (iz)sizeof(*n));   // reserved space is not zeroed
    n->type = (u8)type;
    return (i32)(n - d->nodes);
}

// Reserve room for about the nodes and attributes a source of len bytes
// makes (one node per 24 bytes, one attribute per 48), so the arrays
// rarely move while parsing. The room is not zeroed.
static void gal_docreserve_(gal_t *t, gal_doc *d, iz len)
{
    iz nn = len / 24 + 64, na = len / 48 + 16;
    if (nn > GAL_MAX_NODES) nn = GAL_MAX_NODES;
    if (na > 1 << 26) na = 1 << 26;
    if (nn > d->x->nodecap) {
        gal_node *v = NEWRAW(t, nn, gal_node);
        gal_cpy_(v, d->nodes, (iz)d->nnodes * (iz)sizeof(gal_node));
        d->nodes = v;
        d->x->nodecap = (i32)nn;
    }
    if (na > d->x->attrcap) {
        gal_attr *v = NEWRAW(t, na, gal_attr);
        gal_cpy_(v, d->attrs, (iz)d->nattrs * (iz)sizeof(gal_attr));
        d->attrs = v;
        d->x->attrcap = (i32)na;
    }
}

// Unlink node c from its parent.
static void gal_unlink_(gal_doc *d, i32 c)
{
    gal_node *N = d->nodes, *n = &N[c];
    i32 p = n->parent;
    if (!p && c != N[0].first) return;   // not in the tree
    if (n->prev) N[n->prev].next = n->next; else N[p].first = n->next;
    if (n->next) N[n->next].prev = n->prev; else N[p].last = n->prev;
    n->parent = n->next = n->prev = 0;
}

// Insert c into p before ref (0: at the end), unlinking it first.
static void gal_insert_(gal_doc *d, i32 p, i32 c, i32 ref)
{
    gal_node *N = d->nodes;
    if (N[c].parent || N[0].first == c) gal_unlink_(d, c);
    gal_node *n = &N[c];
    n->parent = p;
    if (ref) {
        n->next = ref;
        n->prev = N[ref].prev;
        if (n->prev) N[n->prev].next = c; else N[p].first = c;
        N[ref].prev = c;
    } else {
        n->prev = N[p].last;
        n->next = 0;
        if (n->prev) N[n->prev].next = c; else N[p].first = c;
        N[p].last = c;
    }
}

// Append bytes to text node c's data. Text grows in blocks shared by all
// text nodes; data that is the last thing in the current block is
// extended where it lies. A node that must move gets a buffer of its own
// with room to double, whose size it keeps in its attr field (unused by
// text nodes), so appends that alternate between nodes (foster parented
// text) still cost amortized constant time per byte.
static void gal_textappend_(gal_t *t, gal_doc *d, i32 c, char const *s, iz n)
{
    gal_docx *x = d->x;
    gal_node *nd = &d->nodes[c];
    iz old = nd->text.len;
    if (n <= 0) return;
    if (n > 0x3fffffff - old) gal_oom_(t);
    if (nd->attr > 0 && old + n <= nd->attr) {   // its own buffer, with room
        gal_cpy_((char *)nd->text.data + old, s, n);
        nd->text.len = old + n;
        return;
    }
    b32 atend = nd->attr <= 0 && old && nd->text.data + old == x->tb + x->tblen;
    if ((atend || !old) && x->tblen + n <= x->tbcap) {
        if (!old) nd->text.data = x->tb + x->tblen;
        gal_cpy_(x->tb + x->tblen, s, n);
        x->tblen += n;
        nd->text.len = old + n;
        return;
    }
    if (!old) {   // a new block to share
        iz cap = 4096;
        while (cap < n) cap *= 2;
        x->tb = NEWRAW(t, cap, char);
        x->tbcap = cap;
        x->tblen = n;
        gal_cpy_(x->tb, s, n);
        nd = &d->nodes[c];
        nd->text.data = x->tb;
        nd->text.len = n;
        return;
    }
    iz cap = 64;
    while (cap < (old + n) * 2) cap *= 2;
    char *nb = NEWRAW(t, cap, char);
    nd = &d->nodes[c];
    gal_cpy_(nb, nd->text.data, old);
    gal_cpy_(nb + old, s, n);
    nd->text.data = nb;
    nd->text.len = old + n;
    nd->attr = (i32)cap;
}

// Number the elements in tree order (doc->elems, node.elem). Iterative.
static void gal_numberelems_(gal_t *t, gal_doc *d)
{
    gal_node *N = d->nodes;
    i32 count = 0;
    for (i32 i = 1; i < d->nnodes; i++) {
        if (N[i].type != GAL_ELEMENT) continue;
        count++;
        N[i].elem = -1;   // until found in the tree
    }
    d->elems = NEW(t, count + 1, i32);
    d->nelems = 0;
    i32 c = N[0].first;
    while (c) {
        if (N[c].type == GAL_ELEMENT) {
            N[c].elem = d->nelems;
            d->elems[d->nelems++] = c;
        }
        if (N[c].first) { c = N[c].first; continue; }
        while (c && !N[c].next) c = N[c].parent;
        if (c) c = N[c].next;
    }
}

gal_str gal_attr_get(gal_doc *d, int32_t node, gal_atom name)
{
    gal_str none = {0, 0};
    if (!d || node <= 0 || node >= d->nnodes) return none;
    gal_node *n = &d->nodes[node];
    if (n->type != GAL_ELEMENT) return none;
    for (i32 i = 0; i < n->nattr; i++) {
        gal_attr *a = &d->attrs[n->attr + i];
        if (a->name == name && a->ns == GAL_NS_NONE) return a->value;
    }
    return none;
}

// A doctype's text is "public\0system", with a byte before each part
// saying whether it was present: "\1public\0\1system" (\0 for missing).
static gal_str gal_doctype_part_(gal_doc *d, i32 node, i32 which, i32 *present)
{
    gal_str r = {"", 0};
    if (present) *present = 0;
    if (!d || node <= 0 || node >= d->nnodes || d->nodes[node].type != GAL_DOCTYPE) return r;
    gal_str s = d->nodes[node].text;
    iz i = 0;
    for (i32 k = 0; k < which; k++) {
        i++;   // the presence byte, which may be 0
        while (i < s.len && s.data[i]) i++;
        i++;
    }
    if (i >= s.len) return r;
    if (present) *present = s.data[i] == 1;
    i++;
    iz j = i;
    while (j < s.len && s.data[j]) j++;
    r.data = s.data + i;
    r.len = j - i;
    return r;
}
gal_str gal_doctype_public(gal_doc *d, int32_t node, int32_t *present) { return gal_doctype_part_(d, node, 0, present); }
gal_str gal_doctype_system(gal_doc *d, int32_t node, int32_t *present) { return gal_doctype_part_(d, node, 1, present); }

// ----------------------------------------------------------------------
// Dumps into caller buffers
// ----------------------------------------------------------------------

typedef struct { char *buf; iz cap, len; } gal_out;
static void gal_out_(gal_out *o, char const *s, iz n)
{
    for (iz i = 0; i < n; i++, o->len++) if (o->len < o->cap) o->buf[o->len] = s[i];
}
static void gal_outs_(gal_out *o, gal_str s) { gal_out_(o, s.data, s.len); }
static void gal_outz_(gal_out *o, char const *z) { iz n = 0; while (z[n]) n++; gal_out_(o, z, n); }
static void gal_outindent_(gal_out *o, i32 depth)
{
    gal_out_(o, "| ", 2);
    for (i32 i = 0; i < depth; i++) gal_out_(o, "  ", 2);
}

static char const *gal_nsprefix_(i32 ns)
{
    switch (ns) {
    case GAL_NS_SVG: return "svg ";
    case GAL_NS_MATHML: return "math ";
    case GAL_NS_XLINK: return "xlink ";
    case GAL_NS_XML: return "xml ";
    case GAL_NS_XMLNS: return "xmlns ";
    }
    return "";
}

// Order attributes by their html5lib name: "xlink href", "xml:base".
static i32 gal_attrcmp_(gal_doc *d, gal_attr const *x, gal_attr const *y)
{
    char const *xp = x->ns >= GAL_NS_XLINK ? gal_nsprefix_(x->ns) : "";
    char const *yp = y->ns >= GAL_NS_XLINK ? gal_nsprefix_(y->ns) : "";
    gal_str xs = gal_atom_name(d, x->name), ys = gal_atom_name(d, y->name);
    iz xl = 0, yl = 0;
    while (xp[xl]) xl++;
    while (yp[yl]) yl++;
    iz xn = xl + xs.len, yn = yl + ys.len;
    for (iz k = 0; k < xn && k < yn; k++) {
        u8 a = (u8)(k < xl ? xp[k] : xs.data[k - xl]);
        u8 b = (u8)(k < yl ? yp[k] : ys.data[k - yl]);
        if (a != b) return a < b ? -1 : 1;
    }
    return xn < yn ? -1 : xn > yn ? 1 : 0;
}

ptrdiff_t gal_dump_tree(gal_doc *d, char *buf, ptrdiff_t cap)
{
    gal_out o = {buf, cap < 0 ? 0 : cap, 0};
    if (!d) return 0;
    gal_node *N = d->nodes;
    i32 top = d->x ? d->x->fragment : 0;   // fragments: the root's children
    i32 c = N[top].first, depth = 0;
    while (c) {
        gal_node *n = &N[c];
        gal_outindent_(&o, depth);
        switch (n->type) {
        case GAL_DOCTYPE: {
            gal_outz_(&o, "<!DOCTYPE ");
            gal_outs_(&o, gal_atom_name(d, n->name));
            i32 hp, hs;
            gal_str pub = gal_doctype_public(d, c, &hp), sys = gal_doctype_system(d, c, &hs);
            if (pub.len || sys.len) {
                gal_outz_(&o, " \""); gal_outs_(&o, pub); gal_outz_(&o, "\" \"");
                gal_outs_(&o, sys); gal_outz_(&o, "\"");
            }
            gal_outz_(&o, ">\n");
            break;
        }
        case GAL_COMMENT:
            gal_outz_(&o, "<!-- "); gal_outs_(&o, n->text); gal_outz_(&o, " -->\n");
            break;
        case GAL_TEXT:
            gal_outz_(&o, "\""); gal_outs_(&o, n->text); gal_outz_(&o, "\"\n");
            break;
        case GAL_PI:
            gal_outz_(&o, "<?"); gal_outs_(&o, gal_atom_name(d, n->name)); gal_outz_(&o, " ");
            gal_outs_(&o, n->text); gal_outz_(&o, ">\n");
            break;
        case GAL_ELEMENT: {
            gal_outz_(&o, "<");
            gal_outz_(&o, n->ns == GAL_NS_SVG || n->ns == GAL_NS_MATHML ? gal_nsprefix_(n->ns) : "");
            gal_outs_(&o, gal_atom_name(d, n->name));
            gal_outz_(&o, ">\n");
            // attributes sorted by (prefix name), as html5lib's format wants
            i32 na = n->nattr;
            gal_attr *A = d->attrs + n->attr;
            i32 order[GAL_MAX_ATTRS];
            for (i32 i = 0; i < na; i++) order[i] = i;
            for (i32 i = 1; i < na; i++) {   // insertion sort, na is small
                i32 k = order[i], j = i;
                for (; j > 0; j--) {
                    if (gal_attrcmp_(d, &A[order[j-1]], &A[k]) <= 0) break;
                    order[j] = order[j-1];
                }
                order[j] = k;
            }
            for (i32 i = 0; i < na; i++) {
                gal_attr *a = &A[order[i]];
                gal_outindent_(&o, depth + 1);
                if (a->ns >= GAL_NS_XLINK) gal_outz_(&o, gal_nsprefix_(a->ns));
                gal_outs_(&o, gal_atom_name(d, a->name));
                gal_outz_(&o, "=\""); gal_outs_(&o, a->value); gal_outz_(&o, "\"\n");
            }
            if (n->flags & GAL_N_TEMPLATE) {
                gal_outindent_(&o, depth + 1);
                gal_outz_(&o, "content\n");
            }
            break;
        }
        }
        if (n->first) {
            depth += n->flags & GAL_N_TEMPLATE ? 2 : 1;
            c = n->first;
            continue;
        }
        while (c && !N[c].next) {
            c = N[c].parent;
            if (c == top) { c = 0; break; }
            depth--;
            if (c && (N[c].flags & GAL_N_TEMPLATE)) depth--;
        }
        if (c) c = N[c].next;
    }
    return o.len;
}
