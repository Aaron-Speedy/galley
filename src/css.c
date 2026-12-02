// ----------------------------------------------------------------------
// CSS syntax: tokenizer
// ----------------------------------------------------------------------

typedef struct {
    gal_t    *t;
    u8 const *s;
    iz        n, i;
    b32       urange;
    gal_ctok *tok;  i32 ntok, ctok;
} gal_ctz;

static b32 gal_cnl_(i32 c) { return c == '\n'; }   // input is preprocessed
static b32 gal_cws_(i32 c) { return c == ' ' || c == '\t' || c == '\n'; }
static b32 gal_cnamestart_(i32 c) { return gal_isalpha_(c) || c == '_' || c >= 0x80; }
static b32 gal_cname_(i32 c) { return gal_cnamestart_(c) || gal_isdigit_(c) || c == '-'; }

static i32 gal_cat_(gal_ctz *z, iz k) { return z->i + k < z->n ? z->s[z->i + k] : -1; }

// Two code points starting at offset k are a valid escape.
static b32 gal_cvalidesc_(gal_ctz *z, iz k)
{
    return gal_cat_(z, k) == '\\' && gal_cat_(z, k + 1) != '\n' && gal_cat_(z, k + 1) != -1;
}
static b32 gal_cvalidesc2_(gal_ctz *z, iz k)   // a backslash at EOF still starts an ident (U+FFFD)
{
    return gal_cat_(z, k) == '\\' && gal_cat_(z, k + 1) != '\n';
}

// Three code points at offset k would start an ident sequence.
static b32 gal_cstartsident_(gal_ctz *z, iz k)
{
    i32 c = gal_cat_(z, k);
    if (c == '-') {
        i32 d = gal_cat_(z, k + 1);
        return gal_cnamestart_(d) || d == '-' || gal_cvalidesc_(z, k + 1);
    }
    if (gal_cnamestart_(c)) return 1;
    return gal_cvalidesc_(z, k);
}

// Three code points at offset k would start a number.
static b32 gal_cstartsnum_(gal_ctz *z, iz k)
{
    i32 c = gal_cat_(z, k);
    if (c == '+' || c == '-') {
        i32 d = gal_cat_(z, k + 1);
        if (gal_isdigit_(d)) return 1;
        return d == '.' && gal_isdigit_(gal_cat_(z, k + 2));
    }
    if (c == '.') return gal_isdigit_(gal_cat_(z, k + 1));
    return gal_isdigit_(c);
}

// Consume an escape (the backslash already consumed); append its UTF-8.
static void gal_cescape_(gal_ctz *z, gal_buf *b)
{
    char u[4];
    if (z->i >= z->n) { gal_bput_(z->t, b, u, gal_utf8enc_(0xfffd, u)); return; }
    i32 c = z->s[z->i];
    if (gal_ishex_(c)) {
        u32 v = 0;
        i32 k = 0;
        while (k < 6 && z->i < z->n && gal_ishex_(z->s[z->i])) {
            v = v * 16 + (u32)gal_hexval_(z->s[z->i]);
            z->i++;
            k++;
        }
        if (z->i < z->n && gal_cws_(z->s[z->i])) z->i++;
        if (v == 0 || (v >= 0xd800 && v <= 0xdfff) || v > 0x10ffff) v = 0xfffd;
        gal_bput_(z->t, b, u, gal_utf8enc_((i32)v, u));
        return;
    }
    // any other code point stands for itself (copy its UTF-8 bytes)
    iz j = z->i;
    gal_utf8_(z->s, z->n, &j);
    gal_bput_(z->t, b, (char const *)z->s + z->i, j - z->i);
    z->i = j;
}

// Consume an ident sequence. The common case (no escapes) points into the
// source; with escapes the value is built in the arena.
static gal_str gal_cname_seq_(gal_ctz *z)
{
    iz beg = z->i;
    while (z->i < z->n && gal_cname_(z->s[z->i])) z->i++;
    gal_str r = {(char const *)z->s + beg, z->i - beg};
    if (!gal_cvalidesc2_(z, 0)) return r;
    gal_buf b = {0, 0, 0};
    gal_bput_(z->t, &b, r.data, r.len);
    for (;;) {
        if (z->i < z->n && gal_cname_(z->s[z->i])) {
            iz k = z->i;
            while (z->i < z->n && gal_cname_(z->s[z->i])) z->i++;
            gal_bput_(z->t, &b, (char const *)z->s + k, z->i - k);
        } else if (gal_cvalidesc2_(z, 0)) {
            z->i++;
            gal_cescape_(z, &b);
        } else break;
    }
    r.data = b.data ? b.data : "";
    r.len = b.len;
    return r;
}

// Decimal text to a double, correctly for the digits CSS uses (up to 19
// significant digits are kept; powers of ten are exact up to 1e22).
static f64 gal_pow10_(i32 e)
{
    f64 r = 1, p = 10;
    u32 k = (u32)(e < 0 ? -e : e);
    if (k > 400) k = 400;
    while (k) { if (k & 1) r *= p; p *= p; k >>= 1; }
    return e < 0 ? 1 / r : r;
}

// Parse a number at s (sign, digits, fraction, exponent); returns the
// length consumed; *integer is set when it has no fraction or exponent.
static iz gal_numparse_(u8 const *s, iz n, f64 *out, b32 *integer)
{
    iz i = 0;
    f64 sign = 1;
    u64 mant = 0;
    i32 exp10 = 0, ndig = 0;
    *integer = 1;
    if (i < n && (s[i] == '+' || s[i] == '-')) { if (s[i] == '-') sign = -1; i++; }
    while (i < n && gal_isdigit_(s[i])) {
        if (ndig < 19) { mant = mant * 10 + (u64)(s[i] - '0'); if (mant) ndig++; }
        else exp10++;
        i++;
    }
    if (i + 1 < n && s[i] == '.' && gal_isdigit_(s[i+1])) {
        *integer = 0;
        i++;
        while (i < n && gal_isdigit_(s[i])) {
            if (ndig < 19) { mant = mant * 10 + (u64)(s[i] - '0'); if (mant) ndig++; exp10--; }
            i++;
        }
    }
    if (i < n && (s[i] | 32) == 'e') {
        iz k = i + 1;
        i32 es = 1;
        if (k < n && (s[k] == '+' || s[k] == '-')) { if (s[k] == '-') es = -1; k++; }
        if (k < n && gal_isdigit_(s[k])) {
            *integer = 0;
            i32 e = 0;
            while (k < n && gal_isdigit_(s[k])) { if (e < 100000) e = e * 10 + (s[k] - '0'); k++; }
            exp10 += es * e;
            i = k;
        }
    }
    f64 v = (f64)mant;
    if (exp10 < 0 && exp10 >= -22) v /= gal_pow10_(-exp10);
    else if (exp10) v *= gal_pow10_(exp10);
    *out = sign * v;
    return i;
}

static gal_ctok *gal_ctpush_(gal_ctz *z, i32 type, iz pos)
{
    gal_ctok *k = PUSH(z->t, z->tok, z->ntok, z->ctok);
    k->type = (u8)type;
    k->pos = (i32)pos;
    return k;
}

static void gal_cnumeric_(gal_ctz *z, iz pos)
{
    f64 v;
    b32 integer;
    iz len = gal_numparse_(z->s + z->i, z->n - z->i, &v, &integer);
    z->i += len;
    gal_ctok *k;
    if (gal_cstartsident_(z, 0)) {
        gal_str unit = gal_cname_seq_(z);
        k = gal_ctpush_(z, GAL_T_DIMENSION, pos);
        k->s = unit;
    } else if (gal_cat_(z, 0) == '%') {
        z->i++;
        k = gal_ctpush_(z, GAL_T_PERCENTAGE, pos);
    } else {
        k = gal_ctpush_(z, GAL_T_NUMBER, pos);
    }
    k->num = v;
    if (integer) k->flags |= GAL_TF_INTEGER;
}

static void gal_cstring_(gal_ctz *z, iz pos, i32 q)
{
    iz beg = z->i;
    gal_buf b = {0, 0, 0};
    b32 copied = 0;
    i32 type = GAL_T_STRING;
    u8 flags = 0;
    for (;;) {
        if (z->i >= z->n) { flags |= GAL_TF_EOF; break; }
        i32 c = z->s[z->i];
        if (c == q) { z->i++; break; }
        if (c == '\n') { type = GAL_T_BADSTRING; break; }
        if (c == '\\') {
            if (!copied) { gal_bput_(z->t, &b, (char const *)z->s + beg, z->i - beg); copied = 1; }
            z->i++;
            if (z->i >= z->n) continue;
            if (z->s[z->i] == '\n') { z->i++; continue; }
            gal_cescape_(z, &b);
            continue;
        }
        if (copied) gal_bputc_(z->t, &b, (char)c);
        z->i++;
    }
    gal_ctok *k = gal_ctpush_(z, type, pos);
    k->flags = flags;
    if (copied) { k->s.data = b.data ? b.data : ""; k->s.len = b.len; }
    else {
        k->s.data = (char const *)z->s + beg;
        k->s.len = z->i - beg - (z->i > beg && !(flags & GAL_TF_EOF) && type == GAL_T_STRING ? 1 : 0);
    }
}

// The remnants of a bad url: up to and including ')' or EOF.
static void gal_cbadurl_(gal_ctz *z)
{
    while (z->i < z->n) {
        i32 c = z->s[z->i];
        if (c == ')') { z->i++; return; }
        if (gal_cvalidesc_(z, 0)) { z->i += 2; continue; }
        z->i++;
    }
}

static void gal_curl_(gal_ctz *z, iz pos)
{
    while (z->i < z->n && gal_cws_(z->s[z->i])) z->i++;
    gal_buf b = {0, 0, 0};
    u8 flags = 0;
    for (;;) {
        if (z->i >= z->n) { flags |= GAL_TF_EOF; break; }
        i32 c = z->s[z->i];
        if (c == ')') { z->i++; break; }
        if (gal_cws_(c)) {
            while (z->i < z->n && gal_cws_(z->s[z->i])) z->i++;
            if (z->i >= z->n) { flags |= GAL_TF_EOF; break; }
            if (z->s[z->i] == ')') { z->i++; break; }
            gal_cbadurl_(z);
            gal_ctpush_(z, GAL_T_BADURL, pos);
            return;
        }
        if (c == '"' || c == '\'' || c == '(' || (c <= 8) || c == 0x0b || (c >= 0x0e && c <= 0x1f) || c == 0x7f) {
            gal_cbadurl_(z);
            gal_ctpush_(z, GAL_T_BADURL, pos);
            return;
        }
        if (c == '\\') {
            if (gal_cvalidesc2_(z, 0)) { z->i++; gal_cescape_(z, &b); continue; }
            gal_cbadurl_(z);
            gal_ctpush_(z, GAL_T_BADURL, pos);
            return;
        }
        gal_bputc_(z->t, &b, (char)c);
        z->i++;
    }
    gal_ctok *k = gal_ctpush_(z, GAL_T_URL, pos);
    k->flags = flags;
    k->s.data = b.data ? b.data : "";
    k->s.len = b.len;
}

static void gal_cidentlike_(gal_ctz *z, iz pos)
{
    gal_str name = gal_cname_seq_(z);
    if (gal_cat_(z, 0) == '(') {
        z->i++;
        if (gal_strieq_(name, S("url"))) {
            // up to two whitespace code points may precede a quote
            iz k = 0;
            while (gal_cws_(gal_cat_(z, k)) && gal_cws_(gal_cat_(z, k + 1))) k++;
            i32 c = gal_cat_(z, k), d = gal_cat_(z, k + 1);
            if (c == '"' || c == '\'' || (gal_cws_(c) && (d == '"' || d == '\''))) {
                z->i += k;
            } else {
                gal_curl_(z, pos);
                return;
            }
        }
        gal_ctok *t = gal_ctpush_(z, GAL_T_FUNCTION, pos);
        t->s = name;
        return;
    }
    gal_ctok *t = gal_ctpush_(z, GAL_T_IDENT, pos);
    t->s = name;
}

// unicode-range (2014 syntax): u+ followed by hex digits and ?s, or a
// range of hex digits.
static b32 gal_curange_(gal_ctz *z, iz pos)
{
    i32 c = gal_cat_(z, 2);
    if (!(gal_ishex_(c) || c == '?')) return 0;
    z->i += 2;
    u32 lo = 0, hi = 0;
    i32 k = 0;
    while (k < 6 && z->i < z->n && gal_ishex_(z->s[z->i])) {
        lo = lo * 16 + (u32)gal_hexval_(z->s[z->i]); z->i++; k++;
    }
    hi = lo;
    if (k < 6 && z->i < z->n && z->s[z->i] == '?') {
        while (k < 6 && z->i < z->n && z->s[z->i] == '?') { lo = lo * 16; hi = hi * 16 + 15; z->i++; k++; }
    } else if (gal_cat_(z, 0) == '-' && gal_ishex_(gal_cat_(z, 1))) {
        z->i++;
        hi = 0;
        k = 0;
        while (k < 6 && z->i < z->n && gal_ishex_(z->s[z->i])) {
            hi = hi * 16 + (u32)gal_hexval_(z->s[z->i]); z->i++; k++;
        }
    }
    gal_ctok *t = gal_ctpush_(z, GAL_T_URANGE, pos);
    if (hi > 0x10ffff && lo <= 0x10ffff) hi = hi;   // as written; consumers clamp
    t->num = lo;
    t->match = (i32)(hi > 0x7fffffff ? 0x7fffffff : hi);
    return 1;
}

// Preprocess: CR LF, CR and FF to LF, NUL to U+FFFD, invalid UTF-8 to
// U+FFFD. Returns the input when it needs none of that.
static gal_str gal_cpre_(gal_t *t, gal_str in)
{
    u8 const *s = (u8 const *)in.data;
    iz n = in.len, i = 0;
    while (i < n) {
        u8 c = s[i];
        if (c == '\r' || c == '\f' || c == 0) break;
        if (c >= 0x80) {
            iz j = i;
            if (gal_utf8_(s, n, &j) == 0xfffd && !(j - i == 3 && s[i] == 0xef)) break;
            i = j;
            continue;
        }
        i++;
    }
    if (i == n) return in;
    gal_buf b = {0, 0, 0};
    GROW(t, b.data, b.cap, n + 16);
    gal_bput_(t, &b, (char const *)s, i);
    char u[4];
    while (i < n) {
        u8 c = s[i];
        if (c == '\r') { gal_bputc_(t, &b, '\n'); i += (i + 1 < n && s[i+1] == '\n') ? 2 : 1; continue; }
        if (c == '\f') { gal_bputc_(t, &b, '\n'); i++; continue; }
        if (c == 0) { gal_bput_(t, &b, u, gal_utf8enc_(0xfffd, u)); i++; continue; }
        if (c >= 0x80) {
            iz j = i;
            i32 cp = gal_utf8_(s, n, &j);
            gal_bput_(t, &b, u, gal_utf8enc_(cp, u));
            i = j;
            continue;
        }
        gal_bputc_(t, &b, (char)c);
        i++;
    }
    gal_str r = {b.data, b.len};
    return r;
}

// Tokenize all of src; the token array ends with an EOF token. Opening
// tokens get their match (an explicit stack, no recursion).
static gal_ctoks *gal_ctokenize_(gal_t *t, gal_str src, b32 urange)
{
    gal_ctz z;
    gal_zero_(&z, (iz)sizeof(z));
    z.t = t;
    src = gal_cpre_(t, src);
    z.s = (u8 const *)src.data;
    z.n = src.len;
    z.urange = urange;
    GROW(t, z.tok, z.ctok, 16 + src.len / 3);
    while (z.i < z.n) {
        iz pos = z.i;
        i32 c = z.s[z.i];
        // comments
        if (c == '/' && gal_cat_(&z, 1) == '*') {
            z.i += 2;
            while (z.i < z.n && !(z.s[z.i] == '*' && gal_cat_(&z, 1) == '/')) z.i++;
            z.i = z.i < z.n ? z.i + 2 : z.n;
            continue;
        }
        if (gal_cws_(c)) {
            while (z.i < z.n && gal_cws_(z.s[z.i])) z.i++;
            gal_ctpush_(&z, GAL_T_WS, pos);
        } else if (c == '"' || c == '\'') {
            z.i++;
            gal_cstring_(&z, pos, c);
        } else if (c == '#') {
            if (z.i + 1 < z.n && (gal_cname_(z.s[z.i+1]) || gal_cvalidesc_(&z, 1))) {
                z.i++;
                b32 id = gal_cstartsident_(&z, 0);
                gal_str name = gal_cname_seq_(&z);
                gal_ctok *k = gal_ctpush_(&z, GAL_T_HASH, pos);
                k->s = name;
                if (id) k->flags |= GAL_TF_ID;
            } else {
                z.i++;
                gal_ctok *k = gal_ctpush_(&z, GAL_T_DELIM, pos);
                k->s.data = (char const *)z.s + pos; k->s.len = 1;
            }
        } else if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}' ||
                   c == ',' || c == ':' || c == ';') {
            z.i++;
            i32 ty = c == '(' ? GAL_T_LPAREN : c == ')' ? GAL_T_RPAREN : c == '[' ? GAL_T_LBRACKET :
                     c == ']' ? GAL_T_RBRACKET : c == '{' ? GAL_T_LBRACE : c == '}' ? GAL_T_RBRACE :
                     c == ',' ? GAL_T_COMMA : c == ':' ? GAL_T_COLON : GAL_T_SEMICOLON;
            gal_ctpush_(&z, ty, pos);
        } else if ((c == '+' || c == '.') && gal_cstartsnum_(&z, 0)) {
            gal_cnumeric_(&z, pos);
        } else if (c == '-') {
            if (gal_cstartsnum_(&z, 0)) gal_cnumeric_(&z, pos);
            else if (gal_cat_(&z, 1) == '-' && gal_cat_(&z, 2) == '>') { z.i += 3; gal_ctpush_(&z, GAL_T_CDC, pos); }
            else if (gal_cstartsident_(&z, 0)) gal_cidentlike_(&z, pos);
            else { z.i++; gal_ctok *k = gal_ctpush_(&z, GAL_T_DELIM, pos); k->s.data = "-"; k->s.len = 1; }
        } else if (c == '<' && gal_cat_(&z, 1) == '!' && gal_cat_(&z, 2) == '-' && gal_cat_(&z, 3) == '-') {
            z.i += 4;
            gal_ctpush_(&z, GAL_T_CDO, pos);
        } else if (c == '@' && gal_cstartsident_(&z, 1)) {
            z.i++;
            gal_str name = gal_cname_seq_(&z);
            gal_ctok *k = gal_ctpush_(&z, GAL_T_ATKEYWORD, pos);
            k->s = name;
        } else if (c == '\\') {
            if (gal_cvalidesc_(&z, 0)) gal_cidentlike_(&z, pos);
            else { z.i++; gal_ctok *k = gal_ctpush_(&z, GAL_T_DELIM, pos); k->s.data = "\\"; k->s.len = 1; }
        } else if (gal_isdigit_(c)) {
            gal_cnumeric_(&z, pos);
        } else if (gal_cnamestart_(c)) {
            if (z.urange && (c|32) == 'u' && gal_cat_(&z, 1) == '+' && gal_curange_(&z, pos)) {
            } else gal_cidentlike_(&z, pos);
        } else if ((c == '~' || c == '|' || c == '^' || c == '$' || c == '*') && gal_cat_(&z, 1) == '=') {
            z.i += 2;
            gal_ctpush_(&z, c == '~' ? GAL_T_INCLUDES : c == '|' ? GAL_T_DASHMATCH :
                            c == '^' ? GAL_T_PREFIX : c == '$' ? GAL_T_SUFFIX : GAL_T_SUBSTRING, pos);
        } else if (c == '|' && gal_cat_(&z, 1) == '|') {
            z.i += 2;
            gal_ctpush_(&z, GAL_T_COLUMN, pos);
        } else {
            iz j = z.i;
            gal_utf8_(z.s, z.n, &j);
            z.i = j;
            gal_ctok *k = gal_ctpush_(&z, GAL_T_DELIM, pos);
            k->s.data = (char const *)z.s + pos;
            k->s.len = j - pos;
        }
        gal_ctok *last = &z.tok[z.ntok - 1];
        last->len = (i32)(z.i - pos);
    }
    gal_ctok *e = gal_ctpush_(&z, GAL_T_EOF, z.n);
    e->len = 0;

    // Match brackets. A closing token that does not match the innermost
    // open one is an ordinary token inside it; at the top level it is
    // unmatched. Unclosed openers match the EOF token.
    i32 *stack = 0, ns = 0, cs = 0;
    for (i32 i = 0; i < z.ntok; i++) {
        gal_ctok *k = &z.tok[i];
        i32 ty = k->type;
        if (ty == GAL_T_LBRACE || ty == GAL_T_LBRACKET || ty == GAL_T_LPAREN || ty == GAL_T_FUNCTION) {
            *PUSH(t, stack, ns, cs) = i;
        } else if (ty == GAL_T_RBRACE || ty == GAL_T_RBRACKET || ty == GAL_T_RPAREN) {
            if (!ns) { k->flags |= GAL_TF_UNMATCHED; continue; }
            i32 o = z.tok[stack[ns-1]].type;
            i32 want = o == GAL_T_LBRACE ? GAL_T_RBRACE : o == GAL_T_LBRACKET ? GAL_T_RBRACKET : GAL_T_RPAREN;
            if (ty == want) z.tok[stack[--ns]].match = i;
            else k->flags |= GAL_TF_UNMATCHED;   // an ordinary token, but an error
        } else if (ty != GAL_T_URANGE) {
            k->match = 0;
        }
    }
    while (ns) z.tok[stack[--ns]].match = z.ntok - 1;

    gal_ctoks *r = NEW(t, 1, gal_ctoks);
    r->src = src;
    r->t = z.tok;
    r->n = z.ntok;
    return r;
}

// The index after the component value starting at i (bounded by end).
static i32 gal_cnext_(gal_ctoks const *ts, i32 i, i32 end)
{
    i32 ty = ts->t[i].type;
    if (ty == GAL_T_LBRACE || ty == GAL_T_LBRACKET || ty == GAL_T_LPAREN || ty == GAL_T_FUNCTION) {
        i32 m = ts->t[i].match;
        i32 nx = m + (ts->t[m].type == GAL_T_EOF ? 0 : 1);
        return nx > end ? end : nx;
    }
    return i + 1;
}

// ----------------------------------------------------------------------
// CSS syntax: rules and declarations
// ----------------------------------------------------------------------

typedef struct {
    gal_t *t;
    gal_ctoks const *ts;
    gal_cssnode *v;  i32 n, cap;
} gal_cpar;

static gal_cssnode *gal_cnode_(gal_cpar *p, i32 kind)
{
    gal_cssnode *c = PUSH(p->t, p->v, p->n, p->cap);
    c->kind = (u8)kind;
    c->blk = -1;
    return c;
}

static void gal_cerror_(gal_cpar *p, gal_str kind)
{
    gal_cssnode *c = gal_cnode_(p, GAL_CN_ERROR);
    c->name = kind;
}

// The end of a {} block's contents starting at the brace at i.
static i32 gal_cblockend_(gal_ctoks const *ts, i32 i, i32 end)
{
    i32 m = ts->t[i].match;
    return m > end ? end : m;
}

// An at-rule at i; returns the index after it. nested: a } ends it too.
static i32 gal_catrule_(gal_cpar *p, i32 i, i32 end, b32 stopsemi)
{
    gal_ctoks const *ts = p->ts;
    gal_cssnode *c = gal_cnode_(p, GAL_CN_AT);
    c->name = ts->t[i].s;
    i32 at = (i32)(c - p->v);
    i++;
    i32 pre = i;
    while (i < end) {
        i32 ty = ts->t[i].type;
        if (ty == GAL_T_SEMICOLON && stopsemi) {
            p->v[at].pre = pre; p->v[at].npre = i - pre;
            return i + 1;
        }
        if (ty == GAL_T_LBRACE) {
            i32 be = gal_cblockend_(ts, i, end);
            p->v[at].pre = pre; p->v[at].npre = i - pre;
            p->v[at].hasblock = 1;
            p->v[at].blk = i + 1; p->v[at].nblk = be - (i + 1);
            return be < end ? be + 1 : end;
        }
        i = gal_cnext_(ts, i, end);
    }
    p->v[at].pre = pre; p->v[at].npre = i - pre;
    return end;
}

// A qualified rule at i. nested: a ; before the block ends it (an error).
static i32 gal_cqualified_(gal_cpar *p, i32 i, i32 end, b32 nested)
{
    gal_ctoks const *ts = p->ts;
    i32 pre = i;
    while (i < end) {
        i32 ty = ts->t[i].type;
        if (ty == GAL_T_SEMICOLON && nested) {
            gal_cerror_(p, S("invalid"));
            return i + 1;
        }
        if (ty == GAL_T_LBRACE) {
            i32 be = gal_cblockend_(ts, i, end);
            gal_cssnode *c = gal_cnode_(p, GAL_CN_QUALIFIED);
            c->pre = pre; c->npre = i - pre;
            c->blk = i + 1; c->nblk = be - (i + 1);
            return be < end ? be + 1 : end;
        }
        i = gal_cnext_(ts, i, end);
    }
    gal_cerror_(p, S("invalid"));
    return end;
}

// A declaration from tokens [i, end): name, colon, value. Returns 1 and
// adds the node, or 0 (nothing added) when it is not a declaration.
// noblock: a value with a top-level {} block is not a declaration
// (unless a custom property), as nested blocks want.
static b32 gal_cdecl_(gal_cpar *p, i32 i, i32 end, b32 noblock)
{
    gal_ctoks const *ts = p->ts;
    if (i >= end || ts->t[i].type != GAL_T_IDENT) return 0;
    gal_str name = ts->t[i].s;
    i++;
    while (i < end && ts->t[i].type == GAL_T_WS) i++;
    if (i >= end || ts->t[i].type != GAL_T_COLON) return 0;
    i++;
    i32 vb = i, ve = end;
    // !important: the last two non-whitespace tokens
    b32 imp = 0;
    {
        i32 k = ve - 1;
        while (k >= vb && ts->t[k].type == GAL_T_WS) k--;
        if (k >= vb && ts->t[k].type == GAL_T_IDENT && gal_strieq_(ts->t[k].s, S("important"))) {
            i32 j = k - 1;
            while (j >= vb && ts->t[j].type == GAL_T_WS) j--;
            if (j >= vb && ts->t[j].type == GAL_T_DELIM && ts->t[j].s.len == 1 && ts->t[j].s.data[0] == '!') {
                imp = 1;
                ve = j;
            }
        }
    }
    if (noblock && !(name.len >= 2 && name.data[0] == '-' && name.data[1] == '-')) {
        for (i32 k = vb; k < ve; k = gal_cnext_(ts, k, ve)) {
            if (ts->t[k].type == GAL_T_LBRACE) return 0;
        }
    }
    gal_cssnode *c = gal_cnode_(p, GAL_CN_DECL);
    c->name = name;
    c->important = (u8)imp;
    c->pre = vb;
    c->npre = ve - vb;
    return 1;
}

// The end of the run of component values from i up to a top-level ;
static i32 gal_cuntilsemi_(gal_ctoks const *ts, i32 i, i32 end)
{
    while (i < end && ts->t[i].type != GAL_T_SEMICOLON) i = gal_cnext_(ts, i, end);
    return i;
}

static void gal_cparse_(gal_cpar *p, i32 beg, i32 end, i32 what)
{
    gal_ctoks const *ts = p->ts;
    i32 i = beg;
    switch (what) {
    case GAL_CP_STYLESHEET:
    case GAL_CP_RULES:
        while (i < end) {
            i32 ty = ts->t[i].type;
            if (ty == GAL_T_WS) { i++; continue; }
            if ((ty == GAL_T_CDO || ty == GAL_T_CDC) && what == GAL_CP_STYLESHEET) { i++; continue; }
            if (ty == GAL_T_ATKEYWORD) { i = gal_catrule_(p, i, end, 1); continue; }
            i = gal_cqualified_(p, i, end, 0);
        }
        break;
    case GAL_CP_DECLS:
        while (i < end) {
            i32 ty = ts->t[i].type;
            if (ty == GAL_T_WS || ty == GAL_T_SEMICOLON) { i++; continue; }
            if (ty == GAL_T_ATKEYWORD) { i = gal_catrule_(p, i, end, 1); continue; }
            i32 e = gal_cuntilsemi_(ts, i, end);
            if (ty != GAL_T_IDENT || !gal_cdecl_(p, i, e, 0)) gal_cerror_(p, S("invalid"));
            i = e;
        }
        break;
    case GAL_CP_BLOCK:
        while (i < end) {
            i32 ty = ts->t[i].type;
            if (ty == GAL_T_WS || ty == GAL_T_SEMICOLON) { i++; continue; }
            if (ty == GAL_T_ATKEYWORD) { i = gal_catrule_(p, i, end, 1); continue; }
            if (ty == GAL_T_IDENT) {
                i32 e = gal_cuntilsemi_(ts, i, end);
                if (gal_cdecl_(p, i, e, 1)) { i = e; continue; }
            }
            i = gal_cqualified_(p, i, end, 1);
        }
        break;
    case GAL_CP_RULE: {
        while (i < end && ts->t[i].type == GAL_T_WS) i++;
        if (i >= end) { gal_cerror_(p, S("empty")); return; }
        i32 n0 = p->n;
        if (ts->t[i].type == GAL_T_ATKEYWORD) i = gal_catrule_(p, i, end, 1);
        else i = gal_cqualified_(p, i, end, 0);
        if (p->n > n0 && p->v[p->n-1].kind == GAL_CN_ERROR) return;
        while (i < end && ts->t[i].type == GAL_T_WS) i++;
        if (i < end) { p->n = n0; gal_cerror_(p, S("extra-input")); }
        break;
    }
    case GAL_CP_DECL:
        while (i < end && ts->t[i].type == GAL_T_WS) i++;
        if (i >= end) { gal_cerror_(p, S("empty")); return; }
        if (!gal_cdecl_(p, i, end, 0)) gal_cerror_(p, S("invalid"));
        break;
    }
}

typedef struct {
    gal_t *t;
    gal_str src;
    b32 urange;
    gal_ctoks *out;
    gal_ctoks const *ts;
    i32 beg, end, what, n;
    gal_cssnode *nodes;
} gal_cssjob;

static void gal_csstokjob_(void *arg)
{
    gal_cssjob *j = (gal_cssjob *)arg;
    j->out = gal_ctokenize_(j->t, j->src, j->urange);
}

gal_ctoks *gal_css_tokenize(gal_ctx *cx, gal_arena *a, gal_str css, int32_t urange)
{
    if (!cx || !a) return 0;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = a;
    gal_cssjob j;
    gal_zero_(&j, (iz)sizeof(j));
    j.t = &t;
    j.src = css;
    j.urange = urange;
    if (!gal_run_(&t, &cx->host, gal_csstokjob_, &j)) return 0;
    return j.out;
}

static void gal_cssparsejob_(void *arg)
{
    gal_cssjob *j = (gal_cssjob *)arg;
    gal_cpar p;
    gal_zero_(&p, (iz)sizeof(p));
    p.t = j->t;
    p.ts = j->ts;
    gal_cparse_(&p, j->beg, j->end, j->what);
    j->nodes = p.v;
    j->n = p.n;
}

int32_t gal_css_parse(gal_ctx *cx, gal_arena *a, gal_ctoks const *ts, int32_t beg,
                      int32_t end, int32_t what, gal_cssnode **out)
{
    if (out) *out = 0;
    if (!cx || !a || !ts || beg < 0 || end > ts->n || beg > end) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = a;
    gal_cssjob j;
    gal_zero_(&j, (iz)sizeof(j));
    j.t = &t;
    j.ts = ts;
    j.beg = beg;
    j.end = end;
    j.what = what;
    if (!gal_run_(&t, &cx->host, gal_cssparsejob_, &j)) return -1;
    if (out) *out = j.nodes;
    return j.n;
}

// ----------------------------------------------------------------------
// An+B
// ----------------------------------------------------------------------

// Parse an integer from s (digits only, optional sign handled by caller);
// 0 when s is not all digits. Values saturate.
static b32 gal_digits_(gal_str s, i32 *v)
{
    if (s.len <= 0) return 0;
    i64 r = 0;
    for (iz i = 0; i < s.len; i++) {
        if (!gal_isdigit_(s.data[i])) return 0;
        if (r < 1000000000) r = r * 10 + (s.data[i] - '0');
    }
    *v = (i32)r;
    return 1;
}

static i32 gal_clampi_(f64 v)
{
    if (v > 2147483647.0) return 2147483647;
    if (v < -2147483648.0) return (i32)-2147483647 - 1;
    return (i32)v;
}

int32_t gal_css_anb(gal_ctoks const *ts, int32_t beg, int32_t end, int32_t *pa, int32_t *pb)
{
    if (!ts) return 0;
    gal_ctok const *T = ts->t;
    i32 i = beg;
    i32 a = 0, b = 0;
#define WS_() while (i < end && T[i].type == GAL_T_WS) i++
    WS_();
    if (i >= end) return 0;
    gal_ctok const *k = &T[i];
    // the n part and what follows it: "n", "n-", "n- B", "n + B", "n -B", "n-B"
    // handled by examining the ident after the A part.
    i32 sign = 1;
    gal_str id = {0, 0};
    b32 haveid = 0;
    if (k->type == GAL_T_NUMBER) {
        if (!(k->flags & GAL_TF_INTEGER)) return 0;
        i++; WS_();
        if (i != end) return 0;
        *pa = 0; *pb = gal_clampi_(k->num);
        return 1;
    }
    if (k->type == GAL_T_IDENT) {
        if (gal_strieq_(k->s, S("odd"))) { i++; WS_(); if (i != end) return 0; *pa = 2; *pb = 1; return 1; }
        if (gal_strieq_(k->s, S("even"))) { i++; WS_(); if (i != end) return 0; *pa = 2; *pb = 0; return 1; }
        id = k->s;
        haveid = 1;
        if (id.len && id.data[0] == '-') { a = -1; id.data++; id.len--; }
        else a = 1;
        i++;
    } else if (k->type == GAL_T_DELIM && k->s.data[0] == '+' && i + 1 < end && T[i+1].type == GAL_T_IDENT) {
        id = T[i+1].s;
        if (id.len && id.data[0] == '-') return 0;
        haveid = 1;
        a = 1;
        i += 2;
    } else if (k->type == GAL_T_DIMENSION) {
        if (!(k->flags & GAL_TF_INTEGER)) return 0;
        a = gal_clampi_(k->num);
        id = k->s;
        haveid = 1;
        i++;
    } else {
        return 0;
    }
    if (!haveid || !id.len || (id.data[0] | 32) != 'n') return 0;
    // after the n: "", "-", "-<digits>"
    gal_str rest = {id.data + 1, id.len - 1};
    if (rest.len == 0) {
        WS_();
        if (i == end) { *pa = a; *pb = 0; return 1; }
        k = &T[i];
        if (k->type == GAL_T_NUMBER && (k->flags & GAL_TF_INTEGER)) {
            // signed integer required: its representation starts with + or -
            char c0 = ts->src.data[k->pos];
            if (c0 != '+' && c0 != '-') return 0;
            b = gal_clampi_(k->num);
            i++; WS_();
            if (i != end) return 0;
            *pa = a; *pb = b; return 1;
        }
        if (k->type == GAL_T_DELIM && (k->s.data[0] == '+' || k->s.data[0] == '-')) {
            sign = k->s.data[0] == '-' ? -1 : 1;
            i++; WS_();
            if (i >= end) return 0;
            k = &T[i];
            if (k->type != GAL_T_NUMBER || !(k->flags & GAL_TF_INTEGER)) return 0;
            char c0 = ts->src.data[k->pos];
            if (c0 == '+' || c0 == '-') return 0;
            b = sign * gal_clampi_(k->num);
            i++; WS_();
            if (i != end) return 0;
            *pa = a; *pb = b; return 1;
        }
        return 0;
    }
    if (rest.data[0] != '-') return 0;
    if (rest.len == 1) {
        WS_();
        if (i >= end) return 0;
        k = &T[i];
        if (k->type != GAL_T_NUMBER || !(k->flags & GAL_TF_INTEGER)) return 0;
        char c0 = ts->src.data[k->pos];
        if (c0 == '+' || c0 == '-') return 0;
        b = -gal_clampi_(k->num);
        i++; WS_();
        if (i != end) return 0;
        *pa = a; *pb = b; return 1;
    }
    gal_str digs = {rest.data + 1, rest.len - 1};
    i32 v;
    if (!gal_digits_(digs, &v)) return 0;
    WS_();
    if (i != end) return 0;
    *pa = a; *pb = -v;
    return 1;
#undef WS_
}
