// ----------------------------------------------------------------------
// Extensions: registries in the context
// ----------------------------------------------------------------------

typedef struct { gal_str name; gal_pcfn fn; void *ctx; } gal_extpc;
typedef struct { gal_str name; gal_layoutfn fn; void *ctx; } gal_extdisplay;
typedef struct { gal_str name; f32 px, em, vw, vh; } gal_extunit;
typedef struct { gal_str name; gal_atrulefn fn; void *ctx; } gal_extatrule;
typedef struct { gal_str name, syntax, initial; b32 inherits; } gal_extprop;
typedef struct { gal_str name; gal_fnfn fn; void *ctx; } gal_extfn;
typedef struct { gal_computedfn fn; void *ctx; } gal_exthook;

struct gal_ctxx {
    gal_extpc *pc; i32 npc, cpc;
    gal_buf    uacss;           // extension UA rules
    gal_extdisplay *disp; i32 ndisp, cdisp;
    gal_extunit *units; i32 nunits, cunits;
    gal_extatrule *atrule; i32 natrule, catrule;
    gal_extprop *props; i32 nprops, cprops;
    gal_extfn *fns; i32 nfns, cfns;
    gal_exthook *hooks; i32 nhooks, chooks;
    struct gal_ruleset_ *ua;    // the compiled UA rules (style section)
};

static b32 gal_compileua_(gal_ctx *cx);

static struct gal_ctxx *gal_ctxx_(gal_ctx *cx)
{
    if (!cx->x) {
        cx->x = (struct gal_ctxx *)gal_alloc(cx->arena, (iz)sizeof(struct gal_ctxx),
                                             (iz)gal_alignof_(struct gal_ctxx));
    }
    return cx->x;
}

typedef struct { gal_ctx *cx; gal_str name; gal_pcfn fn; void *ctx; i32 r; gal_t *t; } gal_extjob;

static void gal_extpcjob_(void *arg)
{
    gal_extjob *j = (gal_extjob *)arg;
    struct gal_ctxx *X = j->cx->x;
    gal_extpc *e = PUSH(j->t, X->pc, X->npc, X->cpc);
    e->name = gal_strdup_(j->t, j->name);
    e->fn = j->fn;
    e->ctx = j->ctx;
    j->r = X->npc - 1;
}

int32_t gal_ext_pseudoclass(gal_ctx *cx, gal_str name, gal_pcfn match, void *ctx)
{
    if (!cx || cx->sealed || !match || name.len <= 0 || !gal_ctxx_(cx)) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extjob j = {cx, name, match, ctx, -1, &t};
    if (!gal_run_(&t, &cx->host, gal_extpcjob_, &j)) return -1;
    return j.r;
}

static i32 gal_ext_pcfind_(gal_ctx *cx, gal_str name)
{
    if (!cx->x) return -1;
    for (i32 i = 0; i < cx->x->npc; i++) if (gal_strieq_(cx->x->pc[i].name, name)) return i;
    return -1;
}

static void gal_extuajob_(void *arg)
{
    gal_extjob *j = (gal_extjob *)arg;
    gal_bputs_(j->t, &j->cx->x->uacss, j->name);
    gal_bputc_(j->t, &j->cx->x->uacss, '\n');
    j->r = 0;
}

int32_t gal_ext_uastyle(gal_ctx *cx, gal_str css)
{
    if (!cx || cx->sealed || css.len < 0 || !gal_ctxx_(cx)) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extjob j = {cx, css, 0, 0, -1, &t};
    if (!gal_run_(&t, &cx->host, gal_extuajob_, &j)) return -1;
    if (!gal_compileua_(cx)) return -1;
    return j.r;
}

static i32 gal_ext_displayfind_(gal_ctx *cx, gal_str name)
{
    if (!cx->x) return -1;
    for (i32 i = 0; i < cx->x->ndisp; i++) if (gal_strieq_(cx->x->disp[i].name, name)) return i;
    return -1;
}

typedef struct { gal_ctx *cx; gal_str name; f32 px, em, vw, vh; i32 r; gal_t *t; } gal_extunitjob;

static void gal_extunitjob_(void *arg)
{
    gal_extunitjob *j = (gal_extunitjob *)arg;
    struct gal_ctxx *X = j->cx->x;
    gal_extunit *u = PUSH(j->t, X->units, X->nunits, X->cunits);
    u->name = gal_strdup_(j->t, j->name);
    u->px = j->px; u->em = j->em; u->vw = j->vw; u->vh = j->vh;
    j->r = X->nunits - 1;
}

int32_t gal_ext_unit(gal_ctx *cx, gal_str name, float px, float em, float vw, float vh)
{
    if (!cx || cx->sealed || name.len <= 0 || !gal_ctxx_(cx)) return -1;
    if (gal_unitfind_(name) >= 0) return -1;
    if (cx->x->nunits >= 127) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extunitjob j = {cx, name, px, em, vw, vh, -1, &t};
    if (!gal_run_(&t, &cx->host, gal_extunitjob_, &j)) return -1;
    return j.r;
}

// A unit by name: built-in, or registered (GAL_U_CUSTOM + index); -1.
static i32 gal_unitfind2_(gal_ctx *cx, gal_str s)
{
    i32 u = gal_unitfind_(s);
    if (u >= 0 || !cx || !cx->x) return u;
    for (i32 i = 0; i < cx->x->nunits; i++) if (gal_strieq_(cx->x->units[i].name, s)) return GAL_U_CUSTOM + i;
    return -1;
}

typedef struct { gal_ctx *cx; gal_str name; gal_atrulefn fn; void *ctx; i32 r; gal_t *t; } gal_extatjob;

static void gal_extatjob_(void *arg)
{
    gal_extatjob *j = (gal_extatjob *)arg;
    struct gal_ctxx *X = j->cx->x;
    gal_extatrule *a = PUSH(j->t, X->atrule, X->natrule, X->catrule);
    a->name = gal_strdup_(j->t, j->name);
    a->fn = j->fn;
    a->ctx = j->ctx;
    j->r = X->natrule - 1;
}

int32_t gal_ext_atrule(gal_ctx *cx, gal_str name, gal_atrulefn fn, void *ctx)
{
    if (!cx || cx->sealed || name.len <= 0 || !fn || !gal_ctxx_(cx)) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extatjob j = {cx, name, fn, ctx, -1, &t};
    if (!gal_run_(&t, &cx->host, gal_extatjob_, &j)) return -1;
    return j.r;
}

typedef struct { gal_ctx *cx; gal_str name; gal_layoutfn fn; void *ctx; i32 r; gal_t *t; } gal_extdispjob;

static void gal_extdispjob_(void *arg)
{
    gal_extdispjob *j = (gal_extdispjob *)arg;
    struct gal_ctxx *X = j->cx->x;
    gal_extdisplay *e = PUSH(j->t, X->disp, X->ndisp, X->cdisp);
    e->name = gal_strdup_(j->t, j->name);
    e->fn = j->fn;
    e->ctx = j->ctx;
    j->r = X->ndisp - 1;
}

int32_t gal_ext_display(gal_ctx *cx, gal_str name, gal_layoutfn fn, void *ctx)
{
    if (!cx || cx->sealed || name.len <= 0 || !fn || !gal_ctxx_(cx)) return -1;
    if (cx->x->ndisp >= 255 - GAL_DISPLAY_CUSTOM) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extdispjob j = {cx, name, fn, ctx, -1, &t};
    if (!gal_run_(&t, &cx->host, gal_extdispjob_, &j)) return -1;
    return j.r;
}

typedef struct { gal_ctx *cx; gal_t *t; i32 kind; gal_str a, b, c; i32 flag; void *fn, *ctx; i32 r; } gal_extgen;

static void gal_extgenjob_(void *arg)
{
    gal_extgen *j = (gal_extgen *)arg;
    struct gal_ctxx *X = j->cx->x;
    if (j->kind == 0) {
        gal_extprop *p = PUSH(j->t, X->props, X->nprops, X->cprops);
        p->name = gal_strdup_(j->t, j->a);
        p->syntax = gal_strdup_(j->t, j->b);
        p->initial = gal_strdup_(j->t, j->c);
        p->inherits = j->flag;
        j->r = X->nprops - 1;
    } else if (j->kind == 1) {
        gal_extfn *f = PUSH(j->t, X->fns, X->nfns, X->cfns);
        f->name = gal_strdup_(j->t, j->a);
        f->fn = (gal_fnfn)(uintptr_t)j->fn;
        f->ctx = j->ctx;
        j->r = X->nfns - 1;
    } else {
        gal_exthook *h = PUSH(j->t, X->hooks, X->nhooks, X->chooks);
        h->fn = (gal_computedfn)(uintptr_t)j->fn;
        h->ctx = j->ctx;
        j->r = X->nhooks - 1;
    }
}

static i32 gal_extgen_(gal_ctx *cx, i32 kind, gal_str a, gal_str b, gal_str c, i32 flag, void *fn, void *ctx)
{
    if (!cx || cx->sealed || !gal_ctxx_(cx)) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extgen j = {cx, &t, kind, a, b, c, flag, fn, ctx, -1};
    if (!gal_run_(&t, &cx->host, gal_extgenjob_, &j)) return -1;
    return j.r;
}

int32_t gal_ext_property(gal_ctx *cx, gal_str name, gal_str syntax, int32_t inherits, gal_str initial)
{
    if (name.len < 3 || name.data[0] != '-' || name.data[1] != '-') return -1;
    return gal_extgen_(cx, 0, name, syntax, initial, inherits != 0, 0, 0);
}

int32_t gal_ext_function(gal_ctx *cx, gal_str name, gal_fnfn fn, void *ctx)
{
    if (!fn || name.len < 3 || name.data[0] != '-' || name.data[1] != '-') return -1;
    gal_str none = {"", 0};
    return gal_extgen_(cx, 1, name, none, none, 0, (void *)(uintptr_t)fn, ctx);
}

int32_t gal_ext_computed(gal_ctx *cx, gal_computedfn fn, void *ctx)
{
    if (!fn) return -1;
    gal_str none = {"", 0};
    return gal_extgen_(cx, 2, none, none, none, 0, (void *)(uintptr_t)fn, ctx);
}
