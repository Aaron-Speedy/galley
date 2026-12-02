#define _POSIX_C_SOURCE 200809L
// html5lib.c: runs html5lib-tests' tokenizer and tree-construction suites.
//
//     html5lib [-v] [vendor/html5lib-tests]
//
// Prints pass/total per file and overall; -v prints every failure. The
// tokenizer tests' expected errors are not checked (only tokens); tree
// tests compare the tree dump only. Tests that cannot be expressed in
// UTF-8 input (lone surrogates) are counted as skipped.
#ifndef GALLEY_NO_IMPL
#define GALLEY_IMPLEMENTATION
#endif
#define GALLEY_HOSTED
#include "../galley.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int verbose;

// ----------------------------------------------------------------------
// A small JSON reader
// ----------------------------------------------------------------------

enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };
typedef struct jv jv;
struct jv {
    int    type;
    int    b;
    char  *s;  size_t slen;    // strings (UTF-8)
    int    lone;               // the string had a lone surrogate
    jv   **items; char **keys; int n;
};

typedef struct { char const *p, *e; } jr;

static void jws(jr *r) { while (r->p < r->e && (*r->p == ' ' || *r->p == '\n' || *r->p == '\r' || *r->p == '\t')) r->p++; }

static void putu8(char **o, size_t *n, size_t *cap, unsigned cp)
{
    if (*n + 8 > *cap) { *cap = *cap * 2 + 16; *o = realloc(*o, *cap); }
    char *q = *o + *n;
    if (cp < 0x80) { q[0] = (char)cp; *n += 1; }
    else if (cp < 0x800) { q[0] = (char)(0xc0 | cp >> 6); q[1] = (char)(0x80 | (cp & 63)); *n += 2; }
    else if (cp < 0x10000) { q[0] = (char)(0xe0 | cp >> 12); q[1] = (char)(0x80 | (cp >> 6 & 63)); q[2] = (char)(0x80 | (cp & 63)); *n += 3; }
    else { q[0] = (char)(0xf0 | cp >> 18); q[1] = (char)(0x80 | (cp >> 12 & 63)); q[2] = (char)(0x80 | (cp >> 6 & 63)); q[3] = (char)(0x80 | (cp & 63)); *n += 4; }
}

static unsigned hex4(char const *p)
{
    unsigned v = 0;
    for (int k = 0; k < 4; k++) {
        char c = p[k];
        v = v * 16 + (unsigned)(c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
    }
    return v;
}

static jv *jparse(jr *r);

static jv *jstring(jr *r)
{
    jv *v = calloc(1, sizeof(jv));
    v->type = J_STR;
    size_t cap = 16, n = 0;
    char *o = malloc(cap);
    r->p++;
    while (r->p < r->e && *r->p != '"') {
        char c = *r->p++;
        if (c != '\\') { if (n + 2 > cap) { cap *= 2; o = realloc(o, cap); } o[n++] = c; continue; }
        c = *r->p++;
        switch (c) {
        case 'n': putu8(&o, &n, &cap, '\n'); break;
        case 't': putu8(&o, &n, &cap, '\t'); break;
        case 'r': putu8(&o, &n, &cap, '\r'); break;
        case 'b': putu8(&o, &n, &cap, '\b'); break;
        case 'f': putu8(&o, &n, &cap, '\f'); break;
        case 'u': {
            unsigned cp = hex4(r->p);
            r->p += 4;
            if (cp >= 0xd800 && cp <= 0xdbff && r->p + 6 <= r->e && r->p[0] == '\\' && r->p[1] == 'u') {
                unsigned lo = hex4(r->p + 2);
                if (lo >= 0xdc00 && lo <= 0xdfff) {
                    r->p += 6;
                    cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                }
            }
            if (cp >= 0xd800 && cp <= 0xdfff) { v->lone = 1; cp = 0xfffd; }
            putu8(&o, &n, &cap, cp);
            break;
        }
        default: putu8(&o, &n, &cap, (unsigned char)c); break;
        }
    }
    r->p++;
    o = realloc(o, n + 1);
    o[n] = 0;
    v->s = o;
    v->slen = n;
    return v;
}

static jv *jparse(jr *r)
{
    jws(r);
    jv *v;
    if (*r->p == '"') return jstring(r);
    v = calloc(1, sizeof(jv));
    if (*r->p == '[' || *r->p == '{') {
        int obj = *r->p == '{';
        v->type = obj ? J_OBJ : J_ARR;
        r->p++;
        int cap = 0;
        for (;;) {
            jws(r);
            if (*r->p == ']' || *r->p == '}') { r->p++; break; }
            if (*r->p == ',') { r->p++; continue; }
            if (v->n == cap) {
                cap = cap ? cap * 2 : 4;
                v->items = realloc(v->items, sizeof(jv *) * (size_t)cap);
                v->keys = realloc(v->keys, sizeof(char *) * (size_t)cap);
            }
            if (obj) {
                jv *k = jstring(r);
                jws(r);
                r->p++;   // ':'
                v->keys[v->n] = k->s;
                free(k);
            } else {
                v->keys[v->n] = 0;
            }
            v->items[v->n++] = jparse(r);
        }
        return v;
    }
    if (!strncmp(r->p, "null", 4)) { r->p += 4; v->type = J_NULL; return v; }
    if (!strncmp(r->p, "true", 4)) { r->p += 4; v->type = J_BOOL; v->b = 1; return v; }
    if (!strncmp(r->p, "false", 5)) { r->p += 5; v->type = J_BOOL; return v; }
    v->type = J_NUM;
    while (r->p < r->e && strchr("+-0123456789.eE", *r->p)) r->p++;
    return v;
}

static void jfree(jv *v)
{
    if (!v) return;
    for (int i = 0; i < v->n; i++) { jfree(v->items[i]); if (v->keys[i]) free(v->keys[i]); }
    free(v->items);
    free(v->keys);
    free(v->s);
    free(v);
}

static jv *jget(jv *o, char const *k)
{
    if (!o || o->type != J_OBJ) return 0;
    for (int i = 0; i < o->n; i++) if (!strcmp(o->keys[i], k)) return o->items[i];
    return 0;
}

// Unescape \uXXXX once more (doubleEscaped tests). Returns 0 if a lone
// surrogate results.
static char *pool[1 << 16];
static int npool;
static void poolfree(void) { while (npool) free(pool[--npool]); }

static int dbl(char **s, size_t *len)
{
    size_t cap = *len + 16, n = 0;
    char *o = malloc(cap);
    int ok = 1;
    for (size_t i = 0; i < *len;) {
        if ((*s)[i] == '\\' && i + 5 < *len + 0 && (*s)[i+1] == 'u') {
            unsigned cp = hex4(*s + i + 2);
            i += 6;
            if (cp >= 0xd800 && cp <= 0xdbff && i + 6 <= *len && (*s)[i] == '\\' && (*s)[i+1] == 'u') {
                unsigned lo = hex4(*s + i + 2);
                if (lo >= 0xdc00 && lo <= 0xdfff) { i += 6; cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00); }
            }
            if (cp >= 0xd800 && cp <= 0xdfff) { ok = 0; cp = 0xfffd; }
            putu8(&o, &n, &cap, cp);
            continue;
        }
        if (n + 2 > cap) { cap *= 2; o = realloc(o, cap); }
        o[n++] = (*s)[i++];
    }
    o[n] = 0;
    *s = o;
    *len = n;
    if (npool < (int)(sizeof pool / sizeof *pool)) pool[npool++] = o;
    return ok;
}

// ----------------------------------------------------------------------
// Canonical token lists, as text
// ----------------------------------------------------------------------

typedef struct { char *d; size_t n, cap; } sb;
static void sbput(sb *b, char const *s, size_t n)
{
    if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2; b->d = realloc(b->d, b->cap); }
    memcpy(b->d + b->n, s, n);
    b->n += n;
    b->d[b->n] = 0;
}
static void sbz(sb *b, char const *z) { sbput(b, z, strlen(z)); }

typedef struct { char *name, *value; size_t nl, vl; } kv;
static int kvcmp(void const *a, void const *b)
{
    kv const *x = a, *y = b;
    size_t n = x->nl < y->nl ? x->nl : y->nl;
    int c = memcmp(x->name, y->name, n);
    return c ? c : (int)x->nl - (int)y->nl;
}

static void canon_tag(sb *b, char const *ty, char const *name, size_t nl, kv *a, int na, int sc)
{
    sbz(b, ty); sbz(b, "|"); sbput(b, name, nl);
    qsort(a, (size_t)na, sizeof(kv), kvcmp);
    for (int i = 0; i < na; i++) { sbz(b, "|"); sbput(b, a[i].name, a[i].nl); sbz(b, "="); sbput(b, a[i].value, a[i].vl); }
    if (sc) sbz(b, "|/");
    sbz(b, "\n");
}

// Tokens from galley, with character tokens merged.
typedef struct { sb out; sb chars; } tokctx;

static void flushchars(tokctx *c)
{
    if (!c->chars.n) return;
    sbz(&c->out, "Character|");
    sbput(&c->out, c->chars.d, c->chars.n);
    sbz(&c->out, "\n");
    c->chars.n = 0;
}

static void ontoken(void *u, gal_token const *t)
{
    tokctx *c = u;
    if (t->type == GAL_TK_CHARS) { sbput(&c->chars, t->data.data, (size_t)t->data.len); return; }
    flushchars(c);
    switch (t->type) {
    case GAL_TK_START: case GAL_TK_END: {
        kv a[300];
        int na = 0;
        for (int i = 0; i < t->nattrs && na < 300; i++, na++) {
            a[na].name = (char *)t->attrs[2*i].data; a[na].nl = (size_t)t->attrs[2*i].len;
            a[na].value = (char *)t->attrs[2*i+1].data; a[na].vl = (size_t)t->attrs[2*i+1].len;
        }
        if (t->type == GAL_TK_END) na = 0;
        canon_tag(&c->out, t->type == GAL_TK_START ? "StartTag" : "EndTag", t->name.data, (size_t)t->name.len,
                  a, na, t->type == GAL_TK_START && t->selfclosing);
        break;
    }
    case GAL_TK_COMMENT:
        sbz(&c->out, "Comment|"); sbput(&c->out, t->data.data, (size_t)t->data.len); sbz(&c->out, "\n");
        break;
    case GAL_TK_PI:
        sbz(&c->out, "ProcessingInstruction|"); sbput(&c->out, t->name.data, (size_t)t->name.len);
        sbz(&c->out, "|"); sbput(&c->out, t->data.data, (size_t)t->data.len); sbz(&c->out, "\n");
        break;
    case GAL_TK_DOCTYPE:
        sbz(&c->out, "DOCTYPE|");
        if (t->hasname) sbput(&c->out, t->name.data, (size_t)t->name.len); else sbz(&c->out, "<null>");
        sbz(&c->out, "|");
        if (t->haspub) sbput(&c->out, t->pub.data, (size_t)t->pub.len); else sbz(&c->out, "<null>");
        sbz(&c->out, "|");
        if (t->hassys) sbput(&c->out, t->sys.data, (size_t)t->sys.len); else sbz(&c->out, "<null>");
        sbz(&c->out, t->quirks ? "|false\n" : "|true\n");
        break;
    }
}

// The expected output, canonicalized the same way. Returns 0 if a string
// cannot be represented.
static int canon_expected(sb *b, jv *out, int dbles)
{
    sb chars = {0};
    int ok = 1;
    for (int i = 0; i < out->n; i++) {
        jv *t = out->items[i];
        char *ty = t->items[0]->s;
        if (!strcmp(ty, "Character")) {
            char *s = t->items[1]->s;
            size_t n = t->items[1]->slen;
            if (t->items[1]->lone) ok = 0;
            if (dbles) ok &= dbl(&s, &n);
            sbput(&chars, s, n);
            continue;
        }
        if (chars.n) { sbz(b, "Character|"); sbput(b, chars.d, chars.n); sbz(b, "\n"); chars.n = 0; }
        if (!strcmp(ty, "StartTag") || !strcmp(ty, "EndTag")) {
            kv a[300];
            int na = 0;
            jv *at = t->n > 2 ? t->items[2] : 0;
            if (at && at->type == J_OBJ) {
                for (int k = 0; k < at->n && na < 300; k++, na++) {
                    a[na].name = at->keys[k]; a[na].nl = strlen(at->keys[k]);
                    a[na].value = at->items[k]->s; a[na].vl = at->items[k]->slen;
                    if (dbles) { ok &= dbl(&a[na].name, &a[na].nl); ok &= dbl(&a[na].value, &a[na].vl); }
                }
            }
            int sc = t->n > 3 && t->items[3]->type == J_BOOL && t->items[3]->b;
            char *nm = t->items[1]->s;
            size_t nl = t->items[1]->slen;
            if (dbles) ok &= dbl(&nm, &nl);
            canon_tag(b, ty, nm, nl, a, na, sc);
        } else if (!strcmp(ty, "Comment")) {
            char *s = t->items[1]->s;
            size_t n = t->items[1]->slen;
            if (t->items[1]->lone) ok = 0;
            if (dbles) ok &= dbl(&s, &n);
            sbz(b, "Comment|"); sbput(b, s, n); sbz(b, "\n");
        } else if (!strcmp(ty, "ProcessingInstruction")) {
            sbz(b, "ProcessingInstruction|"); sbz(b, t->items[1]->s); sbz(b, "|"); sbz(b, t->items[2]->s); sbz(b, "\n");
        } else if (!strcmp(ty, "DOCTYPE")) {
            sbz(b, "DOCTYPE|");
            for (int k = 1; k <= 3; k++) {
                jv *x = t->items[k];
                if (x->type == J_NULL) sbz(b, "<null>");
                else {
                    char *s = x->s;
                    size_t n = x->slen;
                    if (dbles) ok &= dbl(&s, &n);
                    sbput(b, s, n);
                }
                sbz(b, "|");
            }
            sbz(b, t->items[4]->b ? "true\n" : "false\n");
        }
    }
    if (chars.n) { sbz(b, "Character|"); sbput(b, chars.d, chars.n); sbz(b, "\n"); }
    free(chars.d);
    return ok;
}

static char *readall(char const *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *d = malloc((size_t)n + 1);
    size_t got = fread(d, 1, (size_t)n, f);
    fclose(f);
    d[got] = 0;
    *len = got;
    return d;
}

static int namecmp(void const *a, void const *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int listdir(char const *dir, char const *suffix, char ***out)
{
    DIR *D = opendir(dir);
    if (!D) return 0;
    int n = 0, cap = 0;
    char **v = 0;
    struct dirent *e;
    while ((e = readdir(D))) {
        size_t l = strlen(e->d_name), sl = strlen(suffix);
        if (l < sl || strcmp(e->d_name + l - sl, suffix)) continue;
        if (n == cap) { cap = cap ? cap * 2 : 16; v = realloc(v, sizeof(char *) * (size_t)cap); }
        v[n++] = strdup(e->d_name);
    }
    closedir(D);
    qsort(v, (size_t)n, sizeof(char *), namecmp);
    *out = v;
    return n;
}

static void freelist(char **v, int n)
{
    for (int i = 0; i < n; i++) free(v[i]);
    free(v);
}

static int tok_pass, tok_total, tok_skip;

static void run_tokenizer(char const *root)
{
    char dir[1024];
    snprintf(dir, sizeof dir, "%s/tokenizer", root);
    char **files;
    int nf = listdir(dir, ".test", &files);
    gal_arena a = gal_newarena(1 << 20);
    gal_ctx *cx = gal_new(&a, 0);
    for (int f = 0; f < nf; f++) {
        char path[2048];
        snprintf(path, sizeof path, "%s/%s", dir, files[f]);
        size_t len;
        char *src = readall(path, &len);
        jr r = {src, src + len};
        jv *top = jparse(&r);
        jv *tests = jget(top, "tests");
        if (!tests) tests = jget(top, "xmlViolationTests");
        int pass = 0, total = 0, skip = 0;
        for (int i = 0; tests && i < tests->n; i++) {
            jv *t = tests->items[i];
            jv *in = jget(t, "input"), *out = jget(t, "output"), *st = jget(t, "initialStates");
            jv *last = jget(t, "lastStartTag"), *de = jget(t, "doubleEscaped");
            int dbles = de && de->b;
            if (!strcmp(files[f], "xmlViolation.test")) { skip++; continue; }   // infoset coercion
            char *input = in->s;
            size_t inlen = in->slen;
            int ok = !in->lone;
            if (dbles) ok &= dbl(&input, &inlen);
            sb want = {0};
            ok &= canon_expected(&want, out, dbles);
            int nstates = st ? st->n : 1;
            for (int k = 0; k < nstates; k++) {
                if (!ok) { skip++; continue; }
                char const *sn = st ? st->items[k]->s : "Data state";
                int state = GAL_TOK_DATA;
                if (!strcmp(sn, "PLAINTEXT state")) state = GAL_TOK_PLAINTEXT;
                else if (!strcmp(sn, "RCDATA state")) state = GAL_TOK_RCDATA;
                else if (!strcmp(sn, "RAWTEXT state")) state = GAL_TOK_RAWTEXT;
                else if (!strcmp(sn, "Script data state")) state = GAL_TOK_SCRIPT;
                else if (!strcmp(sn, "CDATA section state")) state = GAL_TOK_CDATA;
                gal_mark m = gal_save(&a);
                tokctx c = {{0}, {0}};
                gal_str ls = {"", 0};
                if (last && last->type == J_STR) { ls.data = last->s; ls.len = (ptrdiff_t)last->slen; }
                gal_str html = {input, (ptrdiff_t)inlen};
                gal_html_tokens(cx, &a, html, state, ls, ontoken, &c);
                flushchars(&c);
                gal_reset(&a, m);
                total++;
                int same = c.out.n == want.n && (!want.n || !memcmp(c.out.d, want.d, want.n));
                if (same) pass++;
                else if (verbose) {
                    jv *ds = jget(t, "description");
                    printf("FAIL %s: %s [%s]\n--- input\n%s\n--- want\n%s--- got\n%s\n", files[f],
                           ds ? ds->s : "?", sn, input, want.d ? want.d : "", c.out.d ? c.out.d : "");
                }
                free(c.out.d);
                free(c.chars.d);
            }
            free(want.d);
        }
        jfree(top);
        poolfree();
        printf("  tokenizer/%-28s %5d/%-5d%s", files[f], pass, total, skip ? "" : "\n");
        if (skip) printf("  (%d skipped)\n", skip);
        tok_pass += pass; tok_total += total; tok_skip += skip;
        free(src);
    }
    freelist(files, nf);
    gal_freechain(&a);
}

static int tree_pass, tree_total, tree_skip, tree_outdated, err_agree, err_total;

static void run_tree(char const *root)
{
    char dir[1024];
    snprintf(dir, sizeof dir, "%s/tree-construction", root);
    char **files;
    int nf = listdir(dir, ".dat", &files);
    gal_arena a = gal_newarena(1 << 20);
    gal_ctx *cx = gal_new(&a, 0);
    size_t dcap = 1 << 16;
    char *dump = malloc(dcap);
    for (int f = 0; f < nf; f++) {
        char path[2048];
        snprintf(path, sizeof path, "%s/%s", dir, files[f]);
        size_t len;
        char *src = readall(path, &len);
        int pass = 0, total = 0;
        char *p = src, *end = src + len;
        while (p < end) {
            // a test: "#data\n" ... up to "\n\n#data\n" or the end
            if (strncmp(p, "#data\n", 6)) { p++; continue; }
            char *body = p + 6;
            char *next = body;
            for (;;) {
                next = strstr(next, "\n\n#data\n");
                if (!next) { next = end; break; }
                break;
            }
            char *chunkend = next;
            // sections
            char *errs = strstr(body, "\n#errors\n");
            if (!errs || errs > chunkend) { p = next + (next < end ? 2 : 0); continue; }
            size_t datalen = (size_t)(errs - body);
            char *frag = strstr(errs, "\n#document-fragment\n");
            if (frag && frag > chunkend) frag = 0;
            char *doc = strstr(errs, "\n#document\n");
            if (!doc || doc > chunkend) { p = next + (next < end ? 2 : 0); continue; }
            // unmarked tests run in both modes, as the format asks
            int modes[2], nmodes = 0;
            char *son = strstr(errs, "\n#script-on\n"), *soff = strstr(errs, "\n#script-off\n");
            if (son && son < doc) modes[nmodes++] = 1;
            else if (soff && soff < doc) modes[nmodes++] = 0;
            else { modes[nmodes++] = 0; modes[nmodes++] = 1; }
            for (int mi = 0; mi < nmodes; mi++) {
            int scripting = modes[mi];
            char *want = doc + 11;
            size_t wantlen = (size_t)(chunkend - want);
            while (wantlen && want[wantlen-1] == '\n') wantlen--;
            gal_parseopts o;
            memset(&o, 0, sizeof o);
            o.scripting = scripting;
            gal_mark m = gal_save(&a);
            char ctxname[128] = {0};
            if (frag) {
                char *fl = frag + 20, *fe = strchr(fl, '\n');
                size_t n = (size_t)(fe - fl);
                if (n >= sizeof ctxname) n = sizeof ctxname - 1;
                memcpy(ctxname, fl, n);
            }
            gal_doc *d;
            if (frag) {
                char *nm = ctxname;
                o.context_ns = GAL_NS_HTML;
                if (!strncmp(nm, "svg ", 4)) { o.context_ns = GAL_NS_SVG; nm += 4; }
                else if (!strncmp(nm, "math ", 5)) { o.context_ns = GAL_NS_MATHML; nm += 5; }
                o.context.data = nm;
                o.context.len = (ptrdiff_t)strlen(nm);
            }
            d = gal_parse_ex(cx, &a, (gal_str){body, (ptrdiff_t)datalen}, &o);
            ptrdiff_t n = gal_dump_tree(d, dump, (ptrdiff_t)dcap);
            if ((size_t)n > dcap) {
                dcap = (size_t)n * 2;
                dump = realloc(dump, dcap);
                n = gal_dump_tree(d, dump, (ptrdiff_t)dcap);
            }
            while (n && dump[n-1] == '\n') n--;
            total++;
            {   // expected errors: lines of #errors (and #new-errors)
                int ne = 0;
                char *q = errs + 9, *stop = frag ? frag : doc;
                char *nn = strstr(errs, "\n#new-errors\n");
                char *son2 = strstr(errs, "\n#script-");
                if (son2 && son2 < stop) stop = son2;
                if (nn && nn < stop) stop = nn;
                for (char *x = q; x < stop; x++) if (*x == '\n') ne++;
                if (stop > q && stop[-1] != '\n') ne++;
                if (nn && nn < doc) {
                    char *x = nn + 13, *st2 = frag ? frag : doc;
                    if (son2 && son2 > nn && son2 < st2) st2 = son2;
                    for (; x < st2; x++) if (*x == '\n') ne++;
                    if (st2 > nn + 13 && st2[-1] != '\n') ne++;
                }
                err_total++;
                if (ne == d->nerrors) err_agree++;
            }
            // The current spec tokenizes <?target ...> as a processing
            // instruction; these tests predate that and expect a comment.
            int outdated = datalen >= 2 && !strncmp(body, "<?", 2) && strstr(want, "<!-- ?") &&
                           strstr(want, "<!-- ?") < want + wantlen;
            if ((size_t)n == wantlen && !memcmp(dump, want, wantlen)) pass++;
            else if (outdated) tree_outdated++;
            else if (verbose) {
                printf("FAIL %s%s%s%s\n--- data\n%.*s\n--- want\n%.*s\n--- got\n%.*s\n\n", files[f],
                       frag ? " fragment " : "", ctxname, scripting ? " (scripting)" : "", (int)datalen, body, (int)wantlen, want, (int)n, dump);
            }
            gal_reset(&a, m);
            }
            p = next + (next < end ? 2 : 0);
        }
        printf("  tree/%-33s %5d/%d\n", files[f], pass, total);
        tree_pass += pass; tree_total += total;
        free(src);
    }
    free(dump);
    freelist(files, nf);
    gal_freechain(&a);
}

int main(int argc, char **argv)
{
    char const *root = "vendor/html5lib-tests";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) verbose = 1;
        else root = argv[i];
    }
    run_tokenizer(root);
    run_tree(root);
    printf("html5lib tokenizer: %d/%d passed (%.2f%%), %d skipped\n", tok_pass, tok_total,
           tok_total ? 100.0 * tok_pass / tok_total : 0.0, tok_skip);
    printf("html5lib tree-construction: %d/%d passed (%.2f%%), %d skipped, %d outdated by the "
           "processing instruction change\n", tree_pass, tree_total,
           tree_total ? 100.0 * tree_pass / tree_total : 0.0, tree_skip, tree_outdated);
    printf("html5lib tree-construction parse error counts agree (informational): %d/%d\n", err_agree, err_total);
    return tok_pass == tok_total && tree_pass + tree_outdated == tree_total ? 0 : 1;
}
