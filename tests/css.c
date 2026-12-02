// css-parsing-tests runner: tokenizer, rule and declaration parsing, An+B,
// and Color 4 values, against vendor/css-parsing-tests (SimonSapin).
//
//     css [dir]      (default vendor/css-parsing-tests)
//
// Prints pass/total per file and overall; with -v, every failure.
#ifndef GALLEY_NO_IMPL
#define GALLEY_IMPLEMENTATION
#endif
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

// ---- a small JSON reader --------------------------------------------------

enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR };
typedef struct J J;
struct J {
    int type;
    double num;
    char *str; long len;      // strings (UTF-8, may contain NUL)
    J **v; int n, cap;         // arrays
};

// JSON values live in an arena, freed at the end.
static gal_arena jar;
static void *jalloc(size_t n) { void *p = gal_alloc(&jar, (ptrdiff_t)n, 16); if (!p) exit(3); return p; }
static J *jnew(int type) { J *j = jalloc(sizeof(J)); j->type = type; return j; }
static void jpush(J *a, J *x)
{
    if (a->n == a->cap) {
        int nc = a->cap ? a->cap * 2 : 8;
        J **v = jalloc(sizeof(J *) * nc);
        if (a->n) memcpy(v, a->v, sizeof(J *) * a->n);
        a->v = v;
        a->cap = nc;
    }
    a->v[a->n++] = x;
}
static J *jstr(char const *s, long n) { J *j = jnew(J_STR); j->str = jalloc(n + 1); memcpy(j->str, s, n); j->str[n] = 0; j->len = n; return j; }
static J *jstrz(char const *s) { return jstr(s, (long)strlen(s)); }
static J *jnum(double v) { J *j = jnew(J_NUM); j->num = v; return j; }

static char const *jp;
static void jws(void) { while (*jp == ' ' || *jp == '\n' || *jp == '\t' || *jp == '\r') jp++; }
static int utf8enc(unsigned cp, char *o)
{
    if (cp < 0x80) { o[0] = cp; return 1; }
    if (cp < 0x800) { o[0] = 0xc0 | cp >> 6; o[1] = 0x80 | (cp & 63); return 2; }
    if (cp < 0x10000) { o[0] = 0xe0 | cp >> 12; o[1] = 0x80 | (cp >> 6 & 63); o[2] = 0x80 | (cp & 63); return 3; }
    o[0] = 0xf0 | cp >> 18; o[1] = 0x80 | (cp >> 12 & 63); o[2] = 0x80 | (cp >> 6 & 63); o[3] = 0x80 | (cp & 63); return 4;
}
static J *jparse(void)
{
    jws();
    if (*jp == '[') {
        jp++;
        J *a = jnew(J_ARR);
        jws();
        if (*jp == ']') { jp++; return a; }
        for (;;) {
            jpush(a, jparse());
            jws();
            if (*jp == ',') { jp++; continue; }
            if (*jp == ']') { jp++; return a; }
            fprintf(stderr, "json: bad array near %.20s\n", jp); exit(2);
        }
    }
    if (*jp == '"') {
        jp++;
        char *buf = jalloc(strlen(jp) + 8);
        long n = 0;
        while (*jp != '"') {
            if (*jp == '\\') {
                jp++;
                char c = *jp++;
                switch (c) {
                case 'n': buf[n++] = '\n'; break;
                case 't': buf[n++] = '\t'; break;
                case 'r': buf[n++] = '\r'; break;
                case 'f': buf[n++] = '\f'; break;
                case 'b': buf[n++] = '\b'; break;
                case 'u': {
                    unsigned cp = (unsigned)strtoul((char[]){jp[0], jp[1], jp[2], jp[3], 0}, 0, 16);
                    jp += 4;
                    if (cp >= 0xd800 && cp < 0xdc00 && jp[0] == '\\' && jp[1] == 'u') {
                        unsigned lo = (unsigned)strtoul((char[]){jp[2], jp[3], jp[4], jp[5], 0}, 0, 16);
                        jp += 6;
                        cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                    }
                    n += utf8enc(cp, buf + n);
                    break;
                }
                default: buf[n++] = c;
                }
            } else buf[n++] = *jp++;
        }
        jp++;
        J *s = jstr(buf, n);
        return s;
    }
    if (!strncmp(jp, "null", 4)) { jp += 4; return jnew(J_NULL); }
    if (!strncmp(jp, "true", 4)) { jp += 4; J *b = jnew(J_BOOL); b->num = 1; return b; }
    if (!strncmp(jp, "false", 5)) { jp += 5; return jnew(J_BOOL); }
    char *e;
    double v = strtod(jp, &e);
    if (e == jp) { fprintf(stderr, "json: bad value near %.20s\n", jp); exit(2); }
    jp = e;
    return jnum(v);
}

static int colormode;
// Strings equal with numbers within a tolerance (color serializations).
static int strnear(J *a, J *b)
{
    char const *x = a->str, *y = b->str;
    while (*x && *y) {
        if ((*x >= '0' && *x <= '9') || ((*x == '-' || *x == '.') && ((x[1] >= '0' && x[1] <= '9') || x[1] == '.'))) {
            char *ex, *ey;
            double u = strtod(x, &ex), v = strtod(y, &ey);
            if (ey == y || fabs(u - v) > 0.02 * fmax(1, fabs(v) / 100)) return 0;
            x = ex; y = ey;
            continue;
        }
        if (*x++ != *y++) return 0;
    }
    return !*x && !*y;
}
static int jeq(J *a, J *b)
{
    if (colormode && a->type == J_STR && b->type == J_STR) return strnear(a, b);
    if (a->type != b->type) return 0;
    switch (a->type) {
    case J_NULL: return 1;
    case J_BOOL: return a->num == b->num;
    case J_NUM: return fabs(a->num - b->num) <= 1e-6 * fmax(1, fabs(b->num));
    case J_STR: return a->len == b->len && !memcmp(a->str, b->str, a->len);
    case J_ARR:
        if (a->n != b->n) return 0;
        for (int i = 0; i < a->n; i++) if (!jeq(a->v[i], b->v[i])) return 0;
        return 1;
    }
    return 0;
}

static void jprint(FILE *f, J *j)
{
    switch (j->type) {
    case J_NULL: fprintf(f, "null"); break;
    case J_BOOL: fprintf(f, j->num ? "true" : "false"); break;
    case J_NUM: fprintf(f, "%g", j->num); break;
    case J_STR:
        fputc('"', f);
        for (long i = 0; i < j->len; i++) {
            unsigned char c = j->str[i];
            if (c == '"' || c == '\\') fprintf(f, "\\%c", c);
            else if (c < 0x20) fprintf(f, "\\u%04x", c);
            else fputc(c, f);
        }
        fputc('"', f);
        break;
    case J_ARR:
        fputc('[', f);
        for (int i = 0; i < j->n; i++) { if (i) fputs(", ", f); jprint(f, j->v[i]); }
        fputc(']', f);
        break;
    }
}

// ---- conversion of galley's output ----------------------------------------

static gal_ctx *cx;
static gal_arena arena;

static J *jgs(gal_str s) { return jstr(s.data, (long)s.len); }
static J *jpair(char const *a, J *b) { J *r = jnew(J_ARR); jpush(r, jstrz(a)); jpush(r, b); return r; }

// Component values [beg, end) into array a.
static void convvals(gal_ctoks *ts, int beg, int end, J *a);

static J *convone(gal_ctoks *ts, int *pi, int end)
{
    gal_ctok *k = &ts->t[*pi];
    gal_str rep = {ts->src.data + k->pos, k->len};
    J *r = 0;
    int i = *pi;
    switch (k->type) {
    case GAL_T_IDENT: r = jpair("ident", jgs(k->s)); break;
    case GAL_T_ATKEYWORD: r = jpair("at-keyword", jgs(k->s)); break;
    case GAL_T_HASH: r = jpair("hash", jgs(k->s)); jpush(r, jstrz(k->flags & GAL_TF_ID ? "id" : "unrestricted")); break;
    case GAL_T_STRING: r = jpair("string", jgs(k->s)); break;
    case GAL_T_BADSTRING: r = jpair("error", jstrz("bad-string")); break;
    case GAL_T_URL: r = jpair("url", jgs(k->s)); break;
    case GAL_T_BADURL: r = jpair("error", jstrz("bad-url")); break;
    case GAL_T_DELIM: r = jgs(k->s); break;
    case GAL_T_NUMBER: case GAL_T_PERCENTAGE: case GAL_T_DIMENSION: {
        r = jnew(J_ARR);
        jpush(r, jstrz(k->type == GAL_T_NUMBER ? "number" : k->type == GAL_T_PERCENTAGE ? "percentage" : "dimension"));
        gal_str num = rep;
        if (k->type == GAL_T_PERCENTAGE) num.len--;
        if (k->type == GAL_T_DIMENSION) {
            // representation is the number part: the source up to the unit
            long n = 0;
            const char *s = num.data;
            if (s[n] == '+' || s[n] == '-') n++;
            while (n < num.len && s[n] >= '0' && s[n] <= '9') n++;
            if (n + 1 < num.len && s[n] == '.' && s[n+1] >= '0' && s[n+1] <= '9') { n++; while (n < num.len && s[n] >= '0' && s[n] <= '9') n++; }
            if (n < num.len && (s[n] | 32) == 'e') {
                long m = n + 1;
                if (m < num.len && (s[m] == '+' || s[m] == '-')) m++;
                if (m < num.len && s[m] >= '0' && s[m] <= '9') { while (m < num.len && s[m] >= '0' && s[m] <= '9') m++; n = m; }
            }
            num.len = n;
        }
        jpush(r, jgs(num));
        jpush(r, jnum(k->num));
        jpush(r, jstrz(k->flags & GAL_TF_INTEGER ? "integer" : "number"));
        if (k->type == GAL_T_DIMENSION) jpush(r, jgs(k->s));
        break;
    }
    case GAL_T_URANGE: r = jnew(J_ARR); jpush(r, jstrz("unicode-range")); jpush(r, jnum(k->num)); jpush(r, jnum(k->match)); break;
    case GAL_T_WS: r = jstrz(" "); break;
    case GAL_T_CDO: r = jstrz("<!--"); break;
    case GAL_T_CDC: r = jstrz("-->"); break;
    case GAL_T_COLON: r = jstrz(":"); break;
    case GAL_T_SEMICOLON: r = jstrz(";"); break;
    case GAL_T_COMMA: r = jstrz(","); break;
    case GAL_T_INCLUDES: r = jstrz("~="); break;
    case GAL_T_DASHMATCH: r = jstrz("|="); break;
    case GAL_T_PREFIX: r = jstrz("^="); break;
    case GAL_T_SUFFIX: r = jstrz("$="); break;
    case GAL_T_SUBSTRING: r = jstrz("*="); break;
    case GAL_T_COLUMN: r = jstrz("||"); break;
    case GAL_T_RBRACE: case GAL_T_RBRACKET: case GAL_T_RPAREN: {
        char const *c = k->type == GAL_T_RBRACE ? "}" : k->type == GAL_T_RBRACKET ? "]" : ")";
        r = (k->flags & GAL_TF_UNMATCHED) ? jpair("error", jstrz(c)) : jstrz(c);
        break;
    }
    case GAL_T_LBRACE: case GAL_T_LBRACKET: case GAL_T_LPAREN: case GAL_T_FUNCTION: {
        r = jnew(J_ARR);
        if (k->type == GAL_T_FUNCTION) { jpush(r, jstrz("function")); jpush(r, jgs(k->s)); }
        else jpush(r, jstrz(k->type == GAL_T_LBRACE ? "{}" : k->type == GAL_T_LBRACKET ? "[]" : "()"));
        int m = k->match;
        int inner_end = m < end ? m : end;
        convvals(ts, i + 1, inner_end, r);
        *pi = (m < end && ts->t[m].type != GAL_T_EOF) ? m + 1 : end;
        return r;
    }
    default: r = jstrz("?"); break;
    }
    *pi = i + 1;
    return r;
}

static void convvals(gal_ctoks *ts, int beg, int end, J *a)
{
    int i = beg;
    while (i < end && ts->t[i].type != GAL_T_EOF) {
        gal_ctok *k = &ts->t[i];
        int eofstr = (k->type == GAL_T_STRING || k->type == GAL_T_URL) && (k->flags & GAL_TF_EOF);
        jpush(a, convone(ts, &i, end));
        if (eofstr) jpush(a, jpair("error", jstrz(k->type == GAL_T_STRING ? "eof-in-string" : "eof-in-url")));
    }
}

static J *convnode(gal_ctoks *ts, gal_cssnode *c)
{
    J *r = jnew(J_ARR);
    switch (c->kind) {
    case GAL_CN_ERROR: jpush(r, jstrz("error")); jpush(r, jgs(c->name)); break;
    case GAL_CN_DECL: {
        jpush(r, jstrz("declaration")); jpush(r, jgs(c->name));
        J *v = jnew(J_ARR); convvals(ts, c->pre, c->pre + c->npre, v); jpush(r, v);
        J *b = jnew(J_BOOL); b->num = c->important; jpush(r, b);
        break;
    }
    case GAL_CN_AT: {
        jpush(r, jstrz("at-rule")); jpush(r, jgs(c->name));
        J *v = jnew(J_ARR); convvals(ts, c->pre, c->pre + c->npre, v); jpush(r, v);
        if (c->hasblock) { J *b = jnew(J_ARR); convvals(ts, c->blk, c->blk + c->nblk, b); jpush(r, b); }
        else jpush(r, jnew(J_NULL));
        break;
    }
    case GAL_CN_QUALIFIED: {
        jpush(r, jstrz("qualified rule"));
        J *v = jnew(J_ARR); convvals(ts, c->pre, c->pre + c->npre, v); jpush(r, v);
        J *b = jnew(J_ARR); convvals(ts, c->blk, c->blk + c->nblk, b); jpush(r, b);
        break;
    }
    }
    return r;
}

static J *run_parse(char const *in, long n, int what, int list)
{
    gal_str s = {in, n};
    gal_ctoks *ts = gal_css_tokenize(cx, &arena, s, 1);
    gal_cssnode *v;
    int nv = gal_css_parse(cx, &arena, ts, 0, ts->n - 1, what, &v);
    if (!list) return convnode(ts, &v[0]);
    J *a = jnew(J_ARR);
    for (int i = 0; i < nv; i++) jpush(a, convnode(ts, &v[i]));
    return a;
}

// Color tests: a hook filled in by the style section once colors exist.
J *colortest(char const *in, long n);

static int verbose;

static void runfile(char const *dir, char const *name, int *tp, int *tt)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { printf("%-28s missing\n", name); return; }
    fseek(f, 0, SEEK_END); long len = ftell(f); fseek(f, 0, SEEK_SET);
    char *buf = malloc(len + 1); fread(buf, 1, len, f); buf[len] = 0; fclose(f);
    jp = buf;
    J *all = jparse();
    int pass = 0, total = 0;
    for (int i = 0; i + 1 < all->n; i += 2) {
        J *in = all->v[i], *want = all->v[i+1];
        if (in->type != J_STR) continue;   // stylesheet_bytes: objects (not run)
        J *got = 0;
        if (!strcmp(name, "component_value_list.json")) {
            gal_str s = {in->str, in->len};
            gal_ctoks *ts = gal_css_tokenize(cx, &arena, s, 1);
            got = jnew(J_ARR);
            convvals(ts, 0, ts->n - 1, got);
        } else if (!strcmp(name, "one_component_value.json")) {
            gal_str s = {in->str, in->len};
            gal_ctoks *ts = gal_css_tokenize(cx, &arena, s, 1);
            int k = 0;
            while (k < ts->n - 1 && ts->t[k].type == GAL_T_WS) k++;
            if (k == ts->n - 1) got = jpair("error", jstrz("empty"));
            else {
                int e = ts->n - 1;
                got = convone(ts, &k, e);
                while (k < e && ts->t[k].type == GAL_T_WS) k++;
                if (k < e) got = jpair("error", jstrz("extra-input"));
            }
        } else if (!strcmp(name, "declaration_list.json")) got = run_parse(in->str, in->len, GAL_CP_DECLS, 1);
        else if (!strcmp(name, "blocks_contents.json")) got = run_parse(in->str, in->len, GAL_CP_BLOCK, 1);
        else if (!strcmp(name, "one_declaration.json")) got = run_parse(in->str, in->len, GAL_CP_DECL, 0);
        else if (!strcmp(name, "one_rule.json")) got = run_parse(in->str, in->len, GAL_CP_RULE, 0);
        else if (!strcmp(name, "rule_list.json")) got = run_parse(in->str, in->len, GAL_CP_RULES, 1);
        else if (!strcmp(name, "stylesheet.json")) got = run_parse(in->str, in->len, GAL_CP_STYLESHEET, 1);
        else if (!strcmp(name, "An+B.json")) {
            gal_str s = {in->str, in->len};
            gal_ctoks *ts = gal_css_tokenize(cx, &arena, s, 0);
            int a, b;
            if (gal_css_anb(ts, 0, ts->n - 1, &a, &b)) { got = jnew(J_ARR); jpush(got, jnum(a)); jpush(got, jnum(b)); }
            else got = jnew(J_NULL);
        } else if (!strncmp(name, "color_", 6)) {
            colormode = 1;
            got = colortest(in->str, in->len);
        }
        if (!got) continue;
        total++;
        int eq = jeq(got, want);
        colormode = 0;
        if (eq) pass++;
        else if (verbose) {
            printf("FAIL %s: ", name); jprint(stdout, in); printf("\n  want: "); jprint(stdout, want);
            printf("\n  got:  "); jprint(stdout, got); printf("\n");
        }
    }
    printf("%-28s %4d / %4d\n", name, pass, total);
    *tp += pass; *tt += total;
    free(buf);
}

int main(int argc, char **argv)
{
    char const *dir = "vendor/css-parsing-tests";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) verbose = 1;
        else dir = argv[i];
    }
    arena = gal_newarena(1 << 20);
    jar = gal_newarena(1 << 22);
    cx = gal_new(&arena, 0);
    static char const *files[] = {
        "component_value_list.json", "one_component_value.json", "declaration_list.json",
        "blocks_contents.json", "one_declaration.json", "one_rule.json", "rule_list.json",
        "stylesheet.json", "An+B.json",
        "color_hexadecimal_3.json", "color_hexadecimal_4.json", "color_keywords_3.json",
        "color_keywords_4.json", "color_hsl_3.json", "color_hsl_4.json", "color_hwb_4.json",
        "color_lab_4.json", "color_lch_4.json", "color_oklab_4.json", "color_oklch_4.json",
        "color_function_4.json", "color_functions_5.json",
    };
    int tp = 0, tt = 0;
    for (unsigned i = 0; i < sizeof files / sizeof *files; i++) runfile(dir, files[i], &tp, &tt);
    printf("css-parsing-tests: %d / %d (%.1f%%)\n", tp, tt, tt ? 100.0 * tp / tt : 0);
    gal_freechain(&arena);
    gal_freechain(&jar);
    return tp == tt ? 0 : 1;
}

// Colors: the serialization, or null when invalid; light-dark() gives
// the pair [light, dark].
static J *color1(char const *in, long n, int dark)
{
    char buf[256];
    ptrdiff_t ns = 0;
    gal_color c;
    gal_str s = {in, n};
    if (!gal_parse_color(cx, s, dark, &c, buf, sizeof buf, &ns)) return jnew(J_NULL);
    return jstr(buf, ns < (ptrdiff_t)sizeof buf ? ns : (long)sizeof buf);
}
J *colortest(char const *in, long n)
{
    if (n >= 11 && !strncmp(in, "light-dark(", 11)) {
        J *a = jnew(J_ARR);
        jpush(a, color1(in, n, 0));
        jpush(a, color1(in, n, 1));
        return a;
    }
    return color1(in, n, 0);
}
