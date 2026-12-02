// ----------------------------------------------------------------------
// HTML
// ----------------------------------------------------------------------
//
// The WHATWG HTML parser (the living standard as of late 2026): the
// tokenizer and every insertion mode of tree construction, without
// scripting. Choices the standard leaves open, or that differ from it:
//
//   - Processing instructions (<?target data?>) are tokenized as the
//     current standard says, and become GAL_PI nodes; "xml" and
//     "xml-stylesheet" targets still become comments.
//   - The customizable select: a select's first selectedcontent element
//     gets a copy of the selected option's contents, as the option
//     insertion steps would leave it, computed once after parsing.
//   - Limits (see GAL_MAX_DEPTH, GAL_MAX_ATTRS, GAL_MAX_NODES): the stack of
//     open elements and the list of active formatting elements are
//     bounded, so every walk over them is bounded, and the cost of a
//     token is constant past the limits; parsing is linear in the input.
//   - No encoding sniffing: input is UTF-8 (a byte order mark is skipped).
//
// ----------------------------------------------------------------------
// HTML: input preprocessing
// ----------------------------------------------------------------------

// The tokenizer works on bytes. After preprocessing the input is valid
// UTF-8 with no CR, so every byte the state machine looks at specially is
// ASCII and every other byte (of a multibyte sequence) is "anything else"
// in every state: copying bytes one by one copies code points intact.

// Normalize the input: skip a byte order mark (when decoding bytes), turn CR LF and CR into LF,
// and invalid UTF-8 into U+FFFD. Returns the input itself when it needs
// no change (the common case: one scan, no copy).
static gal_str gal_hprep_(gal_t *t, gal_str in, b32 bom)
{
    u8 const *s = (u8 const *)in.data;
    iz n = in.len, i = 0;
    if (bom && n >= 3 && s[0] == 0xef && s[1] == 0xbb && s[2] == 0xbf) { s += 3; n -= 3; }
    gal_str r = {(char const *)s, n};
    b32 clean = 1;
    while (i < n) {
        // eight ASCII bytes at a time when none is a CR or non-ASCII
        while (i + 8 <= n) {
            u64 w = 0;
            for (i32 k = 0; k < 8; k++) w |= (u64)s[i+k] << (8*k);
            u64 cr = w ^ 0x0d0d0d0d0d0d0d0dull;
            u64 zero = (cr - 0x0101010101010101ull) & ~cr & 0x8080808080808080ull;
            if ((w & 0x8080808080808080ull) || zero) break;
            i += 8;
        }
        if (i >= n) break;
        u8 c = s[i];
        if (c < 0x80) {
            if (c == '\r') { clean = 0; break; }
            i++;
            continue;
        }
        iz j = i;
        i32 cp = gal_utf8_(s, n, &j);
        if (cp == 0xfffd && !(j - i == 3 && s[i] == 0xef && s[i+1] == 0xbf && s[i+2] == 0xbd)) {
            clean = 0;
            break;
        }
        i = j;
    }
    if (clean) return r;
    // Worst case growth: each invalid byte becomes 3 bytes.
    if (n > PTRDIFF_MAX/3) gal_oom_(t);
    char *o = NEWRAW(t, n*3 + 1, char);
    iz k = 0;
    gal_cpy_(o, s, i);
    k = i;
    while (i < n) {
        u8 c = s[i];
        if (c < 0x80) {
            if (c == '\r') {
                o[k++] = '\n';
                i++;
                if (i < n && s[i] == '\n') i++;
                continue;
            }
            o[k++] = (char)c;
            i++;
            continue;
        }
        iz j = i;
        i32 cp = gal_utf8_(s, n, &j);
        k += gal_utf8enc_(cp, o + k);
        i = j;
    }
    r.data = o;
    r.len = k;
    return r;
}

// ----------------------------------------------------------------------
// HTML: tokenizer
// ----------------------------------------------------------------------

enum {
    GAL_TS_DATA, GAL_TS_RCDATA, GAL_TS_RAWTEXT, GAL_TS_SCRIPT, GAL_TS_PLAINTEXT,
    GAL_TS_CDATA,
    GAL_TS_TAGOPEN, GAL_TS_ENDTAGOPEN, GAL_TS_TAGNAME,
    GAL_TS_RCDATALT, GAL_TS_RCDATAENDOPEN, GAL_TS_RCDATAENDNAME,
    GAL_TS_RAWTEXTLT, GAL_TS_RAWTEXTENDOPEN, GAL_TS_RAWTEXTENDNAME,
    GAL_TS_SCRIPTLT, GAL_TS_SCRIPTENDOPEN, GAL_TS_SCRIPTENDNAME,
    GAL_TS_ESCSTART, GAL_TS_ESCSTARTDASH, GAL_TS_ESC, GAL_TS_ESCDASH,
    GAL_TS_ESCDASHDASH, GAL_TS_ESCLT, GAL_TS_ESCENDOPEN, GAL_TS_ESCENDNAME,
    GAL_TS_DESCSTART, GAL_TS_DESC, GAL_TS_DESCDASH, GAL_TS_DESCDASHDASH,
    GAL_TS_DESCLT, GAL_TS_DESCEND,
    GAL_TS_BEFOREATTRNAME, GAL_TS_ATTRNAME, GAL_TS_AFTERATTRNAME,
    GAL_TS_BEFOREATTRVALUE, GAL_TS_ATTRVALUEDQ, GAL_TS_ATTRVALUESQ,
    GAL_TS_ATTRVALUEUQ, GAL_TS_AFTERATTRVALUEQ, GAL_TS_SELFCLOSING,
    GAL_TS_BOGUSCOMMENT, GAL_TS_MARKUPOPEN, GAL_TS_COMMENTSTART,
    GAL_TS_COMMENTSTARTDASH, GAL_TS_COMMENT, GAL_TS_COMMENTLT,
    GAL_TS_COMMENTLTBANG, GAL_TS_COMMENTLTBANGDASH, GAL_TS_COMMENTLTBANGDASHDASH,
    GAL_TS_COMMENTENDDASH, GAL_TS_COMMENTEND, GAL_TS_COMMENTENDBANG,
    GAL_TS_DOCTYPE, GAL_TS_BEFOREDOCTYPENAME, GAL_TS_DOCTYPENAME,
    GAL_TS_AFTERDOCTYPENAME, GAL_TS_AFTERDOCTYPEPUBKW, GAL_TS_BEFOREDOCTYPEPUB,
    GAL_TS_DOCTYPEPUBDQ, GAL_TS_DOCTYPEPUBSQ, GAL_TS_AFTERDOCTYPEPUB,
    GAL_TS_BETWEENDOCTYPEIDS, GAL_TS_AFTERDOCTYPESYSKW, GAL_TS_BEFOREDOCTYPESYS,
    GAL_TS_DOCTYPESYSDQ, GAL_TS_DOCTYPESYSSQ, GAL_TS_AFTERDOCTYPESYS,
    GAL_TS_BOGUSDOCTYPE,
    GAL_TS_CDATABRACKET, GAL_TS_CDATAEND,
    GAL_TS_PIOPEN, GAL_TS_PITARGET, GAL_TS_AFTERPITARGET, GAL_TS_PIDATA,
    GAL_TS_PIQUESTION,
};

// An attribute of the token being built: offsets into the token buffer.
typedef struct {
    i32 name, namelen, value, valuelen;
    b32 drop;   // a duplicate, or past GAL_MAX_ATTRS
} gal_tattr;

typedef struct gal_tok gal_tok;
struct gal_tok {
    gal_t    *t;
    u8 const *s;
    iz        n, i;
    i32       state;
    b32       foreign;     // set by the tree builder: CDATA sections allowed
    i32       nerrors;
    gal_doc  *doc;         // for diagnostics (may be null in tests)
    // Characters to emit: a slice of the input [cs, cs+cl) and/or the
    // buffer cb. A slice is moved into cb before anything is appended.
    iz        cs, cl;
    gal_buf   cb;
    // The token being built.
    i32       type;
    gal_buf   name;        // tag name, doctype name, PI target
    gal_buf   tb;          // attribute names and values; comment, PI data; doctype ids
    gal_tattr *attrs;
    i32       nattrs, cattrs;
    b32       selfclosing;
    b32       quirks, hasname, haspub, hassys;
    i32       pub, publen, sys, syslen;   // doctype ids in tb
    gal_buf   tmp;         // the spec's temporary buffer
    gal_buf   last;        // name of the last start tag emitted
    i32       pending;     // a finished non-character token waiting behind characters
};

#define GAL_TEOF (-1)

static void gal_terr_(gal_tok *tk, char const *what)
{
    tk->nerrors++;
    if (tk->t->cx->host.diag && !tk->t->worker) {
        gal_str m = {what, 0};
        while (what[m.len]) m.len++;
        gal_diag_(tk->t, GAL_D_HTML, m, S(""), tk->i);
    }
}

// Characters out.
static void gal_tflushslice_(gal_tok *tk)
{
    if (!tk->cl) return;
    gal_bput_(tk->t, &tk->cb, (char const *)tk->s + tk->cs, tk->cl);
    tk->cl = 0;
}
static void gal_tslice_(gal_tok *tk, iz start, iz len)
{
    if (len <= 0) return;
    if (!tk->cb.len) {
        if (!tk->cl) { tk->cs = start; tk->cl = len; return; }
        if (tk->cs + tk->cl == start) { tk->cl += len; return; }
    }
    gal_tflushslice_(tk);
    gal_bput_(tk->t, &tk->cb, (char const *)tk->s + start, len);
}
static void gal_tchars_(gal_tok *tk, char const *p, iz n)
{
    gal_tflushslice_(tk);
    gal_bput_(tk->t, &tk->cb, p, n);
}
static void gal_tchar_(gal_tok *tk, char c) { gal_tchars_(tk, &c, 1); }
#define GAL_FFFD "\xef\xbf\xbd"
static b32 gal_thaschars_(gal_tok *tk) { return tk->cl || tk->cb.len; }

static void gal_tnewtag_(gal_tok *tk, i32 type)
{
    tk->type = type;
    tk->name.len = 0;
    tk->tb.len = 0;
    tk->nattrs = 0;
    tk->selfclosing = 0;
}

static void gal_tnewcomment_(gal_tok *tk)
{
    tk->type = GAL_TK_COMMENT;
    tk->tb.len = 0;
}

static void gal_tnewdoctype_(gal_tok *tk)
{
    tk->type = GAL_TK_DOCTYPE;
    tk->name.len = 0;
    tk->tb.len = 0;
    tk->quirks = tk->hasname = tk->haspub = tk->hassys = 0;
    tk->pub = tk->publen = tk->sys = tk->syslen = 0;
}

static void gal_tnewattr_(gal_tok *tk)
{
    gal_tattr *a = PUSH(tk->t, tk->attrs, tk->nattrs, tk->cattrs);
    a->name = tk->tb.len;
    a->namelen = 0;
    a->value = tk->tb.len;
    a->valuelen = 0;
    a->drop = tk->nattrs > GAL_MAX_ATTRS;
}

// Leaving the attribute name state: drop duplicates.
static void gal_tattrdone_(gal_tok *tk)
{
    gal_tattr *a = &tk->attrs[tk->nattrs-1];
    a->namelen = tk->tb.len - a->name;
    a->value = tk->tb.len;
    if (a->drop) return;
    gal_str nm = {tk->tb.data + a->name, a->namelen};
    for (i32 k = 0; k < tk->nattrs-1; k++) {
        gal_tattr *b = &tk->attrs[k];
        if (b->drop) continue;
        gal_str bn = {tk->tb.data + b->name, b->namelen};
        if (gal_streq_(nm, bn)) {
            a->drop = 1;
            gal_terr_(tk, "duplicate-attribute");
            return;
        }
    }
}

static void gal_tattrvalend_(gal_tok *tk)
{
    gal_tattr *a = &tk->attrs[tk->nattrs-1];
    a->valuelen = tk->tb.len - a->value;
}

// Finish a tag: end tags with attributes or the self-closing flag are
// errors; a start tag becomes the "last start tag".
static void gal_temittag_(gal_tok *tk)
{
    if (tk->nattrs) gal_tattrvalend_(tk);
    if (tk->type == GAL_TK_START) {
        tk->last.len = 0;
        gal_bput_(tk->t, &tk->last, tk->name.data, tk->name.len);
    } else {
        if (tk->nattrs) gal_terr_(tk, "end-tag-with-attributes");
        if (tk->selfclosing) gal_terr_(tk, "end-tag-with-trailing-solidus");
    }
    tk->state = GAL_TS_DATA;
}

static b32 gal_tappropriate_(gal_tok *tk)
{
    return tk->last.len && tk->last.len == tk->name.len &&
           gal_streq_((gal_str){tk->last.data, tk->last.len}, (gal_str){tk->name.data, tk->name.len});
}

// Named reference lookup: the entry whose name is exactly s, or -1.
static i32 gal_entfind_(u8 const *s, iz n)
{
    i32 lo = 0, hi = GAL_NENTITIES - 1;
    while (lo <= hi) {
        i32 mid = (lo + hi) / 2;
        u8 const *e = (u8 const *)gal_entnames_ + gal_entoff_[mid];
        iz el = gal_entlen_[mid], k = 0;
        i32 cmp = 0;
        for (; k < n && k < el; k++) {
            if (s[k] != e[k]) { cmp = s[k] < e[k] ? -1 : 1; break; }
        }
        if (!cmp) cmp = n < el ? -1 : n > el ? 1 : 0;
        if (!cmp) return mid;
        if (cmp < 0) hi = mid - 1; else lo = mid + 1;
    }
    return -1;
}

static b32 gal_isalnum_(i32 c) { return gal_isdigit_(c) || gal_isalpha_(c); }

// Numeric references to C1 controls: the windows-1252 code points.
static u16 const gal_c1map_[32] = {
    0x20ac, 0x81, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
    0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8d, 0x017d, 0x8f,
    0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x9d, 0x017e, 0x0178,
};

// A character reference: the '&' was just consumed. The result goes to
// the current attribute's value (inattr) or out as characters. The
// state machine's character reference states collapse into this one
// function, since none of them can be interrupted.
static void gal_tcharref_(gal_tok *tk, b32 inattr)
{
    u8 const *s = tk->s;
    iz n = tk->i < tk->n ? tk->n : tk->i, i = tk->i, amp = i - 1;
    char out[8];
    i32 nout = 0;
    if (i < n && gal_isalnum_(s[i])) {
        iz L = 0;
        while (i + L < n && gal_isalnum_(s[i+L])) L++;
        i32 e = -1;
        iz flen = 0;
        if (L + 1 <= GAL_ENT_MAXLEN && i + L < n && s[i+L] == ';') {
            e = gal_entfind_(s + i, L + 1);
            if (e >= 0) flen = L + 1;
        }
        if (e < 0) {
            for (iz k = GAL_MIN(L, GAL_ENT_LEGACYLEN); k >= 1 && e < 0; k--) {
                e = gal_entfind_(s + i, k);
                if (e >= 0) flen = k;
            }
        }
        if (e >= 0) {
            b32 semi = s[i + flen - 1] == ';';
            if (inattr && !semi && i + flen < n && (s[i+flen] == '=' || gal_isalnum_(s[i+flen]))) {
                // historical: left as written
                gal_bput_(tk->t, &tk->tb, (char const *)s + amp, flen + 1);
                tk->i = i + flen;
                return;
            }
            if (!semi) gal_terr_(tk, "missing-semicolon-after-character-reference");
            nout = gal_utf8enc_((i32)gal_entcp_[e], out);
            if (gal_entcp2_[e]) nout += gal_utf8enc_(gal_entcp2_[e], out + nout);
            tk->i = i + flen;
        } else {
            // ambiguous ampersand: '&' and the alphanumerics stay as written
            if (i + L < n && s[i+L] == ';') gal_terr_(tk, "unknown-named-character-reference");
            if (inattr) gal_bput_(tk->t, &tk->tb, (char const *)s + amp, L + 1);
            else gal_tslice_(tk, amp, L + 1);
            tk->i = i + L;
            return;
        }
    } else if (i < n && s[i] == '#') {
        iz j = i + 1;
        b32 hex = j < n && (s[j] == 'x' || s[j] == 'X');
        if (hex) j++;
        iz d0 = j;
        i64 code = 0;
        while (j < n && (hex ? gal_ishex_(s[j]) : gal_isdigit_(s[j]))) {
            code = code * (hex ? 16 : 10) + gal_hexval_(s[j]);
            if (code > 0x110000) code = 0x110000;   // saturate: still out of range
            j++;
        }
        if (j == d0) {
            gal_terr_(tk, "absence-of-digits-in-numeric-character-reference");
            if (inattr) gal_bput_(tk->t, &tk->tb, (char const *)s + amp, j - amp);
            else gal_tslice_(tk, amp, j - amp);
            tk->i = j;
            return;
        }
        if (j < n && s[j] == ';') j++;
        else gal_terr_(tk, "missing-semicolon-after-character-reference");
        tk->i = j;
        i32 cp = (i32)code;
        if (cp == 0) { gal_terr_(tk, "null-character-reference"); cp = 0xfffd; }
        else if (cp > 0x10ffff) { gal_terr_(tk, "character-reference-outside-unicode-range"); cp = 0xfffd; }
        else if (cp >= 0xd800 && cp <= 0xdfff) { gal_terr_(tk, "surrogate-character-reference"); cp = 0xfffd; }
        else {
            if ((cp >= 0xfdd0 && cp <= 0xfdef) || (cp & 0xfffe) == 0xfffe)
                gal_terr_(tk, "noncharacter-character-reference");
            if (cp == 0x0d || ((cp < 0x20 || (cp >= 0x7f && cp < 0xa0)) && !gal_isspace_(cp))) {
                gal_terr_(tk, "control-character-reference");
                if (cp >= 0x80 && cp < 0xa0) cp = gal_c1map_[cp - 0x80];
            }
        }
        nout = gal_utf8enc_(cp, out);
    } else {
        if (inattr) gal_bputc_(tk->t, &tk->tb, '&');
        else gal_tslice_(tk, amp, 1);
        return;
    }
    if (inattr) gal_bput_(tk->t, &tk->tb, out, nout);
    else gal_tchars_(tk, out, nout);
}

// Case-insensitive match of an ASCII word at the input position.
static b32 gal_tlookahead_(gal_tok *tk, char const *w, b32 icase)
{
    iz k = 0;
    for (; w[k]; k++) {
        if (tk->i + k >= tk->n) return 0;
        u8 c = tk->s[tk->i + k];
        if (icase ? gal_lower_(c) != (u8)w[k] : c != (u8)w[k]) return 0;
    }
    return 1;
}

// Runs the state machine until a token is complete; returns its type.
// Characters are returned as soon as the machine reaches a '<' that may
// start markup (or the end), so the tree builder sees them before it
// sees the tag and can change the tokenizer's state in between.
static i32 gal_tnext_(gal_tok *tk)
{
    u8 const *s = tk->s;
    iz n = tk->n;
    tk->cl = 0;
    tk->cb.len = 0;
    if (tk->pending) {
        i32 ty = tk->pending;
        tk->pending = 0;
        tk->type = ty;
        return ty;
    }
#define C (tk->i < n ? (i32)s[tk->i] : GAL_TEOF)
#define EMIT(ty) do { \
        if (gal_thaschars_(tk)) { tk->pending = (ty); return GAL_TK_CHARS; } \
        return (ty); \
    } while (0)
#define EMITEOF() do { \
        tk->type = GAL_TK_EOF; \
        tk->state = GAL_TS_DATA; \
        if (gal_thaschars_(tk)) return GAL_TK_CHARS; \
        return GAL_TK_EOF; \
    } while (0)
    for (;;) {
        i32 c = C;
        switch (tk->state) {
        case GAL_TS_DATA: {
            iz j = tk->i;
            while (j < n && s[j] != '<' && s[j] != '&') j++;
            if (j > tk->i) {
                for (iz k = tk->i; k < j; k++) if (!s[k]) gal_terr_(tk, "unexpected-null-character");
                gal_tslice_(tk, tk->i, j - tk->i);
                tk->i = j;
            }
            c = C;
            if (c == '&') { tk->i++; gal_tcharref_(tk, 0); break; }
            if (c == '<') {
                if (gal_thaschars_(tk)) return GAL_TK_CHARS;
                tk->i++;
                tk->state = GAL_TS_TAGOPEN;
                break;
            }
            EMITEOF();
        }
        case GAL_TS_RCDATA:
        case GAL_TS_RAWTEXT:
        case GAL_TS_SCRIPT:
        case GAL_TS_PLAINTEXT: {
            i32 st = tk->state;
            iz j = tk->i;
            if (st == GAL_TS_RCDATA) while (j < n && s[j] != '<' && s[j] != '&' && s[j]) j++;
            else if (st == GAL_TS_PLAINTEXT) while (j < n && s[j]) j++;
            else while (j < n && s[j] != '<' && s[j]) j++;
            gal_tslice_(tk, tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) EMITEOF();
            tk->i++;
            if (c == 0) {
                gal_terr_(tk, "unexpected-null-character");
                gal_tchars_(tk, GAL_FFFD, 3);
            } else if (c == '&') {
                gal_tcharref_(tk, 0);
            } else {   // '<'
                if (gal_thaschars_(tk)) { tk->i--; return GAL_TK_CHARS; }
                tk->state = st == GAL_TS_RCDATA ? GAL_TS_RCDATALT :
                            st == GAL_TS_RAWTEXT ? GAL_TS_RAWTEXTLT : GAL_TS_SCRIPTLT;
            }
            break;
        }
        case GAL_TS_TAGOPEN:
            if (c == '!') { tk->i++; tk->state = GAL_TS_MARKUPOPEN; }
            else if (c == '/') { tk->i++; tk->state = GAL_TS_ENDTAGOPEN; }
            else if (c != GAL_TEOF && gal_isalpha_(c)) { gal_tnewtag_(tk, GAL_TK_START); tk->state = GAL_TS_TAGNAME; }
            else if (c == '?') { tk->i++; tk->tmp.len = 0; tk->state = GAL_TS_PIOPEN; }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-before-tag-name"); gal_tchar_(tk, '<'); EMITEOF(); }
            else { gal_terr_(tk, "invalid-first-character-of-tag-name"); gal_tchar_(tk, '<'); tk->state = GAL_TS_DATA; }
            break;
        case GAL_TS_ENDTAGOPEN:
            if (c != GAL_TEOF && gal_isalpha_(c)) { gal_tnewtag_(tk, GAL_TK_END); tk->state = GAL_TS_TAGNAME; }
            else if (c == '>') { tk->i++; gal_terr_(tk, "missing-end-tag-name"); tk->state = GAL_TS_DATA; }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-before-tag-name"); gal_tchars_(tk, "</", 2); EMITEOF(); }
            else { gal_terr_(tk, "invalid-first-character-of-tag-name"); gal_tnewcomment_(tk); tk->state = GAL_TS_BOGUSCOMMENT; }
            break;
        case GAL_TS_TAGNAME: {
            // bulk: copy ordinary bytes, lowering ASCII capitals
            iz j = tk->i;
            while (j < n) {
                u8 b = s[j];
                if (b == '\t' || b == '\n' || b == '\f' || b == ' ' || b == '/' || b == '>' || !b) break;
                j++;
            }
            if (j > tk->i) {
                GROW(tk->t, tk->name.data, tk->name.cap, tk->name.len + (j - tk->i));
                for (iz k = tk->i; k < j; k++) tk->name.data[tk->name.len++] = (char)gal_lower_(s[k]);
                tk->i = j;
            }
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            tk->i++;
            if (gal_isspace_(c)) tk->state = GAL_TS_BEFOREATTRNAME;
            else if (c == '/') tk->state = GAL_TS_SELFCLOSING;
            else if (c == '>') { gal_temittag_(tk); EMIT(tk->type); }
            else { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->name, GAL_FFFD, 3); }
            break;
        }
        case GAL_TS_RCDATALT:
        case GAL_TS_RAWTEXTLT:
            if (c == '/') {
                tk->i++;
                tk->tmp.len = 0;
                tk->state = tk->state == GAL_TS_RCDATALT ? GAL_TS_RCDATAENDOPEN : GAL_TS_RAWTEXTENDOPEN;
            } else {
                gal_tchar_(tk, '<');
                tk->state = tk->state == GAL_TS_RCDATALT ? GAL_TS_RCDATA : GAL_TS_RAWTEXT;
            }
            break;
        case GAL_TS_RCDATAENDOPEN:
        case GAL_TS_RAWTEXTENDOPEN:
        case GAL_TS_SCRIPTENDOPEN:
        case GAL_TS_ESCENDOPEN: {
            i32 st = tk->state;
            if (c != GAL_TEOF && gal_isalpha_(c)) {
                gal_tnewtag_(tk, GAL_TK_END);
                tk->state = st + 1;   // the matching end tag name state
            } else {
                gal_tchars_(tk, "</", 2);
                tk->state = st == GAL_TS_RCDATAENDOPEN ? GAL_TS_RCDATA :
                            st == GAL_TS_RAWTEXTENDOPEN ? GAL_TS_RAWTEXT :
                            st == GAL_TS_SCRIPTENDOPEN ? GAL_TS_SCRIPT : GAL_TS_ESC;
            }
            break;
        }
        case GAL_TS_RCDATAENDNAME:
        case GAL_TS_RAWTEXTENDNAME:
        case GAL_TS_SCRIPTENDNAME:
        case GAL_TS_ESCENDNAME: {
            i32 st = tk->state;
            if (c != GAL_TEOF && gal_isalpha_(c)) {
                tk->i++;
                gal_bputc_(tk->t, &tk->name, (char)gal_lower_((u8)c));
                gal_bputc_(tk->t, &tk->tmp, (char)c);
                break;
            }
            if (gal_tappropriate_(tk) && (gal_isspace_(c) || c == '/' || c == '>')) {
                tk->i++;
                if (c == '>') { gal_temittag_(tk); EMIT(GAL_TK_END); }
                tk->state = c == '/' ? GAL_TS_SELFCLOSING : GAL_TS_BEFOREATTRNAME;
                break;
            }
            gal_tchars_(tk, "</", 2);
            gal_tchars_(tk, tk->tmp.data, tk->tmp.len);
            tk->state = st == GAL_TS_RCDATAENDNAME ? GAL_TS_RCDATA :
                        st == GAL_TS_RAWTEXTENDNAME ? GAL_TS_RAWTEXT :
                        st == GAL_TS_SCRIPTENDNAME ? GAL_TS_SCRIPT : GAL_TS_ESC;
            break;
        }
        case GAL_TS_SCRIPTLT:
            if (c == '/') { tk->i++; tk->tmp.len = 0; tk->state = GAL_TS_SCRIPTENDOPEN; }
            else if (c == '!') { tk->i++; tk->state = GAL_TS_ESCSTART; gal_tchars_(tk, "<!", 2); }
            else { gal_tchar_(tk, '<'); tk->state = GAL_TS_SCRIPT; }
            break;
        case GAL_TS_ESCSTART:
        case GAL_TS_ESCSTARTDASH:
            if (c == '-') {
                tk->i++;
                gal_tchar_(tk, '-');
                tk->state = tk->state == GAL_TS_ESCSTART ? GAL_TS_ESCSTARTDASH : GAL_TS_ESCDASHDASH;
            } else {
                tk->state = GAL_TS_SCRIPT;
            }
            break;
        case GAL_TS_ESC:
        case GAL_TS_ESCDASH:
        case GAL_TS_ESCDASHDASH: {
            i32 st = tk->state;
            if (st == GAL_TS_ESC) {
                iz j = tk->i;
                while (j < n && s[j] != '-' && s[j] != '<' && s[j]) j++;
                gal_tslice_(tk, tk->i, j - tk->i);
                tk->i = j;
                c = C;
            }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-script-html-comment-like-text"); EMITEOF(); }
            if (c == '<') {
                if (gal_thaschars_(tk)) return GAL_TK_CHARS;
                tk->i++;
                tk->state = GAL_TS_ESCLT;
                break;
            }
            tk->i++;
            if (c == '-') {
                gal_tchar_(tk, '-');
                tk->state = st == GAL_TS_ESC ? GAL_TS_ESCDASH : GAL_TS_ESCDASHDASH;
            } else if (c == '>' && st == GAL_TS_ESCDASHDASH) {
                gal_tchar_(tk, '>');
                tk->state = GAL_TS_SCRIPT;
            } else if (c == 0) {
                gal_terr_(tk, "unexpected-null-character");
                gal_tchars_(tk, GAL_FFFD, 3);
                tk->state = GAL_TS_ESC;
            } else {
                gal_tslice_(tk, tk->i - 1, 1);
                tk->state = GAL_TS_ESC;
            }
            break;
        }
        case GAL_TS_ESCLT:
            if (c == '/') { tk->i++; tk->tmp.len = 0; tk->state = GAL_TS_ESCENDOPEN; }
            else if (c != GAL_TEOF && gal_isalpha_(c)) { tk->tmp.len = 0; gal_tchar_(tk, '<'); tk->state = GAL_TS_DESCSTART; }
            else { gal_tchar_(tk, '<'); tk->state = GAL_TS_ESC; }
            break;
        case GAL_TS_DESCSTART:
        case GAL_TS_DESCEND:
            if (gal_isspace_(c) || c == '/' || c == '>') {
                tk->i++;
                b32 isscript = gal_streq_((gal_str){tk->tmp.data, tk->tmp.len}, S("script"));
                if (tk->state == GAL_TS_DESCSTART) tk->state = isscript ? GAL_TS_DESC : GAL_TS_ESC;
                else tk->state = isscript ? GAL_TS_ESC : GAL_TS_DESC;
                gal_tchar_(tk, (char)c);
            } else if (c != GAL_TEOF && gal_isalpha_(c)) {
                tk->i++;
                gal_bputc_(tk->t, &tk->tmp, (char)gal_lower_((u8)c));
                gal_tchar_(tk, (char)c);
            } else {
                tk->state = tk->state == GAL_TS_DESCSTART ? GAL_TS_ESC : GAL_TS_DESC;
            }
            break;
        case GAL_TS_DESC:
        case GAL_TS_DESCDASH:
        case GAL_TS_DESCDASHDASH: {
            i32 st = tk->state;
            if (st == GAL_TS_DESC) {
                iz j = tk->i;
                while (j < n && s[j] != '-' && s[j] != '<' && s[j]) j++;
                gal_tslice_(tk, tk->i, j - tk->i);
                tk->i = j;
                c = C;
            }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-script-html-comment-like-text"); EMITEOF(); }
            tk->i++;
            if (c == '-') {
                gal_tchar_(tk, '-');
                tk->state = st == GAL_TS_DESC ? GAL_TS_DESCDASH : GAL_TS_DESCDASHDASH;
            } else if (c == '<') {
                gal_tchar_(tk, '<');
                tk->state = GAL_TS_DESCLT;
            } else if (c == '>' && st == GAL_TS_DESCDASHDASH) {
                gal_tchar_(tk, '>');
                tk->state = GAL_TS_SCRIPT;
            } else if (c == 0) {
                gal_terr_(tk, "unexpected-null-character");
                gal_tchars_(tk, GAL_FFFD, 3);
                tk->state = GAL_TS_DESC;
            } else {
                gal_tslice_(tk, tk->i - 1, 1);
                tk->state = GAL_TS_DESC;
            }
            break;
        }
        case GAL_TS_DESCLT:
            if (c == '/') { tk->i++; tk->tmp.len = 0; gal_tchar_(tk, '/'); tk->state = GAL_TS_DESCEND; }
            else tk->state = GAL_TS_DESC;
            break;
        case GAL_TS_BEFOREATTRNAME:
            if (gal_isspace_(c)) { tk->i++; break; }
            if (c == '/' || c == '>' || c == GAL_TEOF) { tk->state = GAL_TS_AFTERATTRNAME; break; }
            gal_tnewattr_(tk);
            if (c == '=') {
                gal_terr_(tk, "unexpected-equals-sign-before-attribute-name");
                tk->i++;
                gal_bputc_(tk->t, &tk->tb, '=');
            }
            tk->state = GAL_TS_ATTRNAME;
            break;
        case GAL_TS_ATTRNAME: {
            iz j = tk->i;
            while (j < n) {
                u8 b = s[j];
                if (b == '\t' || b == '\n' || b == '\f' || b == ' ' || b == '/' || b == '>' ||
                    b == '=' || !b || b == '"' || b == '\'' || b == '<') break;
                j++;
            }
            if (j > tk->i) {
                GROW(tk->t, tk->tb.data, tk->tb.cap, tk->tb.len + (j - tk->i));
                for (iz k = tk->i; k < j; k++) tk->tb.data[tk->tb.len++] = (char)gal_lower_(s[k]);
                tk->i = j;
            }
            c = C;
            if (c == GAL_TEOF || gal_isspace_(c) || c == '/' || c == '>') {
                gal_tattrdone_(tk);
                tk->state = GAL_TS_AFTERATTRNAME;
                break;
            }
            tk->i++;
            if (c == '=') { gal_tattrdone_(tk); tk->state = GAL_TS_BEFOREATTRVALUE; }
            else if (c == 0) { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3); }
            else { gal_terr_(tk, "unexpected-character-in-attribute-name"); gal_bputc_(tk->t, &tk->tb, (char)c); }
            break;
        }
        case GAL_TS_AFTERATTRNAME:
            if (gal_isspace_(c)) { tk->i++; break; }
            if (c == '/') { tk->i++; tk->state = GAL_TS_SELFCLOSING; break; }
            if (c == '=') { tk->i++; tk->state = GAL_TS_BEFOREATTRVALUE; break; }
            if (c == '>') { tk->i++; gal_temittag_(tk); EMIT(tk->type); }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            gal_tattrvalend_(tk);
            gal_tnewattr_(tk);
            tk->state = GAL_TS_ATTRNAME;
            break;
        case GAL_TS_BEFOREATTRVALUE:
            if (gal_isspace_(c)) { tk->i++; break; }
            if (c == '"') { tk->i++; tk->state = GAL_TS_ATTRVALUEDQ; break; }
            if (c == '\'') { tk->i++; tk->state = GAL_TS_ATTRVALUESQ; break; }
            if (c == '>') {
                tk->i++;
                gal_terr_(tk, "missing-attribute-value");
                gal_temittag_(tk);
                EMIT(tk->type);
            }
            tk->state = GAL_TS_ATTRVALUEUQ;
            break;
        case GAL_TS_ATTRVALUEDQ:
        case GAL_TS_ATTRVALUESQ: {
            u8 q = tk->state == GAL_TS_ATTRVALUEDQ ? '"' : '\'';
            iz j = tk->i;
            while (j < n && s[j] != q && s[j] != '&' && s[j]) j++;
            gal_bput_(tk->t, &tk->tb, (char const *)s + tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            tk->i++;
            if (c == q) { gal_tattrvalend_(tk); tk->state = GAL_TS_AFTERATTRVALUEQ; }
            else if (c == '&') gal_tcharref_(tk, 1);
            else { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3); }
            break;
        }
        case GAL_TS_ATTRVALUEUQ: {
            iz j = tk->i;
            while (j < n) {
                u8 b = s[j];
                if (b == '\t' || b == '\n' || b == '\f' || b == ' ' || b == '&' || b == '>' || !b ||
                    b == '"' || b == '\'' || b == '<' || b == '=' || b == '`') break;
                j++;
            }
            gal_bput_(tk->t, &tk->tb, (char const *)s + tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            tk->i++;
            if (gal_isspace_(c)) { gal_tattrvalend_(tk); tk->state = GAL_TS_BEFOREATTRNAME; }
            else if (c == '&') gal_tcharref_(tk, 1);
            else if (c == '>') { gal_temittag_(tk); EMIT(tk->type); }
            else if (c == 0) { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3); }
            else { gal_terr_(tk, "unexpected-character-in-unquoted-attribute-value"); gal_bputc_(tk->t, &tk->tb, (char)c); }
            break;
        }
        case GAL_TS_AFTERATTRVALUEQ:
            if (gal_isspace_(c)) { tk->i++; tk->state = GAL_TS_BEFOREATTRNAME; break; }
            if (c == '/') { tk->i++; tk->state = GAL_TS_SELFCLOSING; break; }
            if (c == '>') { tk->i++; gal_temittag_(tk); EMIT(tk->type); }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            gal_terr_(tk, "missing-whitespace-between-attributes");
            tk->state = GAL_TS_BEFOREATTRNAME;
            break;
        case GAL_TS_SELFCLOSING:
            if (c == '>') { tk->i++; tk->selfclosing = 1; gal_temittag_(tk); EMIT(tk->type); }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            gal_terr_(tk, "unexpected-solidus-in-tag");
            tk->state = GAL_TS_BEFOREATTRNAME;
            break;
        case GAL_TS_BOGUSCOMMENT: {
            iz j = tk->i;
            while (j < n && s[j] != '>' && s[j]) j++;
            gal_bput_(tk->t, &tk->tb, (char const *)s + tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            tk->i++;
            if (c == '>') { tk->state = GAL_TS_DATA; EMIT(GAL_TK_COMMENT); }
            gal_terr_(tk, "unexpected-null-character");
            gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3);
            break;
        }
        case GAL_TS_MARKUPOPEN:
            if (gal_tlookahead_(tk, "--", 0)) {
                tk->i += 2;
                gal_tnewcomment_(tk);
                tk->state = GAL_TS_COMMENTSTART;
            } else if (gal_tlookahead_(tk, "doctype", 1)) {
                tk->i += 7;
                tk->state = GAL_TS_DOCTYPE;
            } else if (gal_tlookahead_(tk, "[CDATA[", 0)) {
                tk->i += 7;
                if (tk->foreign) {
                    tk->state = GAL_TS_CDATA;
                } else {
                    gal_terr_(tk, "cdata-in-html-content");
                    gal_tnewcomment_(tk);
                    gal_bput_(tk->t, &tk->tb, "[CDATA[", 7);
                    tk->state = GAL_TS_BOGUSCOMMENT;
                }
            } else {
                gal_terr_(tk, "incorrectly-opened-comment");
                gal_tnewcomment_(tk);
                tk->state = GAL_TS_BOGUSCOMMENT;
            }
            break;
        case GAL_TS_COMMENTSTART:
            if (c == '-') { tk->i++; tk->state = GAL_TS_COMMENTSTARTDASH; }
            else if (c == '>') { tk->i++; gal_terr_(tk, "abrupt-closing-of-empty-comment"); tk->state = GAL_TS_DATA; EMIT(GAL_TK_COMMENT); }
            else tk->state = GAL_TS_COMMENT;
            break;
        case GAL_TS_COMMENTSTARTDASH:
            if (c == '-') { tk->i++; tk->state = GAL_TS_COMMENTEND; }
            else if (c == '>') { tk->i++; gal_terr_(tk, "abrupt-closing-of-empty-comment"); tk->state = GAL_TS_DATA; EMIT(GAL_TK_COMMENT); }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-comment"); tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            else { gal_bputc_(tk->t, &tk->tb, '-'); tk->state = GAL_TS_COMMENT; }
            break;
        case GAL_TS_COMMENT: {
            iz j = tk->i;
            while (j < n && s[j] != '<' && s[j] != '-' && s[j]) j++;
            gal_bput_(tk->t, &tk->tb, (char const *)s + tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-comment"); tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            tk->i++;
            if (c == '<') { gal_bputc_(tk->t, &tk->tb, '<'); tk->state = GAL_TS_COMMENTLT; }
            else if (c == '-') tk->state = GAL_TS_COMMENTENDDASH;
            else { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3); }
            break;
        }
        case GAL_TS_COMMENTLT:
            if (c == '!') { tk->i++; gal_bputc_(tk->t, &tk->tb, '!'); tk->state = GAL_TS_COMMENTLTBANG; }
            else if (c == '<') { tk->i++; gal_bputc_(tk->t, &tk->tb, '<'); }
            else tk->state = GAL_TS_COMMENT;
            break;
        case GAL_TS_COMMENTLTBANG:
            if (c == '-') { tk->i++; tk->state = GAL_TS_COMMENTLTBANGDASH; }
            else tk->state = GAL_TS_COMMENT;
            break;
        case GAL_TS_COMMENTLTBANGDASH:
            if (c == '-') { tk->i++; tk->state = GAL_TS_COMMENTLTBANGDASHDASH; }
            else tk->state = GAL_TS_COMMENTENDDASH;
            break;
        case GAL_TS_COMMENTLTBANGDASHDASH:
            if (c != '>' && c != GAL_TEOF) gal_terr_(tk, "nested-comment");
            tk->state = GAL_TS_COMMENTEND;
            break;
        case GAL_TS_COMMENTENDDASH:
            if (c == '-') { tk->i++; tk->state = GAL_TS_COMMENTEND; }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-comment"); tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            else { gal_bputc_(tk->t, &tk->tb, '-'); tk->state = GAL_TS_COMMENT; }
            break;
        case GAL_TS_COMMENTEND:
            if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; EMIT(GAL_TK_COMMENT); }
            else if (c == '!') { tk->i++; tk->state = GAL_TS_COMMENTENDBANG; }
            else if (c == '-') { tk->i++; gal_bputc_(tk->t, &tk->tb, '-'); }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-comment"); tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            else { gal_bput_(tk->t, &tk->tb, "--", 2); tk->state = GAL_TS_COMMENT; }
            break;
        case GAL_TS_COMMENTENDBANG:
            if (c == '-') { tk->i++; gal_bput_(tk->t, &tk->tb, "--!", 3); tk->state = GAL_TS_COMMENTENDDASH; }
            else if (c == '>') { tk->i++; gal_terr_(tk, "incorrectly-closed-comment"); tk->state = GAL_TS_DATA; EMIT(GAL_TK_COMMENT); }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-comment"); tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            else { gal_bput_(tk->t, &tk->tb, "--!", 3); tk->state = GAL_TS_COMMENT; }
            break;
        case GAL_TS_DOCTYPE:
            if (gal_isspace_(c)) { tk->i++; tk->state = GAL_TS_BEFOREDOCTYPENAME; }
            else if (c == '>') tk->state = GAL_TS_BEFOREDOCTYPENAME;
            else if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                gal_tnewdoctype_(tk);
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            } else {
                gal_terr_(tk, "missing-whitespace-before-doctype-name");
                tk->state = GAL_TS_BEFOREDOCTYPENAME;
            }
            break;
        case GAL_TS_BEFOREDOCTYPENAME:
            if (gal_isspace_(c)) { tk->i++; break; }
            gal_tnewdoctype_(tk);
            if (c == '>') {
                tk->i++;
                gal_terr_(tk, "missing-doctype-name");
                tk->quirks = 1;
                tk->state = GAL_TS_DATA;
                return GAL_TK_DOCTYPE;
            }
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            tk->hasname = 1;
            tk->state = GAL_TS_DOCTYPENAME;
            break;
        case GAL_TS_DOCTYPENAME:
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            tk->i++;
            if (gal_isspace_(c)) tk->state = GAL_TS_AFTERDOCTYPENAME;
            else if (c == '>') { tk->state = GAL_TS_DATA; return GAL_TK_DOCTYPE; }
            else if (c == 0) { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->name, GAL_FFFD, 3); }
            else gal_bputc_(tk->t, &tk->name, (char)gal_lower_((u8)c));
            break;
        case GAL_TS_AFTERDOCTYPENAME:
            if (gal_isspace_(c)) { tk->i++; break; }
            if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; return GAL_TK_DOCTYPE; }
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            if (gal_tlookahead_(tk, "public", 1)) { tk->i += 6; tk->state = GAL_TS_AFTERDOCTYPEPUBKW; }
            else if (gal_tlookahead_(tk, "system", 1)) { tk->i += 6; tk->state = GAL_TS_AFTERDOCTYPESYSKW; }
            else {
                gal_terr_(tk, "invalid-character-sequence-after-doctype-name");
                tk->quirks = 1;
                tk->state = GAL_TS_BOGUSDOCTYPE;
            }
            break;
        case GAL_TS_AFTERDOCTYPEPUBKW:
        case GAL_TS_AFTERDOCTYPESYSKW:
        case GAL_TS_BEFOREDOCTYPEPUB:
        case GAL_TS_BEFOREDOCTYPESYS: {
            i32 st = tk->state;
            b32 pub = st == GAL_TS_AFTERDOCTYPEPUBKW || st == GAL_TS_BEFOREDOCTYPEPUB;
            b32 kw = st == GAL_TS_AFTERDOCTYPEPUBKW || st == GAL_TS_AFTERDOCTYPESYSKW;
            if (gal_isspace_(c)) {
                tk->i++;
                if (kw) tk->state = pub ? GAL_TS_BEFOREDOCTYPEPUB : GAL_TS_BEFOREDOCTYPESYS;
                break;
            }
            if (c == '"' || c == '\'') {
                tk->i++;
                if (kw) gal_terr_(tk, pub ? "missing-whitespace-after-doctype-public-keyword"
                                          : "missing-whitespace-after-doctype-system-keyword");
                if (pub) { tk->haspub = 1; tk->pub = tk->tb.len; tk->publen = 0; }
                else { tk->hassys = 1; tk->sys = tk->tb.len; tk->syslen = 0; }
                tk->state = pub ? (c == '"' ? GAL_TS_DOCTYPEPUBDQ : GAL_TS_DOCTYPEPUBSQ)
                                : (c == '"' ? GAL_TS_DOCTYPESYSDQ : GAL_TS_DOCTYPESYSSQ);
                break;
            }
            if (c == '>') {
                tk->i++;
                gal_terr_(tk, pub ? "missing-doctype-public-identifier" : "missing-doctype-system-identifier");
                tk->quirks = 1;
                tk->state = GAL_TS_DATA;
                return GAL_TK_DOCTYPE;
            }
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            gal_terr_(tk, pub ? "missing-quote-before-doctype-public-identifier"
                              : "missing-quote-before-doctype-system-identifier");
            tk->quirks = 1;
            tk->state = GAL_TS_BOGUSDOCTYPE;
            break;
        }
        case GAL_TS_DOCTYPEPUBDQ:
        case GAL_TS_DOCTYPEPUBSQ:
        case GAL_TS_DOCTYPESYSDQ:
        case GAL_TS_DOCTYPESYSSQ: {
            i32 st = tk->state;
            b32 pub = st == GAL_TS_DOCTYPEPUBDQ || st == GAL_TS_DOCTYPEPUBSQ;
            u8 q = st == GAL_TS_DOCTYPEPUBDQ || st == GAL_TS_DOCTYPESYSDQ ? '"' : '\'';
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            tk->i++;
            if (c == q) {
                tk->state = pub ? GAL_TS_AFTERDOCTYPEPUB : GAL_TS_AFTERDOCTYPESYS;
            } else if (c == '>') {
                gal_terr_(tk, pub ? "abrupt-doctype-public-identifier" : "abrupt-doctype-system-identifier");
                tk->quirks = 1;
                tk->state = GAL_TS_DATA;
                return GAL_TK_DOCTYPE;
            } else {
                if (c == 0) { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3); }
                else gal_bputc_(tk->t, &tk->tb, (char)c);
                if (pub) tk->publen = tk->tb.len - tk->pub;
                else tk->syslen = tk->tb.len - tk->sys;
            }
            break;
        }
        case GAL_TS_AFTERDOCTYPEPUB:
        case GAL_TS_BETWEENDOCTYPEIDS: {
            b32 after = tk->state == GAL_TS_AFTERDOCTYPEPUB;
            if (gal_isspace_(c)) { tk->i++; tk->state = GAL_TS_BETWEENDOCTYPEIDS; break; }
            if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; return GAL_TK_DOCTYPE; }
            if (c == '"' || c == '\'') {
                tk->i++;
                if (after) gal_terr_(tk, "missing-whitespace-between-doctype-public-and-system-identifiers");
                tk->hassys = 1;
                tk->sys = tk->tb.len;
                tk->syslen = 0;
                tk->state = c == '"' ? GAL_TS_DOCTYPESYSDQ : GAL_TS_DOCTYPESYSSQ;
                break;
            }
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            gal_terr_(tk, "missing-quote-before-doctype-system-identifier");
            tk->quirks = 1;
            tk->state = GAL_TS_BOGUSDOCTYPE;
            break;
        }
        case GAL_TS_AFTERDOCTYPESYS:
            if (gal_isspace_(c)) { tk->i++; break; }
            if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; return GAL_TK_DOCTYPE; }
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            gal_terr_(tk, "unexpected-character-after-doctype-system-identifier");
            tk->state = GAL_TS_BOGUSDOCTYPE;
            break;
        case GAL_TS_BOGUSDOCTYPE:
            if (c == GAL_TEOF) { tk->pending = GAL_TK_EOF; return GAL_TK_DOCTYPE; }
            tk->i++;
            if (c == '>') { tk->state = GAL_TS_DATA; return GAL_TK_DOCTYPE; }
            if (c == 0) gal_terr_(tk, "unexpected-null-character");
            break;
        case GAL_TS_CDATA: {
            iz j = tk->i;
            while (j < n && s[j] != ']') j++;
            gal_tslice_(tk, tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-cdata"); EMITEOF(); }
            tk->i++;
            tk->state = GAL_TS_CDATABRACKET;
            break;
        }
        case GAL_TS_CDATABRACKET:
            if (c == ']') { tk->i++; tk->state = GAL_TS_CDATAEND; }
            else { gal_tchar_(tk, ']'); tk->state = GAL_TS_CDATA; }
            break;
        case GAL_TS_CDATAEND:
            if (c == ']') { tk->i++; gal_tchar_(tk, ']'); }
            else if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; }
            else { gal_tchars_(tk, "]]", 2); tk->state = GAL_TS_CDATA; }
            break;
        case GAL_TS_PIOPEN:
            if (c != GAL_TEOF && (gal_isalpha_(c) || c == '_')) { tk->state = GAL_TS_PITARGET; break; }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-processing-instruction"); EMITEOF(); }
            gal_terr_(tk, "invalid-first-character-of-processing-instruction-target");
            gal_tnewcomment_(tk);
            gal_bputc_(tk->t, &tk->tb, '?');
            tk->state = GAL_TS_BOGUSCOMMENT;
            break;
        case GAL_TS_PITARGET:
            if (gal_isspace_(c) || c == '?' || c == '>') {
                gal_str tg = {tk->tmp.data, tk->tmp.len};
                if (gal_strieq_(tg, S("xml")) || gal_strieq_(tg, S("xml-stylesheet"))) {
                    gal_terr_(tk, "disallowed-processing-instruction-target");
                    gal_tnewcomment_(tk);
                    gal_bputc_(tk->t, &tk->tb, '?');
                    gal_bput_(tk->t, &tk->tb, tk->tmp.data, tk->tmp.len);
                    tk->state = GAL_TS_BOGUSCOMMENT;
                    break;
                }
                tk->type = GAL_TK_PI;
                tk->name.len = 0;
                gal_bput_(tk->t, &tk->name, tk->tmp.data, tk->tmp.len);
                tk->tb.len = 0;
                tk->state = GAL_TS_AFTERPITARGET;
                break;
            }
            if (c != GAL_TEOF && (gal_isalnum_(c) || c == '-' || c == '_')) {
                tk->i++;
                gal_bputc_(tk->t, &tk->tmp, (char)c);
                break;
            }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-processing-instruction"); EMITEOF(); }
            gal_terr_(tk, "invalid-processing-instruction-target");
            gal_tnewcomment_(tk);
            gal_bputc_(tk->t, &tk->tb, '?');
            gal_bput_(tk->t, &tk->tb, tk->tmp.data, tk->tmp.len);
            tk->state = GAL_TS_BOGUSCOMMENT;
            break;
        case GAL_TS_AFTERPITARGET:
            if (gal_isspace_(c)) { tk->i++; break; }
            tk->state = GAL_TS_PIDATA;
            break;
        case GAL_TS_PIDATA: {
            iz j = tk->i;
            while (j < n && s[j] != '?' && s[j] != '>') j++;
            gal_bput_(tk->t, &tk->tb, (char const *)s + tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-processing-instruction"); EMITEOF(); }
            tk->i++;
            if (c == '?') tk->state = GAL_TS_PIQUESTION;
            else { tk->state = GAL_TS_DATA; EMIT(GAL_TK_PI); }
            break;
        }
        case GAL_TS_PIQUESTION:
            if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; EMIT(GAL_TK_PI); }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-processing-instruction"); EMITEOF(); }
            gal_bputc_(tk->t, &tk->tb, '?');
            tk->state = GAL_TS_PIDATA;
            break;
        }
    }
#undef C
#undef EMIT
#undef EMITEOF
}

// The characters of the current character token.
static gal_str gal_tcharsof_(gal_tok *tk)
{
    gal_str r;
    if (tk->cl) { r.data = (char const *)tk->s + tk->cs; r.len = tk->cl; }
    else { r.data = tk->cb.data; r.len = tk->cb.len; }
    return r;
}

static void gal_tinit_(gal_tok *tk, gal_t *t, gal_str in)
{
    gal_zero_(tk, (iz)sizeof(*tk));
    tk->t = t;
    tk->s = (u8 const *)in.data;
    tk->n = in.len;
}

// ----------------------------------------------------------------------
// The tokenizer alone (gal_html_tokens)
// ----------------------------------------------------------------------

typedef struct {
    gal_t    t;
    gal_str  html, last;
    i32      state;
    void   (*fn)(void *, gal_token const *);
    void    *u;
    i32      nerrors;
} gal_tokrun;

static void gal_tokrun_(void *arg)
{
    gal_tokrun *R = (gal_tokrun *)arg;
    gal_t *t = &R->t;
    gal_tok tk;
    gal_tinit_(&tk, t, gal_hprep_(t, R->html, 0));
    static i32 const map[] = {GAL_TS_DATA, GAL_TS_RCDATA, GAL_TS_RAWTEXT, GAL_TS_SCRIPT,
                              GAL_TS_PLAINTEXT, GAL_TS_CDATA};
    tk.state = R->state >= 0 && R->state < countof(map) ? map[R->state] : GAL_TS_DATA;
    gal_bputs_(t, &tk.last, R->last);
    gal_str *pairs = 0;
    i32 npairs = 0, cpairs = 0;
    for (;;) {
        i32 ty = gal_tnext_(&tk);
        gal_token o;
        gal_zero_(&o, (iz)sizeof(o));
        o.type = ty;
        switch (ty) {
        case GAL_TK_CHARS:
            o.data = gal_tcharsof_(&tk);
            break;
        case GAL_TK_START:
        case GAL_TK_END:
            o.name.data = tk.name.data; o.name.len = tk.name.len;
            npairs = 0;
            for (i32 k = 0; k < tk.nattrs; k++) {
                gal_tattr *a = &tk.attrs[k];
                if (a->drop) continue;
                gal_str nm = {tk.tb.data + a->name, a->namelen};
                gal_str va = {tk.tb.data + a->value, a->valuelen};
                *PUSH(t, pairs, npairs, cpairs) = nm;
                *PUSH(t, pairs, npairs, cpairs) = va;
            }
            o.attrs = pairs;
            o.nattrs = npairs / 2;
            o.selfclosing = tk.selfclosing;
            break;
        case GAL_TK_COMMENT:
            o.data.data = tk.tb.data; o.data.len = tk.tb.len;
            break;
        case GAL_TK_PI:
            o.name.data = tk.name.data; o.name.len = tk.name.len;
            o.data.data = tk.tb.data; o.data.len = tk.tb.len;
            break;
        case GAL_TK_DOCTYPE:
            o.name.data = tk.name.data; o.name.len = tk.name.len;
            o.hasname = tk.hasname;
            o.haspub = tk.haspub;
            o.hassys = tk.hassys;
            o.pub.data = tk.tb.data + tk.pub; o.pub.len = tk.publen;
            o.sys.data = tk.tb.data + tk.sys; o.sys.len = tk.syslen;
            o.quirks = tk.quirks;
            break;
        }
        if (o.name.len == 0) o.name.data = "";
        if (o.data.len == 0) o.data.data = "";
        if (o.pub.len == 0) o.pub.data = "";
        if (o.sys.len == 0) o.sys.data = "";
        R->fn(R->u, &o);
        if (ty == GAL_TK_EOF) break;
    }
    R->nerrors = tk.nerrors;
}

int32_t gal_html_tokens(gal_ctx *cx, gal_arena *a, gal_str html, int32_t state,
                        gal_str last, void (*fn)(void *u, gal_token const *), void *u)
{
    if (!cx || !a || !fn || html.len < 0) return -1;
    gal_tokrun R;
    gal_zero_(&R, (iz)sizeof(R));
    R.t.cx = cx;
    R.t.arena = a;
    R.html = html;
    R.last = last;
    R.state = state;
    R.fn = fn;
    R.u = u;
    if (!gal_run_(&R.t, &cx->host, gal_tokrun_, &R)) return -1;
    return R.nerrors;
}

// ----------------------------------------------------------------------
// HTML: tree construction
// ----------------------------------------------------------------------

enum {
    GAL_IM_INITIAL, GAL_IM_BEFOREHTML, GAL_IM_BEFOREHEAD, GAL_IM_INHEAD,
    GAL_IM_INHEADNOSCRIPT, GAL_IM_AFTERHEAD, GAL_IM_INBODY, GAL_IM_TEXT,
    GAL_IM_INTABLE, GAL_IM_INTABLETEXT, GAL_IM_INCAPTION, GAL_IM_INCOLGROUP,
    GAL_IM_INTBODY, GAL_IM_INROW, GAL_IM_INCELL, GAL_IM_INTEMPLATE,
    GAL_IM_AFTERBODY, GAL_IM_INFRAMESET, GAL_IM_AFTERFRAMESET,
    GAL_IM_AFTERAFTERBODY, GAL_IM_AFTERAFTERFRAMESET,
};

// Character runs given to the insertion modes are all of one class.
enum { GAL_CC_WS, GAL_CC_NUL, GAL_CC_OTHER };

// Scopes for "has an element in scope".
enum { GAL_SC_DEFAULT, GAL_SC_LIST, GAL_SC_BUTTON, GAL_SC_TABLE };

// The stack of open elements holds at most GAL_MAX_DEPTH elements. Start
// tags that would push past GAL_HFULL elements are inserted as childless
// elements and counted (p->over); the next end tags only uncount them.
// Content past the limit thus lands in the deepest open element, and no
// stack walk is longer than GAL_MAX_DEPTH. The slack below the capacity
// covers the few elements one token can push implicitly (tbody, tr).
#define GAL_HFULL (GAL_MAX_DEPTH - 8)
// The list of active formatting elements is capped the same way.
#define GAL_HAFEMAX (GAL_MAX_DEPTH * 2)

typedef struct gal_hp gal_hp;
struct gal_hp {
    gal_t   *t;
    gal_doc *d;
    gal_tok  tk;
    i32      mode, orig;
    i32     *st;  i32 nst;          // stack of open elements, st[0] the html element
    i32      over;                  // start tags counted past the depth limit
    i32     *afe; i32 nafe;         // active formatting elements; 0 is a marker
    i32     *tm;  i32 ntm;          // stack of template insertion modes
    i32      head, form;
    b32      fsok, foster, scripting, skiplf, srcdoc;
    i32      ctx;                   // fragment context element (detached), or 0
    i32      root;                  // fragment: the root html element
    u8      *mk;  i32 cmk;          // per node: 1 on the stack, 2 in the formatting list
    gal_buf  ttext;                 // pending table characters
    b32      hassc;                 // a selectedcontent element was made
    // the token being processed
    i32      ty;
    gal_atom tag;                   // start and end tags
    gal_str  cs;                    // characters
    i32      cc;                    // their class
};

#define GAL_ONSTACK 1
#define GAL_INAFE   2
#define NODE(x) (p->d->nodes[x])

static b32 gal_his_(gal_hp *p, i32 n, gal_atom a) { return n && NODE(n).ns == GAL_NS_HTML && NODE(n).name == a; }
static i32 gal_hcur_(gal_hp *p) { return p->nst ? p->st[p->nst-1] : 0; }
static i32 gal_hadjcur_(gal_hp *p) { return p->ctx && p->nst == 1 ? p->ctx : gal_hcur_(p); }

static void gal_herr_(gal_hp *p, char const *what) { gal_terr_(&p->tk, what); }

static void gal_hmkgrow_(gal_hp *p)
{
    if (p->d->nnodes > p->cmk) GROW(p->t, p->mk, p->cmk, p->d->nnodes);
}

static void gal_hpush_(gal_hp *p, i32 n)
{
    if (p->nst >= GAL_MAX_DEPTH) { p->over++; return; }
    p->st[p->nst++] = n;
    p->mk[n] |= GAL_ONSTACK;
}

static void gal_hpop_(gal_hp *p)
{
    if (!p->nst) return;
    i32 n = p->st[--p->nst];
    p->mk[n] &= (u8)~GAL_ONSTACK;
}

// Pop until node n has been popped.
static void gal_hpopto_(gal_hp *p, i32 n)
{
    while (p->nst) {
        i32 c = p->st[p->nst-1];
        gal_hpop_(p);
        if (c == n) break;
    }
}

// Pop until an HTML element named a has been popped.
static void gal_hpopname_(gal_hp *p, gal_atom a)
{
    while (p->nst) {
        i32 c = p->st[p->nst-1];
        gal_hpop_(p);
        if (gal_his_(p, c, a)) break;
    }
}

static void gal_hstackremove_(gal_hp *p, i32 n)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        if (p->st[k] != n) continue;
        gal_move_(p->st + k, p->st + k + 1, (iz)(p->nst - k - 1) * (iz)sizeof(i32));
        p->nst--;
        p->mk[n] &= (u8)~GAL_ONSTACK;
        return;
    }
}

static i32 gal_hstackindex_(gal_hp *p, i32 n)
{
    for (i32 k = p->nst - 1; k >= 0; k--) if (p->st[k] == n) return k;
    return -1;
}

// The special category.
static b32 gal_hspecial_(gal_hp *p, i32 n)
{
    gal_node *nd = &NODE(n);
    if (nd->ns == GAL_NS_HTML) {
        switch (nd->name) {
        case GAL_A_address: case GAL_A_applet: case GAL_A_area: case GAL_A_article:
        case GAL_A_aside: case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound:
        case GAL_A_blockquote: case GAL_A_body: case GAL_A_br: case GAL_A_button:
        case GAL_A_caption: case GAL_A_center: case GAL_A_col: case GAL_A_colgroup:
        case GAL_A_dd: case GAL_A_details: case GAL_A_dir: case GAL_A_div: case GAL_A_dl:
        case GAL_A_dt: case GAL_A_embed: case GAL_A_fieldset: case GAL_A_figcaption:
        case GAL_A_figure: case GAL_A_footer: case GAL_A_form: case GAL_A_frame:
        case GAL_A_frameset: case GAL_A_h1: case GAL_A_h2: case GAL_A_h3: case GAL_A_h4:
        case GAL_A_h5: case GAL_A_h6: case GAL_A_head: case GAL_A_header: case GAL_A_hgroup:
        case GAL_A_hr: case GAL_A_html: case GAL_A_iframe: case GAL_A_img: case GAL_A_input:
        case GAL_A_keygen: case GAL_A_li: case GAL_A_link: case GAL_A_listing: case GAL_A_main:
        case GAL_A_marquee: case GAL_A_menu: case GAL_A_meta: case GAL_A_nav:
        case GAL_A_noembed: case GAL_A_noframes: case GAL_A_noscript: case GAL_A_object:
        case GAL_A_ol: case GAL_A_p: case GAL_A_param: case GAL_A_plaintext: case GAL_A_pre:
        case GAL_A_script: case GAL_A_search: case GAL_A_section: case GAL_A_select:
        case GAL_A_source: case GAL_A_style: case GAL_A_summary: case GAL_A_table:
        case GAL_A_tbody: case GAL_A_td: case GAL_A_template: case GAL_A_textarea:
        case GAL_A_tfoot: case GAL_A_th: case GAL_A_thead: case GAL_A_title: case GAL_A_tr:
        case GAL_A_track: case GAL_A_ul: case GAL_A_wbr: case GAL_A_xmp:
            return 1;
        }
        return 0;
    }
    if (nd->ns == GAL_NS_MATHML) {
        return nd->name == GAL_A_mi || nd->name == GAL_A_mo || nd->name == GAL_A_mn ||
               nd->name == GAL_A_ms || nd->name == GAL_A_mtext || nd->name == GAL_A_annotation_xml;
    }
    if (nd->ns == GAL_NS_SVG) {
        return nd->name == GAL_A_foreignObject || nd->name == GAL_A_desc || nd->name == GAL_A_title;
    }
    return 0;
}

static b32 gal_hboundary_(gal_hp *p, i32 n, i32 scope)
{
    gal_node *nd = &NODE(n);
    if (scope == GAL_SC_TABLE) {
        return nd->ns == GAL_NS_HTML && (nd->name == GAL_A_html || nd->name == GAL_A_table ||
                                         nd->name == GAL_A_template);
    }
    if (nd->ns == GAL_NS_HTML) {
        switch (nd->name) {
        case GAL_A_applet: case GAL_A_caption: case GAL_A_html: case GAL_A_table:
        case GAL_A_td: case GAL_A_th: case GAL_A_marquee: case GAL_A_object:
        case GAL_A_select: case GAL_A_template:
            return 1;
        case GAL_A_ol: case GAL_A_ul: return scope == GAL_SC_LIST;
        case GAL_A_button: return scope == GAL_SC_BUTTON;
        }
        return 0;
    }
    if (nd->ns == GAL_NS_MATHML) {
        return nd->name == GAL_A_mi || nd->name == GAL_A_mo || nd->name == GAL_A_mn ||
               nd->name == GAL_A_ms || nd->name == GAL_A_mtext || nd->name == GAL_A_annotation_xml;
    }
    if (nd->ns == GAL_NS_SVG) {
        return nd->name == GAL_A_foreignObject || nd->name == GAL_A_desc || nd->name == GAL_A_title;
    }
    return 0;
}

// Has an HTML element named a in the given scope.
static b32 gal_hinscope_(gal_hp *p, gal_atom a, i32 scope)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        i32 n = p->st[k];
        if (gal_his_(p, n, a)) return 1;
        if (gal_hboundary_(p, n, scope)) return 0;
    }
    return 0;
}

// Has the node itself in (default) scope.
static b32 gal_hnodeinscope_(gal_hp *p, i32 node)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        i32 n = p->st[k];
        if (n == node) return 1;
        if (gal_hboundary_(p, n, GAL_SC_DEFAULT)) return 0;
    }
    return 0;
}

static b32 gal_hhasheading_(gal_hp *p)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        i32 n = p->st[k];
        if (NODE(n).ns == GAL_NS_HTML) {
            gal_atom a = NODE(n).name;
            if (a == GAL_A_h1 || a == GAL_A_h2 || a == GAL_A_h3 || a == GAL_A_h4 ||
                a == GAL_A_h5 || a == GAL_A_h6) return 1;
        }
        if (gal_hboundary_(p, n, GAL_SC_DEFAULT)) return 0;
    }
    return 0;
}

static b32 gal_hheading_(gal_atom a)
{
    return a == GAL_A_h1 || a == GAL_A_h2 || a == GAL_A_h3 || a == GAL_A_h4 ||
           a == GAL_A_h5 || a == GAL_A_h6;
}

static b32 gal_hhastemplate_(gal_hp *p)
{
    for (i32 k = p->nst - 1; k >= 0; k--) if (gal_his_(p, p->st[k], GAL_A_template)) return 1;
    return 0;
}

static b32 gal_himplied_(gal_atom a, b32 thorough)
{
    switch (a) {
    case GAL_A_dd: case GAL_A_dt: case GAL_A_li: case GAL_A_optgroup: case GAL_A_option:
    case GAL_A_p: case GAL_A_rb: case GAL_A_rp: case GAL_A_rt: case GAL_A_rtc:
        return 1;
    case GAL_A_caption: case GAL_A_colgroup: case GAL_A_tbody: case GAL_A_td:
    case GAL_A_tfoot: case GAL_A_th: case GAL_A_thead: case GAL_A_tr:
        return thorough;
    }
    return 0;
}

// Generate implied end tags, except for HTML elements named except.
static void gal_hgenimplied_(gal_hp *p, gal_atom except)
{
    for (;;) {
        i32 c = gal_hcur_(p);
        if (!c || NODE(c).ns != GAL_NS_HTML || NODE(c).name == except || !gal_himplied_(NODE(c).name, 0)) return;
        gal_hpop_(p);
    }
}

static void gal_hgenthorough_(gal_hp *p)
{
    for (;;) {
        i32 c = gal_hcur_(p);
        if (!c || NODE(c).ns != GAL_NS_HTML || !gal_himplied_(NODE(c).name, 1)) return;
        gal_hpop_(p);
    }
}

// Is a ancestor-or-self of b (bounded walk: trees are at most a few
// GAL_MAX_DEPTH deep while parsing).
static b32 gal_hancestor_(gal_hp *p, i32 a, i32 b)
{
    for (i32 k = 0; b && k < 4 * GAL_MAX_DEPTH + 64; k++) {
        if (a == b) return 1;
        b = NODE(b).parent;
    }
    return 0;
}

// The appropriate place for inserting a node: (*par, *ref).
static void gal_hplace_(gal_hp *p, i32 target, i32 *par, i32 *ref)
{
    if (!target) target = gal_hcur_(p);
    *ref = 0;
    *par = target;
    if (p->foster && NODE(target).ns == GAL_NS_HTML) {
        gal_atom a = NODE(target).name;
        if (a == GAL_A_table || a == GAL_A_tbody || a == GAL_A_tfoot || a == GAL_A_thead || a == GAL_A_tr) {
            i32 k = p->nst - 1;
            while (k >= 0 && !gal_his_(p, p->st[k], GAL_A_template) && !gal_his_(p, p->st[k], GAL_A_table)) k--;
            if (k < 0) { *par = p->st[0]; return; }
            i32 lt = p->st[k];
            if (gal_his_(p, lt, GAL_A_template)) { *par = lt; return; }
            if (NODE(lt).parent) { *par = NODE(lt).parent; *ref = lt; return; }
            *par = k ? p->st[k-1] : p->st[0];
        }
    }
}

// Insert a node at (par, ref), unless the document would get a second
// element or a cycle would form.
static void gal_hput_(gal_hp *p, i32 node, i32 par, i32 ref)
{
    if (!par) {
        i32 c = NODE(0).first;
        for (; c; c = NODE(c).next) if (NODE(c).type == GAL_ELEMENT && NODE(node).type == GAL_ELEMENT) return;
    }
    // only a node with children can be an ancestor of par (new nodes
    // have none, so the walk is skipped on the common path)
    if ((NODE(node).first || node == par) && gal_hancestor_(p, node, par)) return;
    if (ref && NODE(ref).parent != par) ref = 0;
    gal_insert_(p->d, par, node, ref);
}

// SVG attribute names with capitals, keyed by their lowercase form.
static char const *const gal_svgattrs_[][2] = {
    {"attributename", "attributeName"}, {"attributetype", "attributeType"},
    {"basefrequency", "baseFrequency"}, {"baseprofile", "baseProfile"},
    {"calcmode", "calcMode"}, {"clippathunits", "clipPathUnits"},
    {"diffuseconstant", "diffuseConstant"}, {"edgemode", "edgeMode"},
    {"filterunits", "filterUnits"}, {"glyphref", "glyphRef"},
    {"gradienttransform", "gradientTransform"}, {"gradientunits", "gradientUnits"},
    {"kernelmatrix", "kernelMatrix"}, {"kernelunitlength", "kernelUnitLength"},
    {"keypoints", "keyPoints"}, {"keysplines", "keySplines"}, {"keytimes", "keyTimes"},
    {"lengthadjust", "lengthAdjust"}, {"limitingconeangle", "limitingConeAngle"},
    {"markerheight", "markerHeight"}, {"markerunits", "markerUnits"},
    {"markerwidth", "markerWidth"}, {"maskcontentunits", "maskContentUnits"},
    {"maskunits", "maskUnits"}, {"numoctaves", "numOctaves"}, {"pathlength", "pathLength"},
    {"patterncontentunits", "patternContentUnits"}, {"patterntransform", "patternTransform"},
    {"patternunits", "patternUnits"}, {"pointsatx", "pointsAtX"}, {"pointsaty", "pointsAtY"},
    {"pointsatz", "pointsAtZ"}, {"preservealpha", "preserveAlpha"},
    {"preserveaspectratio", "preserveAspectRatio"}, {"primitiveunits", "primitiveUnits"},
    {"refx", "refX"}, {"refy", "refY"}, {"repeatcount", "repeatCount"},
    {"repeatdur", "repeatDur"}, {"requiredextensions", "requiredExtensions"},
    {"requiredfeatures", "requiredFeatures"}, {"specularconstant", "specularConstant"},
    {"specularexponent", "specularExponent"}, {"spreadmethod", "spreadMethod"},
    {"startoffset", "startOffset"}, {"stddeviation", "stdDeviation"},
    {"stitchtiles", "stitchTiles"}, {"surfacescale", "surfaceScale"},
    {"systemlanguage", "systemLanguage"}, {"tablevalues", "tableValues"},
    {"targetx", "targetX"}, {"targety", "targetY"}, {"textlength", "textLength"},
    {"viewbox", "viewBox"}, {"viewtarget", "viewTarget"},
    {"xchannelselector", "xChannelSelector"}, {"ychannelselector", "yChannelSelector"},
    {"zoomandpan", "zoomAndPan"},
};

// SVG element names with capitals.
static char const *const gal_svgtags_[][2] = {
    {"altglyph", "altGlyph"}, {"altglyphdef", "altGlyphDef"}, {"altglyphitem", "altGlyphItem"},
    {"animatecolor", "animateColor"}, {"animatemotion", "animateMotion"},
    {"animatetransform", "animateTransform"}, {"clippath", "clipPath"}, {"feblend", "feBlend"},
    {"fecolormatrix", "feColorMatrix"}, {"fecomponenttransfer", "feComponentTransfer"},
    {"fecomposite", "feComposite"}, {"feconvolvematrix", "feConvolveMatrix"},
    {"fediffuselighting", "feDiffuseLighting"}, {"fedisplacementmap", "feDisplacementMap"},
    {"fedistantlight", "feDistantLight"}, {"fedropshadow", "feDropShadow"}, {"feflood", "feFlood"},
    {"fefunca", "feFuncA"}, {"fefuncb", "feFuncB"}, {"fefuncg", "feFuncG"}, {"fefuncr", "feFuncR"},
    {"fegaussianblur", "feGaussianBlur"}, {"feimage", "feImage"}, {"femerge", "feMerge"},
    {"femergenode", "feMergeNode"}, {"femorphology", "feMorphology"}, {"feoffset", "feOffset"},
    {"fepointlight", "fePointLight"}, {"fespecularlighting", "feSpecularLighting"},
    {"fespotlight", "feSpotLight"}, {"fetile", "feTile"}, {"feturbulence", "feTurbulence"},
    {"foreignobject", "foreignObject"}, {"glyphref", "glyphRef"},
    {"lineargradient", "linearGradient"}, {"radialgradient", "radialGradient"},
    {"textpath", "textPath"},
};

static gal_str gal_hmap_(char const *const (*tab)[2], i32 n, gal_str s)
{
    for (i32 k = 0; k < n; k++) {
        char const *a = tab[k][0];
        iz j = 0;
        while (j < s.len && a[j] && a[j] == s.data[j]) j++;
        if (j == s.len && !a[j]) {
            gal_str r = {tab[k][1], s.len};
            return r;
        }
    }
    return s;
}

// Attribute adjustments: 0 none, 1 MathML, 2 SVG (both also adjust the
// foreign attributes).
enum { GAL_ADJ_NONE, GAL_ADJ_MATHML, GAL_ADJ_SVG };

// Create an element for the current tag token.
static i32 gal_hcreate_(gal_hp *p, i32 ns, gal_atom name, i32 adj)
{
    gal_t *t = p->t;
    gal_doc *d = p->d;
    gal_tok *tk = &p->tk;
    i32 n = gal_nodenew_(t, d, GAL_ELEMENT);
    gal_hmkgrow_(p);
    NODE(n).ns = (u8)ns;
    NODE(n).name = name;
    p->hassc |= name == GAL_A_selectedcontent;
    i32 first = d->nattrs, count = 0;
    for (i32 k = 0; k < tk->nattrs; k++) {
        gal_tattr *ta = &tk->attrs[k];
        if (ta->drop) continue;
        gal_str an = {tk->tb.data + ta->name, ta->namelen};
        gal_str av = {tk->tb.data + ta->value, ta->valuelen};
        u8 ans = GAL_NS_NONE;
        if (adj == GAL_ADJ_MATHML && gal_streq_(an, S("definitionurl"))) an = S("definitionURL");
        if (adj == GAL_ADJ_SVG) an = gal_hmap_(gal_svgattrs_, (i32)countof(gal_svgattrs_), an);
        if (adj != GAL_ADJ_NONE) {
            if (an.len > 6 && gal_streq_((gal_str){an.data, 6}, S("xlink:"))) {
                gal_str l = {an.data + 6, an.len - 6};
                if (gal_streq_(l, S("actuate")) || gal_streq_(l, S("arcrole")) || gal_streq_(l, S("href")) ||
                    gal_streq_(l, S("role")) || gal_streq_(l, S("show")) || gal_streq_(l, S("title")) ||
                    gal_streq_(l, S("type"))) { ans = GAL_NS_XLINK; an = l; }
            } else if (gal_streq_(an, S("xml:lang")) || gal_streq_(an, S("xml:space"))) {
                ans = GAL_NS_XML; an.data += 4; an.len -= 4;
            } else if (gal_streq_(an, S("xmlns"))) {
                ans = GAL_NS_XMLNS;
            } else if (gal_streq_(an, S("xmlns:xlink"))) {
                ans = GAL_NS_XMLNS; an = S("xlink");
            }
        }
        gal_attr *a = PUSH(t, d->attrs, d->nattrs, d->x->attrcap);
        a->name = gal_intern_(t, d, an);
        a->ns = ans;
        a->value = gal_strdup_(t, av);
        count++;
    }
    NODE(n).attr = count ? first : 0;
    NODE(n).nattr = count;
    return n;
}

// A new element like n (same name, namespace and attributes): the
// attributes are shared, as they never change after creation.
static i32 gal_hclone_(gal_hp *p, i32 n)
{
    i32 c = gal_nodenew_(p->t, p->d, GAL_ELEMENT);
    gal_hmkgrow_(p);
    NODE(c).ns = NODE(n).ns;
    NODE(c).name = NODE(n).name;
    NODE(c).attr = NODE(n).attr;
    NODE(c).nattr = NODE(n).nattr;
    return c;
}

// Insert an element for the token at the appropriate place and push it.
static i32 gal_hinsert_(gal_hp *p, i32 ns, gal_atom name, i32 adj)
{
    i32 par, ref;
    gal_hplace_(p, 0, &par, &ref);
    i32 n = gal_hcreate_(p, ns, name, adj);
    gal_hput_(p, n, par, ref);
    gal_hpush_(p, n);
    return n;
}
// Declarative shadow DOM: a <template shadowrootmode="open|closed">
// whose parent can host a shadow root and has none yet becomes it. The
// template stays in the tree, flagged (galley keeps nodes where they are).
static void gal_hshadowroot_(gal_hp *p, i32 n)
{
    gal_doc *d = p->d;
    gal_str mode = gal_attr_get(d, n, GAL_A_shadowrootmode);
    if (!gal_strieq_(mode, S("open")) && !gal_strieq_(mode, S("closed"))) return;
    i32 h = NODE(n).parent;
    if (h <= 0 || NODE(h).type != GAL_ELEMENT || NODE(h).ns != GAL_NS_HTML || (NODE(h).flags & GAL_N_SHADOWHOST)) return;
    gal_atom a = NODE(h).name;
    b32 ok = a == GAL_A_article || a == GAL_A_aside || a == GAL_A_blockquote || a == GAL_A_body ||
             a == GAL_A_div || a == GAL_A_footer || a == GAL_A_h1 || a == GAL_A_h2 || a == GAL_A_h3 ||
             a == GAL_A_h4 || a == GAL_A_h5 || a == GAL_A_h6 || a == GAL_A_header || a == GAL_A_main ||
             a == GAL_A_nav || a == GAL_A_p || a == GAL_A_section || a == GAL_A_span;
    if (!ok) {
        // a valid custom element name: has a hyphen, starts with a-z
        gal_str nm = gal_atom_name(d, a);
        for (iz i = 0; i < nm.len && !ok; i++) ok = nm.data[i] == '-';
        ok = ok && nm.len && nm.data[0] >= 'a' && nm.data[0] <= 'z';
    }
    if (!ok) return;
    NODE(n).flags |= GAL_N_SHADOWROOT;
    NODE(h).flags |= GAL_N_SHADOWHOST;
}

static i32 gal_hinserthtml_(gal_hp *p) { return gal_hinsert_(p, GAL_NS_HTML, p->tag, GAL_ADJ_NONE); }

// Insert an HTML element with no attributes, as for an implied tag.
static i32 gal_hinsertbare_(gal_hp *p, gal_atom name)
{
    i32 par, ref;
    gal_hplace_(p, 0, &par, &ref);
    i32 n = gal_nodenew_(p->t, p->d, GAL_ELEMENT);
    gal_hmkgrow_(p);
    NODE(n).ns = GAL_NS_HTML;
    NODE(n).name = name;
    gal_hput_(p, n, par, ref);
    gal_hpush_(p, n);
    return n;
}

static void gal_htextat_(gal_hp *p, gal_str s, i32 par, i32 ref)
{
    if (!s.len || !par) return;   // the document takes no text
    i32 prev = ref ? NODE(ref).prev : NODE(par).last;
    if (prev && NODE(prev).type == GAL_TEXT) {
        gal_textappend_(p->t, p->d, prev, s.data, s.len);
        return;
    }
    i32 n = gal_nodenew_(p->t, p->d, GAL_TEXT);
    gal_hmkgrow_(p);
    gal_textappend_(p->t, p->d, n, s.data, s.len);
    gal_insert_(p->d, par, n, ref);
}

static void gal_htext_(gal_hp *p, gal_str s)
{
    i32 par, ref;
    gal_hplace_(p, 0, &par, &ref);
    gal_htextat_(p, s, par, ref);
}

// Insert a comment (or processing instruction) for the token. where: -1
// the appropriate place, else that parent (0 the document).
static void gal_hcomment_(gal_hp *p, i32 where)
{
    i32 par = where, ref = 0;
    if (where < 0) gal_hplace_(p, 0, &par, &ref);
    gal_tok *tk = &p->tk;
    i32 n = gal_nodenew_(p->t, p->d, p->ty == GAL_TK_PI ? GAL_PI : GAL_COMMENT);
    gal_hmkgrow_(p);
    gal_str data = {tk->tb.data, tk->tb.len};
    NODE(n).text = gal_strdup_(p->t, data);
    if (p->ty == GAL_TK_PI) NODE(n).name = gal_intern_(p->t, p->d, (gal_str){tk->name.data, tk->name.len});
    gal_insert_(p->d, par, n, ref);
}

// Active formatting elements.
static i32 gal_hafeindex_(gal_hp *p, i32 n)
{
    for (i32 k = p->nafe - 1; k >= 0; k--) if (p->afe[k] == n) return k;
    return -1;
}

static void gal_hafeinsert_(gal_hp *p, i32 at, i32 n)
{
    gal_move_(p->afe + at + 1, p->afe + at, (iz)(p->nafe - at) * (iz)sizeof(i32));
    p->afe[at] = n;
    p->nafe++;
    if (n) p->mk[n] |= GAL_INAFE;
}

static void gal_haferemoveat_(gal_hp *p, i32 k)
{
    i32 n = p->afe[k];
    if (n) p->mk[n] &= (u8)~GAL_INAFE;
    gal_move_(p->afe + k, p->afe + k + 1, (iz)(p->nafe - k - 1) * (iz)sizeof(i32));
    p->nafe--;
}

static void gal_hmarker_(gal_hp *p)
{
    if (p->nafe < GAL_HAFEMAX) p->afe[p->nafe++] = 0;
}

static b32 gal_hsameattrs_(gal_hp *p, i32 a, i32 b)
{
    gal_node *x = &NODE(a), *y = &NODE(b);
    if (x->nattr != y->nattr) return 0;
    if (x->attr == y->attr) return 1;
    gal_attr *A = p->d->attrs + x->attr, *B = p->d->attrs + y->attr;
    for (i32 i = 0; i < x->nattr; i++) {
        b32 found = 0;
        for (i32 j = 0; j < y->nattr && !found; j++) {
            found = A[i].name == B[j].name && A[i].ns == B[j].ns && gal_streq_(A[i].value, B[j].value);
        }
        if (!found) return 0;
    }
    return 1;
}

static void gal_hafepush_(gal_hp *p, i32 n)
{
    i32 count = 0, earliest = -1;
    for (i32 k = p->nafe - 1; k >= 0 && p->afe[k]; k--) {
        i32 e = p->afe[k];
        if (NODE(e).name == NODE(n).name && NODE(e).ns == NODE(n).ns && gal_hsameattrs_(p, e, n)) {
            count++;
            earliest = k;
        }
    }
    if (count >= 3) gal_haferemoveat_(p, earliest);
    if (p->nafe >= GAL_HAFEMAX) return;
    p->afe[p->nafe++] = n;
    p->mk[n] |= GAL_INAFE;
}

static void gal_hclearafe_(gal_hp *p)
{
    while (p->nafe) {
        i32 e = p->afe[p->nafe-1];
        gal_haferemoveat_(p, p->nafe - 1);
        if (!e) break;
    }
}

static void gal_hreconstruct_(gal_hp *p)
{
    if (!p->nafe) return;
    i32 e = p->afe[p->nafe-1];
    if (!e || (p->mk[e] & GAL_ONSTACK)) return;
    i32 k = p->nafe - 1;
    while (k > 0) {
        i32 x = p->afe[k-1];
        if (!x || (p->mk[x] & GAL_ONSTACK)) break;
        k--;
    }
    for (; k < p->nafe; k++) {
        if (p->nst >= GAL_HFULL) return;   // the depth limit
        i32 old = p->afe[k];
        i32 par, ref;
        gal_hplace_(p, 0, &par, &ref);
        i32 n = gal_hclone_(p, old);
        gal_hput_(p, n, par, ref);
        gal_hpush_(p, n);
        p->mk[old] &= (u8)~GAL_INAFE;
        p->afe[k] = n;
        p->mk[n] |= GAL_INAFE;
    }
}

// The adoption agency algorithm. Returns 1 when the token is to be
// handled as "any other end tag".
static b32 gal_haaa_(gal_hp *p, gal_atom subject)
{
    i32 cur = gal_hcur_(p);
    if (gal_his_(p, cur, subject) && !(p->mk[cur] & GAL_INAFE)) {
        gal_hpop_(p);
        return 0;
    }
    for (i32 outer = 0; outer < 8; outer++) {
        i32 fi = -1;
        for (i32 k = p->nafe - 1; k >= 0 && p->afe[k]; k--) {
            if (gal_his_(p, p->afe[k], subject)) { fi = k; break; }
        }
        if (fi < 0) return 1;
        i32 fe = p->afe[fi];
        if (!(p->mk[fe] & GAL_ONSTACK)) {
            gal_herr_(p, "adoption-agency-1.2");
            gal_haferemoveat_(p, fi);
            return 0;
        }
        if (!gal_hnodeinscope_(p, fe)) { gal_herr_(p, "adoption-agency-4.4"); return 0; }
        if (fe != gal_hcur_(p)) gal_herr_(p, "adoption-agency-1.3");
        i32 fsi = gal_hstackindex_(p, fe), fbi = -1;
        for (i32 k = fsi + 1; k < p->nst; k++) {
            if (gal_hspecial_(p, p->st[k])) { fbi = k; break; }
        }
        if (fbi < 0) {
            gal_hpopto_(p, fe);
            i32 k = gal_hafeindex_(p, fe);
            if (k >= 0) gal_haferemoveat_(p, k);
            return 0;
        }
        i32 fb = p->st[fbi];
        i32 ca = p->st[fsi - 1];
        i32 bookmark = fi;
        i32 node, last = fb, ni = fbi;
        for (i32 inner = 1;; inner++) {
            ni--;
            node = p->st[ni];
            if (node == fe) break;
            i32 ai = gal_hafeindex_(p, node);
            if (inner > 3 && ai >= 0) {
                gal_haferemoveat_(p, ai);
                if (ai < bookmark) bookmark--;
                ai = -1;
            }
            if (ai < 0) {
                gal_hstackremove_(p, node);   // st[ni] is now the node below
                continue;
            }
            i32 nw = gal_hclone_(p, node);
            p->mk[node] &= (u8)~(GAL_INAFE | GAL_ONSTACK);
            p->afe[ai] = nw;
            p->st[ni] = nw;
            p->mk[nw] |= GAL_INAFE | GAL_ONSTACK;
            node = nw;
            if (last == fb) bookmark = ai + 1;
            if (!gal_hancestor_(p, last, node)) gal_insert_(p->d, node, last, 0);
            last = node;
        }
        i32 par, ref;
        gal_hplace_(p, ca, &par, &ref);
        if (!gal_hancestor_(p, last, par)) gal_hput_(p, last, par, ref);
        i32 nw = gal_hclone_(p, fe);
        while (NODE(fb).first) gal_insert_(p->d, nw, NODE(fb).first, 0);
        gal_insert_(p->d, fb, nw, 0);
        fi = gal_hafeindex_(p, fe);
        gal_haferemoveat_(p, fi);
        if (fi < bookmark) bookmark--;
        if (bookmark > p->nafe) bookmark = p->nafe;
        gal_hafeinsert_(p, bookmark, nw);
        gal_hstackremove_(p, fe);
        fbi = gal_hstackindex_(p, fb);
        gal_move_(p->st + fbi + 2, p->st + fbi + 1, (iz)(p->nst - fbi - 1) * (iz)sizeof(i32));
        p->st[fbi + 1] = nw;
        p->nst++;
        p->mk[nw] |= GAL_ONSTACK;
    }
    return 0;
}

static void gal_hclosep_(gal_hp *p)
{
    gal_hgenimplied_(p, GAL_A_p);
    if (!gal_his_(p, gal_hcur_(p), GAL_A_p)) gal_herr_(p, "unexpected-p");
    gal_hpopname_(p, GAL_A_p);
}

static void gal_hclosepbutton_(gal_hp *p)
{
    if (gal_hinscope_(p, GAL_A_p, GAL_SC_BUTTON)) gal_hclosep_(p);
}

static void gal_hresetmode_(gal_hp *p)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        i32 n = p->st[k];
        b32 last = k == 0;
        if (last && p->ctx) n = p->ctx;
        if (NODE(n).ns == GAL_NS_HTML) {
            switch (NODE(n).name) {
            case GAL_A_td: case GAL_A_th:
                if (!last) { p->mode = GAL_IM_INCELL; return; }
                break;
            case GAL_A_tr: p->mode = GAL_IM_INROW; return;
            case GAL_A_tbody: case GAL_A_thead: case GAL_A_tfoot: p->mode = GAL_IM_INTBODY; return;
            case GAL_A_caption: p->mode = GAL_IM_INCAPTION; return;
            case GAL_A_colgroup: p->mode = GAL_IM_INCOLGROUP; return;
            case GAL_A_table: p->mode = GAL_IM_INTABLE; return;
            case GAL_A_template: p->mode = p->ntm ? p->tm[p->ntm-1] : GAL_IM_INBODY; return;
            case GAL_A_head:
                if (!last) { p->mode = GAL_IM_INHEAD; return; }
                break;
            case GAL_A_body: p->mode = GAL_IM_INBODY; return;
            case GAL_A_frameset: p->mode = GAL_IM_INFRAMESET; return;
            case GAL_A_html:
                p->mode = p->head ? GAL_IM_AFTERHEAD : GAL_IM_BEFOREHEAD;
                return;
            }
        }
        if (last) { p->mode = GAL_IM_INBODY; return; }
    }
    p->mode = GAL_IM_INBODY;
}

static void gal_hrawtext_(gal_hp *p, i32 state)
{
    gal_hinserthtml_(p);
    p->tk.state = state;
    p->orig = p->mode;
    p->mode = GAL_IM_TEXT;
}

// Attribute value on the current tag token.
static gal_str gal_htokattr_(gal_hp *p, char const *name)
{
    gal_tok *tk = &p->tk;
    gal_str nm = {name, 0};
    while (name[nm.len]) nm.len++;
    for (i32 k = 0; k < tk->nattrs; k++) {
        gal_tattr *a = &tk->attrs[k];
        if (a->drop) continue;
        gal_str an = {tk->tb.data + a->name, a->namelen};
        if (gal_streq_(an, nm)) {
            gal_str v = {tk->tb.data + a->value, a->valuelen};
            return v;
        }
    }
    gal_str none = {0, 0};
    return none;
}

// Add the token's attributes that an element lacks (html, body).
static void gal_hmergeattrs_(gal_hp *p, i32 n)
{
    gal_t *t = p->t;
    gal_doc *d = p->d;
    gal_tok *tk = &p->tk;
    i32 first = -1;
    for (i32 k = 0; k < tk->nattrs; k++) {
        gal_tattr *ta = &tk->attrs[k];
        if (ta->drop) continue;
        gal_str an = {tk->tb.data + ta->name, ta->namelen};
        gal_atom a = gal_intern_(t, d, an);
        b32 has = 0;
        for (i32 j = 0; j < NODE(n).nattr && !has; j++) {
            gal_attr *x = &d->attrs[NODE(n).attr + j];
            has = x->name == a && x->ns == GAL_NS_NONE;
        }
        if (has || NODE(n).nattr >= GAL_MAX_ATTRS) continue;
        if (first < 0) {   // move the element's attributes to the end
            first = d->nattrs;
            for (i32 j = 0; j < NODE(n).nattr; j++) {
                gal_attr c = d->attrs[NODE(n).attr + j];
                *PUSH(t, d->attrs, d->nattrs, d->x->attrcap) = c;
            }
            NODE(n).attr = first;
        }
        gal_attr *na = PUSH(t, d->attrs, d->nattrs, d->x->attrcap);
        na->name = a;
        na->ns = GAL_NS_NONE;
        na->value = gal_strdup_(t, (gal_str){tk->tb.data + ta->value, ta->valuelen});
        NODE(n).nattr++;
    }
}

static b32 gal_hmathtextip_(gal_hp *p, i32 n)
{
    if (NODE(n).ns != GAL_NS_MATHML) return 0;
    gal_atom a = NODE(n).name;
    return a == GAL_A_mi || a == GAL_A_mo || a == GAL_A_mn || a == GAL_A_ms || a == GAL_A_mtext;
}

static b32 gal_hhtmlip_(gal_hp *p, i32 n)
{
    gal_node *nd = &NODE(n);
    if (nd->ns == GAL_NS_SVG) return nd->name == GAL_A_foreignObject || nd->name == GAL_A_desc || nd->name == GAL_A_title;
    if (nd->ns == GAL_NS_MATHML && nd->name == GAL_A_annotation_xml) {
        for (i32 j = 0; j < nd->nattr; j++) {
            gal_attr *a = &p->d->attrs[nd->attr + j];
            if (a->name == GAL_A_encoding && a->ns == GAL_NS_NONE &&
                (gal_strieq_(a->value, S("text/html")) || gal_strieq_(a->value, S("application/xhtml+xml"))))
                return 1;
        }
    }
    return 0;
}

static b32 gal_hmode_(gal_hp *p, i32 mode);

#define START(a) (p->ty == GAL_TK_START && p->tag == GAL_A_##a)
#define END(a)   (p->ty == GAL_TK_END && p->tag == GAL_A_##a)
#define ISWS     (p->ty == GAL_TK_CHARS && p->cc == GAL_CC_WS)

static b32 gal_hstartin_(gal_hp *p, gal_atom const *set, i32 n)
{
    for (i32 k = 0; k < n; k++) if (p->tag == set[k]) return 1;
    return 0;
}
#define TAGIN(...) gal_hstartin_(p, (gal_atom const[]){__VA_ARGS__}, \
    (i32)(sizeof((gal_atom const[]){__VA_ARGS__}) / sizeof(gal_atom)))

// DOCTYPE quirks: public identifier prefixes that mean quirks mode.
static char const *const gal_quirkpub_[] = {
    "+//silmaril//dtd html pro v0r11 19970101//", "-//as//dtd html 3.0 aswedit + extensions//",
    "-//advasoft ltd//dtd html 3.0 aswedit + extensions//", "-//ietf//dtd html 2.0 level 1//",
    "-//ietf//dtd html 2.0 level 2//", "-//ietf//dtd html 2.0 strict level 1//",
    "-//ietf//dtd html 2.0 strict level 2//", "-//ietf//dtd html 2.0 strict//",
    "-//ietf//dtd html 2.0//", "-//ietf//dtd html 2.1e//", "-//ietf//dtd html 3.0//",
    "-//ietf//dtd html 3.2 final//", "-//ietf//dtd html 3.2//", "-//ietf//dtd html 3//",
    "-//ietf//dtd html level 0//", "-//ietf//dtd html level 1//", "-//ietf//dtd html level 2//",
    "-//ietf//dtd html level 3//", "-//ietf//dtd html strict level 0//",
    "-//ietf//dtd html strict level 1//", "-//ietf//dtd html strict level 2//",
    "-//ietf//dtd html strict level 3//", "-//ietf//dtd html strict//", "-//ietf//dtd html//",
    "-//metrius//dtd metrius presentational//",
    "-//microsoft//dtd internet explorer 2.0 html strict//",
    "-//microsoft//dtd internet explorer 2.0 html//",
    "-//microsoft//dtd internet explorer 2.0 tables//",
    "-//microsoft//dtd internet explorer 3.0 html strict//",
    "-//microsoft//dtd internet explorer 3.0 html//",
    "-//microsoft//dtd internet explorer 3.0 tables//",
    "-//netscape comm. corp.//dtd html//", "-//netscape comm. corp.//dtd strict html//",
    "-//o'reilly and associates//dtd html 2.0//", "-//o'reilly and associates//dtd html extended 1.0//",
    "-//o'reilly and associates//dtd html extended relaxed 1.0//",
    "-//sq//dtd html 2.0 hotmetal + extensions//",
    "-//softquad software//dtd hotmetal pro 6.0::19990601::extensions to html 4.0//",
    "-//softquad//dtd hotmetal pro 4.0::19971010::extensions to html 4.0//",
    "-//spyglass//dtd html 2.0 extended//", "-//sun microsystems corp.//dtd hotjava html//",
    "-//sun microsystems corp.//dtd hotjava strict html//", "-//w3c//dtd html 3 1995-03-24//",
    "-//w3c//dtd html 3.2 draft//", "-//w3c//dtd html 3.2 final//", "-//w3c//dtd html 3.2//",
    "-//w3c//dtd html 3.2s draft//", "-//w3c//dtd html 4.0 frameset//",
    "-//w3c//dtd html 4.0 transitional//", "-//w3c//dtd html experimental 19960712//",
    "-//w3c//dtd html experimental 970421//", "-//w3c//dtd w3 html//", "-//w3o//dtd w3 html 3.0//",
    "-//webtechs//dtd mozilla html 2.0//", "-//webtechs//dtd mozilla html//",
};

static b32 gal_hprefix_(gal_str s, char const *pre)
{
    iz k = 0;
    for (; pre[k]; k++) if (k >= s.len || gal_lower_((u8)s.data[k]) != (u8)pre[k]) return 0;
    return 1;
}

static b32 gal_hieq_(gal_str s, char const *z)
{
    gal_str w = {z, 0};
    while (z[w.len]) w.len++;
    return gal_strieq_(s, w);
}

static void gal_hdoctype_(gal_hp *p)
{
    gal_tok *tk = &p->tk;
    gal_str name = {tk->name.data, tk->name.len};
    gal_str pub = {tk->tb.data + tk->pub, tk->publen};
    gal_str sys = {tk->tb.data + tk->sys, tk->syslen};
    if (!gal_streq_(name, S("html")) || tk->haspub || (tk->hassys && !gal_streq_(sys, S("about:legacy-compat"))))
        gal_herr_(p, "bad-doctype");
    // the node: name atom, text "\1pub\0\1sys" (see gal_doctype_public)
    i32 n = gal_nodenew_(p->t, p->d, GAL_DOCTYPE);
    gal_hmkgrow_(p);
    NODE(n).name = name.len ? gal_intern_(p->t, p->d, name) : 0;
    gal_buf b = {0, 0, 0};
    gal_bputc_(p->t, &b, (char)(tk->haspub ? 1 : 0));
    gal_bputs_(p->t, &b, pub);
    gal_bputc_(p->t, &b, 0);
    gal_bputc_(p->t, &b, (char)(tk->hassys ? 1 : 0));
    gal_bputs_(p->t, &b, sys);
    NODE(n).text.data = b.data;
    NODE(n).text.len = b.len;
    gal_insert_(p->d, 0, n, 0);
    if (p->srcdoc) return;
    b32 q = tk->quirks || !gal_streq_(name, S("html"));
    if (tk->haspub) {
        q |= gal_hieq_(pub, "-//W3O//DTD W3 HTML Strict 3.0//EN//") ||
             gal_hieq_(pub, "-/W3C/DTD HTML 4.0 Transitional/EN") || gal_hieq_(pub, "HTML");
        for (i32 k = 0; k < (i32)countof(gal_quirkpub_) && !q; k++) q = gal_hprefix_(pub, gal_quirkpub_[k]);
        if (!tk->hassys) {
            q |= gal_hprefix_(pub, "-//w3c//dtd html 4.01 frameset//") ||
                 gal_hprefix_(pub, "-//w3c//dtd html 4.01 transitional//");
        }
    }
    if (tk->hassys) q |= gal_hieq_(sys, "http://www.ibm.com/data/dtd/v11/ibmxhtml1-transitional.dtd");
    if (q) { p->d->mode = GAL_QUIRKS; return; }
    if (tk->haspub) {
        if (gal_hprefix_(pub, "-//w3c//dtd xhtml 1.0 frameset//") ||
            gal_hprefix_(pub, "-//w3c//dtd xhtml 1.0 transitional//") ||
            (tk->hassys && (gal_hprefix_(pub, "-//w3c//dtd html 4.01 frameset//") ||
                            gal_hprefix_(pub, "-//w3c//dtd html 4.01 transitional//"))))
            p->d->mode = GAL_LIMITED_QUIRKS;
    }
}

static b32 gal_hinitial_(gal_hp *p)
{
    if (ISWS) return 0;
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, 0); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_hdoctype_(p); p->mode = GAL_IM_BEFOREHTML; return 0; }
    if (!p->srcdoc) { gal_herr_(p, "expected-doctype"); p->d->mode = GAL_QUIRKS; }
    p->mode = GAL_IM_BEFOREHTML;
    return 1;
}

static b32 gal_hbeforehtml_(gal_hp *p)
{
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, 0); return 0; }
    if (ISWS) return 0;
    if (START(html)) {
        i32 n = gal_hcreate_(p, GAL_NS_HTML, GAL_A_html, GAL_ADJ_NONE);
        gal_hput_(p, n, 0, 0);
        gal_hpush_(p, n);
        p->mode = GAL_IM_BEFOREHEAD;
        return 0;
    }
    if (p->ty == GAL_TK_END && !TAGIN(GAL_A_head, GAL_A_body, GAL_A_html, GAL_A_br)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    i32 n = gal_nodenew_(p->t, p->d, GAL_ELEMENT);
    gal_hmkgrow_(p);
    NODE(n).ns = GAL_NS_HTML;
    NODE(n).name = GAL_A_html;
    gal_hput_(p, n, 0, 0);
    gal_hpush_(p, n);
    p->mode = GAL_IM_BEFOREHEAD;
    return 1;
}

static b32 gal_hbeforehead_(gal_hp *p)
{
    if (ISWS) return 0;
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (START(head)) {
        p->head = gal_hinserthtml_(p);
        p->mode = GAL_IM_INHEAD;
        return 0;
    }
    if (p->ty == GAL_TK_END && !TAGIN(GAL_A_head, GAL_A_body, GAL_A_html, GAL_A_br)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    p->head = gal_hinsertbare_(p, GAL_A_head);
    p->mode = GAL_IM_INHEAD;
    return 1;
}

static b32 gal_hinhead_(gal_hp *p)
{
    if (ISWS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (p->ty == GAL_TK_START) {
        switch (p->tag) {
        case GAL_A_html: return gal_hmode_(p, GAL_IM_INBODY);
        case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound: case GAL_A_link: case GAL_A_meta:
            gal_hinserthtml_(p);
            gal_hpop_(p);
            p->tk.selfclosing = 0;
            return 0;
        case GAL_A_title: gal_hrawtext_(p, GAL_TS_RCDATA); return 0;
        case GAL_A_noscript:
            if (p->scripting) { gal_hrawtext_(p, GAL_TS_RAWTEXT); return 0; }
            gal_hinserthtml_(p);
            p->mode = GAL_IM_INHEADNOSCRIPT;
            return 0;
        case GAL_A_noframes: case GAL_A_style: gal_hrawtext_(p, GAL_TS_RAWTEXT); return 0;
        case GAL_A_script: gal_hrawtext_(p, GAL_TS_SCRIPT); return 0;
        case GAL_A_template: {
            if (p->nst >= GAL_HFULL) { gal_hinserthtml_(p); gal_hpop_(p); return 0; }
            gal_hmarker_(p);
            p->fsok = 0;
            p->mode = GAL_IM_INTEMPLATE;
            p->tm[p->ntm++] = GAL_IM_INTEMPLATE;
            i32 n = gal_hinserthtml_(p);
            NODE(n).flags |= GAL_N_TEMPLATE;
            gal_hshadowroot_(p, n);
            return 0;
        }
        case GAL_A_head: gal_herr_(p, "unexpected-start-tag"); return 0;
        }
    } else if (p->ty == GAL_TK_END) {
        switch (p->tag) {
        case GAL_A_head:
            gal_hpop_(p);
            p->mode = GAL_IM_AFTERHEAD;
            return 0;
        case GAL_A_body: case GAL_A_html: case GAL_A_br: break;
        case GAL_A_template:
            if (!gal_hhastemplate_(p)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
            gal_hgenthorough_(p);
            if (!gal_his_(p, gal_hcur_(p), GAL_A_template)) gal_herr_(p, "unexpected-end-tag");
            gal_hpopname_(p, GAL_A_template);
            gal_hclearafe_(p);
            if (p->ntm) p->ntm--;
            gal_hresetmode_(p);
            return 0;
        default:
            gal_herr_(p, "unexpected-end-tag");
            return 0;
        }
    }
    gal_hpop_(p);
    p->mode = GAL_IM_AFTERHEAD;
    return 1;
}

static b32 gal_hinheadnoscript_(gal_hp *p)
{
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (END(noscript)) { gal_hpop_(p); p->mode = GAL_IM_INHEAD; return 0; }
    if (ISWS || p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI ||
        (p->ty == GAL_TK_START && TAGIN(GAL_A_basefont, GAL_A_bgsound, GAL_A_link, GAL_A_meta,
                                        GAL_A_noframes, GAL_A_style)))
        return gal_hmode_(p, GAL_IM_INHEAD);
    if ((p->ty == GAL_TK_START && TAGIN(GAL_A_head, GAL_A_noscript)) ||
        (p->ty == GAL_TK_END && !END(br))) {
        gal_herr_(p, "unexpected-tag");
        return 0;
    }
    gal_herr_(p, "unexpected-token-in-noscript");
    gal_hpop_(p);
    p->mode = GAL_IM_INHEAD;
    return 1;
}

static b32 gal_hafterhead_(gal_hp *p)
{
    if (ISWS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (p->ty == GAL_TK_START) {
        switch (p->tag) {
        case GAL_A_html: return gal_hmode_(p, GAL_IM_INBODY);
        case GAL_A_body:
            gal_hinserthtml_(p);
            p->fsok = 0;
            p->mode = GAL_IM_INBODY;
            return 0;
        case GAL_A_frameset:
            gal_hinserthtml_(p);
            p->mode = GAL_IM_INFRAMESET;
            return 0;
        case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound: case GAL_A_link: case GAL_A_meta:
        case GAL_A_noframes: case GAL_A_script: case GAL_A_style: case GAL_A_template: case GAL_A_title: {
            gal_herr_(p, "unexpected-start-tag");
            i32 h = p->head;
            gal_hpush_(p, h);
            b32 r = gal_hmode_(p, GAL_IM_INHEAD);
            gal_hstackremove_(p, h);
            return r;
        }
        case GAL_A_head: gal_herr_(p, "unexpected-start-tag"); return 0;
        }
    } else if (p->ty == GAL_TK_END) {
        if (END(template)) return gal_hmode_(p, GAL_IM_INHEAD);
        if (!TAGIN(GAL_A_body, GAL_A_html, GAL_A_br)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
    }
    gal_hinsertbare_(p, GAL_A_body);
    p->fsok = 1;
    p->mode = GAL_IM_INBODY;
    return 1;
}

// Is every open element one that may be left open at the end of body?
static void gal_hcheckopen_(gal_hp *p)
{
    for (i32 k = 0; k < p->nst; k++) {
        i32 n = p->st[k];
        if (NODE(n).ns == GAL_NS_HTML) {
            switch (NODE(n).name) {
            case GAL_A_dd: case GAL_A_dt: case GAL_A_li: case GAL_A_optgroup: case GAL_A_option:
            case GAL_A_p: case GAL_A_rb: case GAL_A_rp: case GAL_A_rt: case GAL_A_rtc:
            case GAL_A_tbody: case GAL_A_td: case GAL_A_tfoot: case GAL_A_th: case GAL_A_thead:
            case GAL_A_tr: case GAL_A_body: case GAL_A_html:
                continue;
            }
        }
        gal_herr_(p, "unclosed-elements");
        return;
    }
}

static b32 gal_hselectfragment_(gal_hp *p)
{
    return p->ctx && gal_his_(p, p->ctx, GAL_A_select);
}

static void gal_hanyotherend_(gal_hp *p)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        i32 n = p->st[k];
        if (gal_his_(p, n, p->tag)) {
            gal_hgenimplied_(p, p->tag);
            if (n != gal_hcur_(p)) gal_herr_(p, "end-tag-too-early");
            gal_hpopto_(p, n);
            return;
        }
        if (gal_hspecial_(p, n)) { gal_herr_(p, "unexpected-end-tag"); return; }
    }
}

static b32 gal_hinbody_(gal_hp *p)
{
    switch (p->ty) {
    case GAL_TK_CHARS:
        if (p->cc == GAL_CC_NUL) { gal_herr_(p, "unexpected-null-character"); return 0; }
        gal_hreconstruct_(p);
        gal_htext_(p, p->cs);
        if (p->cc == GAL_CC_OTHER) p->fsok = 0;
        return 0;
    case GAL_TK_COMMENT: case GAL_TK_PI: gal_hcomment_(p, -1); return 0;
    case GAL_TK_DOCTYPE: gal_herr_(p, "unexpected-doctype"); return 0;
    case GAL_TK_EOF:
        if (p->ntm) return gal_hmode_(p, GAL_IM_INTEMPLATE);
        gal_hcheckopen_(p);
        return 0;
    case GAL_TK_START: break;
    case GAL_TK_END: goto endtag;
    }
    switch (p->tag) {
    case GAL_A_html:
        gal_herr_(p, "unexpected-start-tag");
        if (!gal_hhastemplate_(p) && p->nst) gal_hmergeattrs_(p, p->st[0]);
        return 0;
    case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound: case GAL_A_link: case GAL_A_meta:
    case GAL_A_noframes: case GAL_A_script: case GAL_A_style: case GAL_A_template: case GAL_A_title:
        return gal_hmode_(p, GAL_IM_INHEAD);
    case GAL_A_body:
        gal_herr_(p, "unexpected-start-tag");
        if (p->nst < 2 || !gal_his_(p, p->st[1], GAL_A_body) || gal_hhastemplate_(p)) return 0;
        p->fsok = 0;
        gal_hmergeattrs_(p, p->st[1]);
        return 0;
    case GAL_A_frameset:
        gal_herr_(p, "unexpected-start-tag");
        if (p->nst < 2 || !gal_his_(p, p->st[1], GAL_A_body)) return 0;
        if (!p->fsok) return 0;
        gal_unlink_(p->d, p->st[1]);
        while (p->nst > 1) gal_hpop_(p);
        gal_hinserthtml_(p);
        p->mode = GAL_IM_INFRAMESET;
        return 0;
    case GAL_A_address: case GAL_A_article: case GAL_A_aside: case GAL_A_blockquote:
    case GAL_A_center: case GAL_A_details: case GAL_A_dialog: case GAL_A_dir: case GAL_A_div:
    case GAL_A_dl: case GAL_A_fieldset: case GAL_A_figcaption: case GAL_A_figure: case GAL_A_footer:
    case GAL_A_header: case GAL_A_hgroup: case GAL_A_main: case GAL_A_menu: case GAL_A_nav:
    case GAL_A_ol: case GAL_A_p: case GAL_A_search: case GAL_A_section: case GAL_A_summary:
    case GAL_A_ul:
        gal_hclosepbutton_(p);
        gal_hinserthtml_(p);
        return 0;
    case GAL_A_h1: case GAL_A_h2: case GAL_A_h3: case GAL_A_h4: case GAL_A_h5: case GAL_A_h6: {
        gal_hclosepbutton_(p);
        i32 c = gal_hcur_(p);
        if (NODE(c).ns == GAL_NS_HTML && gal_hheading_(NODE(c).name)) {
            gal_herr_(p, "nested-heading");
            gal_hpop_(p);
        }
        gal_hinserthtml_(p);
        return 0;
    }
    case GAL_A_pre: case GAL_A_listing:
        gal_hclosepbutton_(p);
        gal_hinserthtml_(p);
        p->skiplf = 1;
        p->fsok = 0;
        return 0;
    case GAL_A_form:
        if (p->form && !gal_hhastemplate_(p)) { gal_herr_(p, "unexpected-form"); return 0; }
        gal_hclosepbutton_(p);
        {
            i32 n = gal_hinserthtml_(p);
            if (!gal_hhastemplate_(p)) p->form = n;
        }
        return 0;
    case GAL_A_li: case GAL_A_dd: case GAL_A_dt: {
        p->fsok = 0;
        for (i32 k = p->nst - 1; k >= 0; k--) {
            i32 n = p->st[k];
            gal_atom hit = 0;
            if (p->tag == GAL_A_li && gal_his_(p, n, GAL_A_li)) hit = GAL_A_li;
            if (p->tag != GAL_A_li && gal_his_(p, n, GAL_A_dd)) hit = GAL_A_dd;
            if (p->tag != GAL_A_li && gal_his_(p, n, GAL_A_dt)) hit = GAL_A_dt;
            if (hit) {
                gal_hgenimplied_(p, hit);
                if (!gal_his_(p, gal_hcur_(p), hit)) gal_herr_(p, "unexpected-li");
                gal_hpopname_(p, hit);
                break;
            }
            if (gal_hspecial_(p, n) && !gal_his_(p, n, GAL_A_address) && !gal_his_(p, n, GAL_A_div) &&
                !gal_his_(p, n, GAL_A_p)) break;
        }
        gal_hclosepbutton_(p);
        gal_hinserthtml_(p);
        return 0;
    }
    case GAL_A_plaintext:
        gal_hclosepbutton_(p);
        gal_hinserthtml_(p);
        p->tk.state = GAL_TS_PLAINTEXT;
        return 0;
    case GAL_A_button:
        if (gal_hinscope_(p, GAL_A_button, GAL_SC_DEFAULT)) {
            gal_herr_(p, "nested-button");
            gal_hgenimplied_(p, 0);
            gal_hpopname_(p, GAL_A_button);
        }
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        p->fsok = 0;
        return 0;
    case GAL_A_a: {
        for (i32 k = p->nafe - 1; k >= 0 && p->afe[k]; k--) {
            i32 e = p->afe[k];
            if (!gal_his_(p, e, GAL_A_a)) continue;
            gal_herr_(p, "nested-a");
            if (gal_haaa_(p, GAL_A_a)) gal_hanyotherend_(p);
            i32 j = gal_hafeindex_(p, e);
            if (j >= 0) gal_haferemoveat_(p, j);
            gal_hstackremove_(p, e);
            break;
        }
        gal_hreconstruct_(p);
        gal_hafepush_(p, gal_hinserthtml_(p));
        return 0;
    }
    case GAL_A_b: case GAL_A_big: case GAL_A_code: case GAL_A_em: case GAL_A_font: case GAL_A_i:
    case GAL_A_s: case GAL_A_small: case GAL_A_strike: case GAL_A_strong: case GAL_A_tt: case GAL_A_u:
        gal_hreconstruct_(p);
        gal_hafepush_(p, gal_hinserthtml_(p));
        return 0;
    case GAL_A_nobr:
        gal_hreconstruct_(p);
        if (gal_hinscope_(p, GAL_A_nobr, GAL_SC_DEFAULT)) {
            gal_herr_(p, "nested-nobr");
            if (gal_haaa_(p, GAL_A_nobr)) gal_hanyotherend_(p);
            gal_hreconstruct_(p);
        }
        gal_hafepush_(p, gal_hinserthtml_(p));
        return 0;
    case GAL_A_applet: case GAL_A_marquee: case GAL_A_object:
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        gal_hmarker_(p);
        p->fsok = 0;
        return 0;
    case GAL_A_table:
        if (p->d->mode != GAL_QUIRKS) gal_hclosepbutton_(p);
        gal_hinserthtml_(p);
        p->fsok = 0;
        p->mode = GAL_IM_INTABLE;
        return 0;
    case GAL_A_area: case GAL_A_br: case GAL_A_embed: case GAL_A_img: case GAL_A_keygen: case GAL_A_wbr:
    brtag:
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        p->fsok = 0;
        return 0;
    case GAL_A_input: {
        if (gal_hselectfragment_(p)) { gal_herr_(p, "unexpected-input"); return 0; }
        if (gal_hinscope_(p, GAL_A_select, GAL_SC_DEFAULT)) {
            gal_herr_(p, "unexpected-input");
            gal_hpopname_(p, GAL_A_select);
        }
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        gal_str ty = gal_htokattr_(p, "type");
        if (!ty.data || !gal_strieq_(ty, S("hidden"))) p->fsok = 0;
        return 0;
    }
    case GAL_A_param: case GAL_A_source: case GAL_A_track:
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        return 0;
    case GAL_A_hr:
        gal_hclosepbutton_(p);
        if (gal_hinscope_(p, GAL_A_select, GAL_SC_DEFAULT)) {
            gal_hgenimplied_(p, 0);
            if (gal_hinscope_(p, GAL_A_option, GAL_SC_DEFAULT) || gal_hinscope_(p, GAL_A_optgroup, GAL_SC_DEFAULT))
                gal_herr_(p, "unexpected-hr");
        }
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        p->fsok = 0;
        return 0;
    case GAL_A_image:
        gal_herr_(p, "image-tag");
        p->tag = GAL_A_img;
        return gal_hmode_(p, p->mode);
    case GAL_A_textarea:
        gal_hinserthtml_(p);
        p->skiplf = 1;
        p->tk.state = GAL_TS_RCDATA;
        p->orig = p->mode;
        p->fsok = 0;
        p->mode = GAL_IM_TEXT;
        return 0;
    case GAL_A_xmp:
        gal_hclosepbutton_(p);
        gal_hreconstruct_(p);
        p->fsok = 0;
        gal_hrawtext_(p, GAL_TS_RAWTEXT);
        return 0;
    case GAL_A_iframe:
        p->fsok = 0;
        gal_hrawtext_(p, GAL_TS_RAWTEXT);
        return 0;
    case GAL_A_noembed:
        gal_hrawtext_(p, GAL_TS_RAWTEXT);
        return 0;
    case GAL_A_noscript:
        if (p->scripting) { gal_hrawtext_(p, GAL_TS_RAWTEXT); return 0; }
        goto anyother;
    case GAL_A_select:
        if (gal_hselectfragment_(p)) { gal_herr_(p, "unexpected-select"); return 0; }
        if (gal_hinscope_(p, GAL_A_select, GAL_SC_DEFAULT)) {
            gal_herr_(p, "nested-select");
            gal_hpopname_(p, GAL_A_select);
            return 0;
        }
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        p->fsok = 0;
        return 0;
    case GAL_A_option:
        if (gal_hinscope_(p, GAL_A_select, GAL_SC_DEFAULT)) {
            gal_hgenimplied_(p, GAL_A_optgroup);
            if (gal_hinscope_(p, GAL_A_option, GAL_SC_DEFAULT)) gal_herr_(p, "nested-option");
        } else if (gal_his_(p, gal_hcur_(p), GAL_A_option)) {
            gal_hpop_(p);
        }
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        return 0;
    case GAL_A_optgroup:
        if (gal_hinscope_(p, GAL_A_select, GAL_SC_DEFAULT)) {
            gal_hgenimplied_(p, 0);
            if (gal_hinscope_(p, GAL_A_option, GAL_SC_DEFAULT) || gal_hinscope_(p, GAL_A_optgroup, GAL_SC_DEFAULT))
                gal_herr_(p, "nested-optgroup");
        } else if (gal_his_(p, gal_hcur_(p), GAL_A_option)) {
            gal_hpop_(p);
        }
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        return 0;
    case GAL_A_rb: case GAL_A_rtc:
        if (gal_hinscope_(p, GAL_A_ruby, GAL_SC_DEFAULT)) {
            gal_hgenimplied_(p, 0);
            if (!gal_his_(p, gal_hcur_(p), GAL_A_ruby)) gal_herr_(p, "unexpected-ruby");
        }
        gal_hinserthtml_(p);
        return 0;
    case GAL_A_rp: case GAL_A_rt:
        if (gal_hinscope_(p, GAL_A_ruby, GAL_SC_DEFAULT)) {
            gal_hgenimplied_(p, GAL_A_rtc);
            i32 c = gal_hcur_(p);
            if (!gal_his_(p, c, GAL_A_rtc) && !gal_his_(p, c, GAL_A_ruby)) gal_herr_(p, "unexpected-ruby");
        }
        gal_hinserthtml_(p);
        return 0;
    case GAL_A_math:
        gal_hreconstruct_(p);
        gal_hinsert_(p, GAL_NS_MATHML, GAL_A_math, GAL_ADJ_MATHML);
        if (p->tk.selfclosing) { gal_hpop_(p); p->tk.selfclosing = 0; }
        return 0;
    case GAL_A_svg:
        gal_hreconstruct_(p);
        gal_hinsert_(p, GAL_NS_SVG, GAL_A_svg, GAL_ADJ_SVG);
        if (p->tk.selfclosing) { gal_hpop_(p); p->tk.selfclosing = 0; }
        return 0;
    case GAL_A_caption: case GAL_A_col: case GAL_A_colgroup: case GAL_A_frame: case GAL_A_head:
    case GAL_A_tbody: case GAL_A_td: case GAL_A_tfoot: case GAL_A_th: case GAL_A_thead: case GAL_A_tr:
        gal_herr_(p, "unexpected-start-tag");
        return 0;
    }
anyother:
    gal_hreconstruct_(p);
    gal_hinserthtml_(p);
    return 0;

endtag:
    switch (p->tag) {
    case GAL_A_template: return gal_hmode_(p, GAL_IM_INHEAD);
    case GAL_A_body: case GAL_A_html:
        if (!gal_hinscope_(p, GAL_A_body, GAL_SC_DEFAULT)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hcheckopen_(p);
        p->mode = GAL_IM_AFTERBODY;
        return p->tag == GAL_A_html;
    case GAL_A_address: case GAL_A_article: case GAL_A_aside: case GAL_A_blockquote: case GAL_A_button:
    case GAL_A_center: case GAL_A_details: case GAL_A_dialog: case GAL_A_dir: case GAL_A_div: case GAL_A_dl:
    case GAL_A_fieldset: case GAL_A_figcaption: case GAL_A_figure: case GAL_A_footer: case GAL_A_header:
    case GAL_A_hgroup: case GAL_A_listing: case GAL_A_main: case GAL_A_menu: case GAL_A_nav: case GAL_A_ol:
    case GAL_A_pre: case GAL_A_search: case GAL_A_section: case GAL_A_select: case GAL_A_summary: case GAL_A_ul:
        if (!gal_hinscope_(p, p->tag, GAL_SC_DEFAULT)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, 0);
        if (!gal_his_(p, gal_hcur_(p), p->tag)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, p->tag);
        return 0;
    case GAL_A_form:
        if (!gal_hhastemplate_(p)) {
            i32 n = p->form;
            p->form = 0;
            if (!n || !gal_hnodeinscope_(p, n)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
            gal_hgenimplied_(p, 0);
            if (gal_hcur_(p) != n) gal_herr_(p, "end-tag-too-early");
            gal_hstackremove_(p, n);
        } else {
            if (!gal_hinscope_(p, GAL_A_form, GAL_SC_DEFAULT)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
            gal_hgenimplied_(p, 0);
            if (!gal_his_(p, gal_hcur_(p), GAL_A_form)) gal_herr_(p, "end-tag-too-early");
            gal_hpopname_(p, GAL_A_form);
        }
        return 0;
    case GAL_A_p:
        if (!gal_hinscope_(p, GAL_A_p, GAL_SC_BUTTON)) {
            gal_herr_(p, "unexpected-end-tag");
            gal_hinsertbare_(p, GAL_A_p);
        }
        gal_hclosep_(p);
        return 0;
    case GAL_A_li:
        if (!gal_hinscope_(p, GAL_A_li, GAL_SC_LIST)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, GAL_A_li);
        if (!gal_his_(p, gal_hcur_(p), GAL_A_li)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, GAL_A_li);
        return 0;
    case GAL_A_dd: case GAL_A_dt:
        if (!gal_hinscope_(p, p->tag, GAL_SC_DEFAULT)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, p->tag);
        if (!gal_his_(p, gal_hcur_(p), p->tag)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, p->tag);
        return 0;
    case GAL_A_h1: case GAL_A_h2: case GAL_A_h3: case GAL_A_h4: case GAL_A_h5: case GAL_A_h6:
        if (!gal_hhasheading_(p)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, 0);
        if (!gal_his_(p, gal_hcur_(p), p->tag)) gal_herr_(p, "end-tag-too-early");
        while (p->nst) {
            i32 c = gal_hcur_(p);
            gal_hpop_(p);
            if (NODE(c).ns == GAL_NS_HTML && gal_hheading_(NODE(c).name)) break;
        }
        return 0;
    case GAL_A_a: case GAL_A_b: case GAL_A_big: case GAL_A_code: case GAL_A_em: case GAL_A_font:
    case GAL_A_i: case GAL_A_nobr: case GAL_A_s: case GAL_A_small: case GAL_A_strike: case GAL_A_strong:
    case GAL_A_tt: case GAL_A_u:
        if (gal_haaa_(p, p->tag)) gal_hanyotherend_(p);
        return 0;
    case GAL_A_applet: case GAL_A_marquee: case GAL_A_object:
        if (!gal_hinscope_(p, p->tag, GAL_SC_DEFAULT)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, 0);
        if (!gal_his_(p, gal_hcur_(p), p->tag)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, p->tag);
        gal_hclearafe_(p);
        return 0;
    case GAL_A_br:
        gal_herr_(p, "unexpected-end-tag-br");
        p->tk.nattrs = 0;
        p->ty = GAL_TK_START;
        goto brtag;
    }
    gal_hanyotherend_(p);
    return 0;
}

static b32 gal_htext_mode_(gal_hp *p)
{
    if (p->ty == GAL_TK_CHARS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_EOF) {
        gal_herr_(p, "eof-in-text");
        gal_hpop_(p);
        p->mode = p->orig;
        return 1;
    }
    if (p->ty == GAL_TK_END) {
        gal_hpop_(p);
        p->mode = p->orig;
    }
    return 0;
}

static void gal_hcleartable_(gal_hp *p, i32 which)
{
    for (;;) {
        i32 c = gal_hcur_(p);
        if (!c || NODE(c).ns != GAL_NS_HTML) { if (!c) return; gal_hpop_(p); continue; }
        gal_atom a = NODE(c).name;
        if (a == GAL_A_html || a == GAL_A_template) return;
        if (which == 0 && a == GAL_A_table) return;
        if (which == 1 && (a == GAL_A_tbody || a == GAL_A_tfoot || a == GAL_A_thead)) return;
        if (which == 2 && a == GAL_A_tr) return;
        gal_hpop_(p);
    }
}

static b32 gal_hintable_(gal_hp *p)
{
    i32 c = gal_hcur_(p);
    if (p->ty == GAL_TK_CHARS && NODE(c).ns == GAL_NS_HTML &&
        (NODE(c).name == GAL_A_table || NODE(c).name == GAL_A_tbody || NODE(c).name == GAL_A_template ||
         NODE(c).name == GAL_A_tfoot || NODE(c).name == GAL_A_thead || NODE(c).name == GAL_A_tr)) {
        p->ttext.len = 0;
        p->orig = p->mode;
        p->mode = GAL_IM_INTABLETEXT;
        return 1;
    }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (p->ty == GAL_TK_START) {
        switch (p->tag) {
        case GAL_A_caption:
            gal_hcleartable_(p, 0);
            gal_hmarker_(p);
            gal_hinserthtml_(p);
            p->mode = GAL_IM_INCAPTION;
            return 0;
        case GAL_A_colgroup:
            gal_hcleartable_(p, 0);
            gal_hinserthtml_(p);
            p->mode = GAL_IM_INCOLGROUP;
            return 0;
        case GAL_A_col:
            gal_hcleartable_(p, 0);
            gal_hinsertbare_(p, GAL_A_colgroup);
            p->mode = GAL_IM_INCOLGROUP;
            return 1;
        case GAL_A_tbody: case GAL_A_tfoot: case GAL_A_thead:
            gal_hcleartable_(p, 0);
            gal_hinserthtml_(p);
            p->mode = GAL_IM_INTBODY;
            return 0;
        case GAL_A_td: case GAL_A_th: case GAL_A_tr:
            gal_hcleartable_(p, 0);
            gal_hinsertbare_(p, GAL_A_tbody);
            p->mode = GAL_IM_INTBODY;
            return 1;
        case GAL_A_table:
            gal_herr_(p, "nested-table");
            if (!gal_hinscope_(p, GAL_A_table, GAL_SC_TABLE)) return 0;
            gal_hpopname_(p, GAL_A_table);
            gal_hresetmode_(p);
            return 1;
        case GAL_A_style: case GAL_A_script: case GAL_A_template:
            return gal_hmode_(p, GAL_IM_INHEAD);
        case GAL_A_input: {
            gal_str ty = gal_htokattr_(p, "type");
            if (!ty.data || !gal_strieq_(ty, S("hidden"))) break;
            gal_herr_(p, "input-in-table");
            gal_hinserthtml_(p);
            gal_hpop_(p);
            p->tk.selfclosing = 0;
            return 0;
        }
        case GAL_A_form:
            gal_herr_(p, "form-in-table");
            if (p->form && !gal_hhastemplate_(p)) return 0;
            {
                i32 n = gal_hinserthtml_(p);
                if (!gal_hhastemplate_(p)) p->form = n;
                gal_hpop_(p);
            }
            return 0;
        }
    } else if (p->ty == GAL_TK_END) {
        switch (p->tag) {
        case GAL_A_table:
            if (!gal_hinscope_(p, GAL_A_table, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
            gal_hpopname_(p, GAL_A_table);
            gal_hresetmode_(p);
            return 0;
        case GAL_A_body: case GAL_A_caption: case GAL_A_col: case GAL_A_colgroup: case GAL_A_html:
        case GAL_A_tbody: case GAL_A_td: case GAL_A_tfoot: case GAL_A_th: case GAL_A_thead: case GAL_A_tr:
            gal_herr_(p, "unexpected-end-tag");
            return 0;
        case GAL_A_template:
            return gal_hmode_(p, GAL_IM_INHEAD);
        }
    } else if (p->ty == GAL_TK_EOF) {
        return gal_hmode_(p, GAL_IM_INBODY);
    }
    gal_herr_(p, "foster-parenting");
    p->foster = 1;
    b32 r = gal_hmode_(p, GAL_IM_INBODY);
    p->foster = 0;
    return r;
}

static b32 gal_hintabletext_(gal_hp *p)
{
    if (p->ty == GAL_TK_CHARS) {
        if (p->cc == GAL_CC_NUL) { gal_herr_(p, "unexpected-null-character"); return 0; }
        gal_bputs_(p->t, &p->ttext, p->cs);
        return 0;
    }
    gal_str s = {p->ttext.data, p->ttext.len};
    b32 nonws = 0;
    for (iz k = 0; k < s.len && !nonws; k++) nonws = !gal_isspace_((u8)s.data[k]);
    if (nonws) {
        // reprocess as in table's "anything else": foster parented, in body
        gal_herr_(p, "foster-parenting-text");
        i32 ty = p->ty, cc = p->cc;
        gal_str cs = p->cs;
        p->ty = GAL_TK_CHARS;
        // split by class again: in body only cares whether a run has non-space
        iz k = 0;
        while (k < s.len) {
            iz j = k;
            b32 ws = gal_isspace_((u8)s.data[k]);
            while (j < s.len && (b32)gal_isspace_((u8)s.data[j]) == ws) j++;
            p->cs.data = s.data + k;
            p->cs.len = j - k;
            p->cc = ws ? GAL_CC_WS : GAL_CC_OTHER;
            p->foster = 1;
            gal_hmode_(p, GAL_IM_INBODY);
            p->foster = 0;
            k = j;
        }
        p->ty = ty;
        p->cc = cc;
        p->cs = cs;
    } else {
        gal_htext_(p, s);
    }
    p->ttext.len = 0;
    p->mode = p->orig;
    return 1;
}

static b32 gal_hincaption_(gal_hp *p)
{
    b32 reprocess = 0;
    if (END(caption) || END(table) ||
        (p->ty == GAL_TK_START && TAGIN(GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_tbody, GAL_A_td,
                                        GAL_A_tfoot, GAL_A_th, GAL_A_thead, GAL_A_tr))) {
        reprocess = !END(caption);
        if (!gal_hinscope_(p, GAL_A_caption, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-tag"); return 0; }
        gal_hgenimplied_(p, 0);
        if (!gal_his_(p, gal_hcur_(p), GAL_A_caption)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, GAL_A_caption);
        gal_hclearafe_(p);
        p->mode = GAL_IM_INTABLE;
        return reprocess;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_body, GAL_A_col, GAL_A_colgroup, GAL_A_html, GAL_A_tbody,
                                     GAL_A_td, GAL_A_tfoot, GAL_A_th, GAL_A_thead, GAL_A_tr)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    return gal_hmode_(p, GAL_IM_INBODY);
}

static b32 gal_hincolgroup_(gal_hp *p)
{
    if (ISWS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (START(col)) {
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        return 0;
    }
    if (END(colgroup)) {
        if (!gal_his_(p, gal_hcur_(p), GAL_A_colgroup)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hpop_(p);
        p->mode = GAL_IM_INTABLE;
        return 0;
    }
    if (END(col)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
    if (START(template) || END(template)) return gal_hmode_(p, GAL_IM_INHEAD);
    if (p->ty == GAL_TK_EOF) return gal_hmode_(p, GAL_IM_INBODY);
    if (!gal_his_(p, gal_hcur_(p), GAL_A_colgroup)) { gal_herr_(p, "unexpected-token"); return 0; }
    gal_hpop_(p);
    p->mode = GAL_IM_INTABLE;
    return 1;
}

static b32 gal_hintbody_(gal_hp *p)
{
    if (START(tr)) {
        gal_hcleartable_(p, 1);
        gal_hinserthtml_(p);
        p->mode = GAL_IM_INROW;
        return 0;
    }
    if (START(th) || START(td)) {
        gal_herr_(p, "cell-without-row");
        gal_hcleartable_(p, 1);
        gal_hinsertbare_(p, GAL_A_tr);
        p->mode = GAL_IM_INROW;
        return 1;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_tbody, GAL_A_tfoot, GAL_A_thead)) {
        if (!gal_hinscope_(p, p->tag, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hcleartable_(p, 1);
        gal_hpop_(p);
        p->mode = GAL_IM_INTABLE;
        return 0;
    }
    if ((p->ty == GAL_TK_START && TAGIN(GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_tbody,
                                        GAL_A_tfoot, GAL_A_thead)) || END(table)) {
        if (!gal_hinscope_(p, GAL_A_tbody, GAL_SC_TABLE) && !gal_hinscope_(p, GAL_A_thead, GAL_SC_TABLE) &&
            !gal_hinscope_(p, GAL_A_tfoot, GAL_SC_TABLE)) {
            gal_herr_(p, "unexpected-tag");
            return 0;
        }
        gal_hcleartable_(p, 1);
        gal_hpop_(p);
        p->mode = GAL_IM_INTABLE;
        return 1;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_body, GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_html,
                                     GAL_A_td, GAL_A_th, GAL_A_tr)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    return gal_hmode_(p, GAL_IM_INTABLE);
}

static b32 gal_hinrow_(gal_hp *p)
{
    if (START(th) || START(td)) {
        gal_hcleartable_(p, 2);
        gal_hinserthtml_(p);
        p->mode = GAL_IM_INCELL;
        gal_hmarker_(p);
        return 0;
    }
    b32 trend = END(tr);
    b32 reproc = (p->ty == GAL_TK_START && TAGIN(GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_tbody,
                                                 GAL_A_tfoot, GAL_A_thead, GAL_A_tr)) || END(table);
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_tbody, GAL_A_tfoot, GAL_A_thead)) {
        if (!gal_hinscope_(p, p->tag, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        reproc = 1;
    }
    if (trend || reproc) {
        if (!gal_hinscope_(p, GAL_A_tr, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-tag"); return 0; }
        gal_hcleartable_(p, 2);
        gal_hpop_(p);
        p->mode = GAL_IM_INTBODY;
        return reproc;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_body, GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_html,
                                     GAL_A_td, GAL_A_th)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    return gal_hmode_(p, GAL_IM_INTABLE);
}

static void gal_hclosecell_(gal_hp *p)
{
    gal_hgenimplied_(p, 0);
    i32 c = gal_hcur_(p);
    if (!gal_his_(p, c, GAL_A_td) && !gal_his_(p, c, GAL_A_th)) gal_herr_(p, "end-tag-too-early");
    while (p->nst) {
        i32 x = gal_hcur_(p);
        gal_hpop_(p);
        if (gal_his_(p, x, GAL_A_td) || gal_his_(p, x, GAL_A_th)) break;
    }
    gal_hclearafe_(p);
    p->mode = GAL_IM_INROW;
}

static b32 gal_hincell_(gal_hp *p)
{
    if (END(td) || END(th)) {
        if (!gal_hinscope_(p, p->tag, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, 0);
        if (!gal_his_(p, gal_hcur_(p), p->tag)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, p->tag);
        gal_hclearafe_(p);
        p->mode = GAL_IM_INROW;
        return 0;
    }
    if (p->ty == GAL_TK_START && TAGIN(GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_tbody, GAL_A_td,
                                       GAL_A_tfoot, GAL_A_th, GAL_A_thead, GAL_A_tr)) {
        if (!gal_hinscope_(p, GAL_A_td, GAL_SC_TABLE) && !gal_hinscope_(p, GAL_A_th, GAL_SC_TABLE)) {
            gal_herr_(p, "unexpected-start-tag");   // fragment case
            return 0;
        }
        gal_hclosecell_(p);
        return 1;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_body, GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_html)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_table, GAL_A_tbody, GAL_A_tfoot, GAL_A_thead, GAL_A_tr)) {
        if (!gal_hinscope_(p, p->tag, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hclosecell_(p);
        return 1;
    }
    return gal_hmode_(p, GAL_IM_INBODY);
}

static void gal_hswitchtemplate_(gal_hp *p, i32 mode)
{
    if (p->ntm) p->ntm--;
    p->tm[p->ntm++] = mode;
    p->mode = mode;
}

static b32 gal_hintemplate_(gal_hp *p)
{
    switch (p->ty) {
    case GAL_TK_CHARS: case GAL_TK_COMMENT: case GAL_TK_PI: case GAL_TK_DOCTYPE:
        return gal_hmode_(p, GAL_IM_INBODY);
    case GAL_TK_START:
        switch (p->tag) {
        case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound: case GAL_A_link: case GAL_A_meta:
        case GAL_A_noframes: case GAL_A_script: case GAL_A_style: case GAL_A_template: case GAL_A_title:
            return gal_hmode_(p, GAL_IM_INHEAD);
        case GAL_A_caption: case GAL_A_colgroup: case GAL_A_tbody: case GAL_A_tfoot: case GAL_A_thead:
            gal_hswitchtemplate_(p, GAL_IM_INTABLE);
            return 1;
        case GAL_A_col: gal_hswitchtemplate_(p, GAL_IM_INCOLGROUP); return 1;
        case GAL_A_tr: gal_hswitchtemplate_(p, GAL_IM_INTBODY); return 1;
        case GAL_A_td: case GAL_A_th: gal_hswitchtemplate_(p, GAL_IM_INROW); return 1;
        }
        gal_hswitchtemplate_(p, GAL_IM_INBODY);
        return 1;
    case GAL_TK_END:
        if (END(template)) return gal_hmode_(p, GAL_IM_INHEAD);
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    case GAL_TK_EOF:
        if (!gal_hhastemplate_(p)) return 0;
        gal_herr_(p, "eof-in-template");
        gal_hpopname_(p, GAL_A_template);
        gal_hclearafe_(p);
        if (p->ntm) p->ntm--;
        gal_hresetmode_(p);
        return 1;
    }
    return 0;
}

static b32 gal_hafterbody_(gal_hp *p)
{
    if (ISWS) return gal_hmode_(p, GAL_IM_INBODY);
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, p->st[0]); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (END(html)) {
        if (p->ctx) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        p->mode = GAL_IM_AFTERAFTERBODY;
        return 0;
    }
    if (p->ty == GAL_TK_EOF) return 0;
    gal_herr_(p, "unexpected-token-after-body");
    p->mode = GAL_IM_INBODY;
    return 1;
}

static b32 gal_hinframeset_(gal_hp *p)
{
    if (ISWS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (START(frameset)) { gal_hinserthtml_(p); return 0; }
    if (END(frameset)) {
        if (p->nst <= 1) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hpop_(p);
        if (!p->ctx && !gal_his_(p, gal_hcur_(p), GAL_A_frameset)) p->mode = GAL_IM_AFTERFRAMESET;
        return 0;
    }
    if (START(frame)) {
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        return 0;
    }
    if (START(noframes)) return gal_hmode_(p, GAL_IM_INHEAD);
    if (p->ty == GAL_TK_EOF) {
        if (p->nst > 1) gal_herr_(p, "eof-in-frameset");
        return 0;
    }
    gal_herr_(p, "unexpected-token-in-frameset");
    return 0;
}

static b32 gal_hafterframeset_(gal_hp *p)
{
    if (ISWS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (END(html)) { p->mode = GAL_IM_AFTERAFTERFRAMESET; return 0; }
    if (START(noframes)) return gal_hmode_(p, GAL_IM_INHEAD);
    if (p->ty == GAL_TK_EOF) return 0;
    gal_herr_(p, "unexpected-token-after-frameset");
    return 0;
}

static b32 gal_hafterafter_(gal_hp *p, b32 frameset)
{
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, 0); return 0; }
    if (p->ty == GAL_TK_DOCTYPE || ISWS || START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (p->ty == GAL_TK_EOF) return 0;
    if (frameset) {
        if (START(noframes)) return gal_hmode_(p, GAL_IM_INHEAD);
        gal_herr_(p, "unexpected-token-after-after-frameset");
        return 0;
    }
    gal_herr_(p, "unexpected-token-after-after-body");
    p->mode = GAL_IM_INBODY;
    return 1;
}

static b32 gal_hmode_(gal_hp *p, i32 mode)
{
    switch (mode) {
    case GAL_IM_INITIAL: return gal_hinitial_(p);
    case GAL_IM_BEFOREHTML: return gal_hbeforehtml_(p);
    case GAL_IM_BEFOREHEAD: return gal_hbeforehead_(p);
    case GAL_IM_INHEAD: return gal_hinhead_(p);
    case GAL_IM_INHEADNOSCRIPT: return gal_hinheadnoscript_(p);
    case GAL_IM_AFTERHEAD: return gal_hafterhead_(p);
    case GAL_IM_INBODY: return gal_hinbody_(p);
    case GAL_IM_TEXT: return gal_htext_mode_(p);
    case GAL_IM_INTABLE: return gal_hintable_(p);
    case GAL_IM_INTABLETEXT: return gal_hintabletext_(p);
    case GAL_IM_INCAPTION: return gal_hincaption_(p);
    case GAL_IM_INCOLGROUP: return gal_hincolgroup_(p);
    case GAL_IM_INTBODY: return gal_hintbody_(p);
    case GAL_IM_INROW: return gal_hinrow_(p);
    case GAL_IM_INCELL: return gal_hincell_(p);
    case GAL_IM_INTEMPLATE: return gal_hintemplate_(p);
    case GAL_IM_AFTERBODY: return gal_hafterbody_(p);
    case GAL_IM_INFRAMESET: return gal_hinframeset_(p);
    case GAL_IM_AFTERFRAMESET: return gal_hafterframeset_(p);
    case GAL_IM_AFTERAFTERBODY: return gal_hafterafter_(p, 0);
    case GAL_IM_AFTERAFTERFRAMESET: return gal_hafterafter_(p, 1);
    }
    return 0;
}

// HTML in foreign content: pop back to HTML, then the insertion mode's
// rules (directly: the adjusted current node may still be foreign in the
// fragment case).
static b32 gal_hbreakout_(gal_hp *p)
{
    gal_herr_(p, "html-in-foreign-content");
    for (;;) {
        i32 c = gal_hcur_(p);
        if (!c || NODE(c).ns == GAL_NS_HTML || gal_hmathtextip_(p, c) || gal_hhtmlip_(p, c)) break;
        gal_hpop_(p);
    }
    return gal_hmode_(p, p->mode);
}

// Foreign content.
static b32 gal_hforeign_(gal_hp *p)
{
    switch (p->ty) {
    case GAL_TK_CHARS:
        if (p->cc == GAL_CC_NUL) {
            gal_herr_(p, "unexpected-null-character");
            for (iz k = 0; k < p->cs.len; k++) gal_htext_(p, S(GAL_FFFD));
            return 0;
        }
        gal_htext_(p, p->cs);
        if (p->cc == GAL_CC_OTHER) p->fsok = 0;
        return 0;
    case GAL_TK_COMMENT: case GAL_TK_PI: gal_hcomment_(p, -1); return 0;
    case GAL_TK_DOCTYPE: gal_herr_(p, "unexpected-doctype"); return 0;
    case GAL_TK_START: {
        b32 out = TAGIN(GAL_A_b, GAL_A_big, GAL_A_blockquote, GAL_A_body, GAL_A_br, GAL_A_center,
                        GAL_A_code, GAL_A_dd, GAL_A_div, GAL_A_dl, GAL_A_dt, GAL_A_em, GAL_A_embed,
                        GAL_A_h1, GAL_A_h2, GAL_A_h3, GAL_A_h4, GAL_A_h5, GAL_A_h6, GAL_A_head,
                        GAL_A_hr, GAL_A_i, GAL_A_img, GAL_A_li, GAL_A_listing, GAL_A_menu, GAL_A_meta,
                        GAL_A_nobr, GAL_A_ol, GAL_A_p, GAL_A_pre, GAL_A_ruby, GAL_A_s, GAL_A_small,
                        GAL_A_span, GAL_A_strong, GAL_A_strike, GAL_A_sub, GAL_A_sup, GAL_A_table,
                        GAL_A_tt, GAL_A_u, GAL_A_ul, GAL_A_var);
        if (!out && p->tag == GAL_A_font) {
            out = gal_htokattr_(p, "color").data || gal_htokattr_(p, "face").data ||
                  gal_htokattr_(p, "size").data;
        }
        if (out) return gal_hbreakout_(p);
        i32 acn = gal_hadjcur_(p);
        i32 ns = NODE(acn).ns;
        gal_str name = {p->tk.name.data, p->tk.name.len};
        gal_atom a = p->tag;
        if (ns == GAL_NS_SVG) {
            gal_str m = gal_hmap_(gal_svgtags_, (i32)countof(gal_svgtags_), name);
            if (m.data != name.data) a = gal_intern_(p->t, p->d, m);
        }
        gal_hinsert_(p, ns, a, ns == GAL_NS_SVG ? GAL_ADJ_SVG : GAL_ADJ_MATHML);
        if (p->tk.selfclosing) {
            gal_hpop_(p);
            p->tk.selfclosing = 0;
        }
        return 0;
    }
    case GAL_TK_END: {
        if (p->tag == GAL_A_br || p->tag == GAL_A_p) return gal_hbreakout_(p);
        i32 c = gal_hcur_(p);
        if (p->tag == GAL_A_script && NODE(c).ns == GAL_NS_SVG && NODE(c).name == GAL_A_script) {
            gal_hpop_(p);
            return 0;
        }
        gal_str tn = {p->tk.name.data, p->tk.name.len};
        i32 k = p->nst - 1;
        if (!gal_strieq_(gal_atom_name(p->d, NODE(c).name), tn)) gal_herr_(p, "unexpected-end-tag");
        for (;;) {
            if (k == 0) return 0;
            i32 n = p->st[k];
            if (gal_strieq_(gal_atom_name(p->d, NODE(n).name), tn)) {
                gal_hpopto_(p, n);
                return 0;
            }
            k--;
            if (NODE(p->st[k]).ns == GAL_NS_HTML) return gal_hmode_(p, p->mode);
        }
    }
    }
    return 0;
}

// The tree construction dispatcher, for the current token.
static void gal_hdispatch_(gal_hp *p)
{
    for (i32 guard = 0; guard < 64; guard++) {
        i32 acn = gal_hadjcur_(p);
        b32 html = !acn || NODE(acn).ns == GAL_NS_HTML || p->ty == GAL_TK_EOF;
        if (!html && gal_hmathtextip_(p, acn)) {
            html = p->ty == GAL_TK_CHARS ||
                   (p->ty == GAL_TK_START && p->tag != GAL_A_mglyph && p->tag != GAL_A_malignmark);
        }
        if (!html && p->ty == GAL_TK_START && p->tag == GAL_A_svg &&
            NODE(acn).ns == GAL_NS_MATHML && NODE(acn).name == GAL_A_annotation_xml) html = 1;
        if (!html && gal_hhtmlip_(p, acn) && (p->ty == GAL_TK_START || p->ty == GAL_TK_CHARS)) html = 1;
        b32 again = html ? gal_hmode_(p, p->mode) : gal_hforeign_(p);
        if (!again) return;
    }
}

// Characters: split into runs of one class (whitespace, NUL, other), as
// the insertion modes treat the classes differently.
static void gal_hchars_(gal_hp *p, gal_str s)
{
    p->ty = GAL_TK_CHARS;
    // fast path: text in body or in an element of text
    i32 acn = gal_hadjcur_(p);
    if ((p->mode == GAL_IM_TEXT || p->mode == GAL_IM_INBODY) && acn && NODE(acn).ns == GAL_NS_HTML) {
        b32 nul = 0, other = 0;
        for (iz k = 0; k < s.len; k++) {
            u8 c = (u8)s.data[k];
            if (!c) { nul = 1; break; }
            if (!gal_isspace_(c)) other = 1;
        }
        if (!nul) {
            p->cs = s;
            p->cc = other ? GAL_CC_OTHER : GAL_CC_WS;
            gal_hdispatch_(p);
            return;
        }
    }
    iz k = 0;
    while (k < s.len) {
        u8 c = (u8)s.data[k];
        i32 cls = !c ? GAL_CC_NUL : gal_isspace_(c) ? GAL_CC_WS : GAL_CC_OTHER;
        iz j = k + 1;
        while (j < s.len) {
            u8 d = (u8)s.data[j];
            i32 dc = !d ? GAL_CC_NUL : gal_isspace_(d) ? GAL_CC_WS : GAL_CC_OTHER;
            if (dc != cls) break;
            j++;
        }
        p->cs.data = s.data + k;
        p->cs.len = j - k;
        p->cc = cls;
        gal_hdispatch_(p);
        k = j;
    }
}

static b32 gal_hvoid_(gal_atom a)
{
    switch (a) {
    case GAL_A_area: case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound: case GAL_A_br:
    case GAL_A_col: case GAL_A_embed: case GAL_A_frame: case GAL_A_hr: case GAL_A_image: case GAL_A_img:
    case GAL_A_input: case GAL_A_keygen: case GAL_A_link: case GAL_A_meta: case GAL_A_param:
    case GAL_A_source: case GAL_A_track: case GAL_A_wbr:
        return 1;
    }
    return 0;
}

#undef START
#undef END
#undef ISWS
#undef TAGIN

// Keep the tree at most GAL_MAX_DEPTH elements deep: the children of an
// element at the limit are moved up to follow it. The parser keeps the
// stack of open elements below the limit, so this only fires for trees
// deepened by misnesting repairs (the adoption agency, foster parenting).
// Each node moves at most once; the walk is iterative.
static void gal_hflatten_(gal_doc *d)
{
    gal_node *N = d->nodes;
    i32 c = N[0].first, depth = 1;
    while (c) {
        if (N[c].first && depth >= GAL_MAX_DEPTH) {
            b32 elem = 0;
            for (i32 k = N[c].first; k && !elem; k = N[k].next) elem = N[k].type == GAL_ELEMENT;
            if (elem) {
                i32 after = c;
                while (N[c].first) {
                    i32 k = N[c].first;
                    gal_insert_(d, N[c].parent, k, N[after].next);
                    after = k;
                }
            }
        }
        if (N[c].first) { c = N[c].first; depth++; continue; }
        while (c && !N[c].next) { c = N[c].parent; depth--; }
        if (c) c = N[c].next;
    }
}

static b32 gal_hhasattr_(gal_doc *d, i32 n, gal_atom a)
{
    for (i32 j = 0; j < d->nodes[n].nattr; j++) {
        gal_attr *x = &d->attrs[d->nodes[n].attr + j];
        if (x->name == a && x->ns == GAL_NS_NONE) return 1;
    }
    return 0;
}

// The next node in tree order within the subtree of root, or 0.
static i32 gal_hnext_(gal_node *N, i32 c, i32 root)
{
    if (N[c].first) return N[c].first;
    while (c != root && !N[c].next) c = N[c].parent;
    return c == root ? 0 : N[c].next;
}

// A select's selectedcontent element shows a copy of the selected
// option's contents (the customizable select). The result of the
// option insertion steps run during parsing is the same as running them
// once at the end: the last option with a selected attribute, else the
// first enabled option, deep-copied into the first selectedcontent.
static void gal_hselectedcontent_(gal_t *t, gal_doc *d)
{
    i32 nn = d->nnodes;
    for (i32 sel = 1; sel < nn; sel++) {
        gal_node *N = d->nodes;
        if (N[sel].type != GAL_ELEMENT || N[sel].ns != GAL_NS_HTML || N[sel].name != GAL_A_select) continue;
        if (gal_hhasattr_(d, sel, GAL_A_multiple)) continue;
        i32 sc = 0, chosen = 0, firstok = 0;
        for (i32 c = gal_hnext_(N, sel, sel); c; c = gal_hnext_(N, c, sel)) {
            if (N[c].type != GAL_ELEMENT || N[c].ns != GAL_NS_HTML) continue;
            if (N[c].name == GAL_A_selectedcontent && !sc) sc = c;
            if (N[c].name != GAL_A_option) continue;
            if (gal_hhasattr_(d, c, GAL_A_selected)) chosen = c;
            b32 dis = gal_hhasattr_(d, c, GAL_A_disabled);
            i32 par = N[c].parent;
            if (N[par].ns == GAL_NS_HTML && N[par].name == GAL_A_optgroup && gal_hhasattr_(d, par, GAL_A_disabled)) dis = 1;
            if (!dis && !firstok) firstok = c;
        }
        if (!chosen) chosen = firstok;
        if (!sc || !chosen) continue;
        b32 inside = 0;
        for (i32 a = sc; a && !inside; a = N[a].parent) inside = a == chosen;
        if (inside) continue;
        while (N[sc].first) gal_unlink_(d, N[sc].first);
        // copy: walk the option's subtree, mirroring each node under the
        // copy of its parent
        i32 src = N[chosen].first, dst = sc;
        while (src) {
            i32 cp = gal_nodenew_(t, d, d->nodes[src].type);
            N = d->nodes;
            N[cp].ns = N[src].ns;
            N[cp].flags = N[src].flags;
            N[cp].name = N[src].name;
            if (N[src].type == GAL_ELEMENT) { N[cp].attr = N[src].attr; N[cp].nattr = N[src].nattr; }
            N[cp].text = N[src].text;
            gal_insert_(d, dst, cp, 0);
            if (N[src].first) { src = N[src].first; dst = cp; continue; }
            while (src != chosen && !N[src].next) { src = N[src].parent; dst = N[dst].parent; }
            src = src == chosen ? 0 : N[src].next;
        }
    }
}

typedef struct {
    gal_t          t;
    gal_ctx       *cx;
    gal_arena     *arena;
    gal_str        html;
    gal_parseopts  opts;
    gal_doc       *doc;
} gal_parserun;

static void gal_parse_(void *arg)
{
    gal_parserun *R = (gal_parserun *)arg;
    gal_t *t = &R->t;
    gal_doc *d = gal_docnew_(t, R->cx, R->arena);
    R->doc = d;
    gal_docreserve_(t, d, R->html.len);
    gal_hp hp, *p = &hp;
    gal_zero_(p, (iz)sizeof(*p));
    p->t = t;
    p->d = d;
    gal_tinit_(&p->tk, t, gal_hprep_(t, R->html, 1));
    p->tk.doc = d;
    p->st = NEW(t, GAL_MAX_DEPTH, i32);
    p->afe = NEW(t, GAL_HAFEMAX + 1, i32);
    p->tm = NEW(t, GAL_MAX_DEPTH + 1, i32);
    p->fsok = 1;
    p->scripting = R->opts.scripting != 0;
    d->x->scripting = (u8)p->scripting;
    p->srcdoc = R->opts.iframe_srcdoc != 0;
    gal_hmkgrow_(p);
    if (R->opts.context.len > 0) {
        // the fragment case: a detached context element, a root html
        i32 cxn = gal_nodenew_(t, d, GAL_ELEMENT);
        gal_hmkgrow_(p);
        NODE(cxn).ns = R->opts.context_ns ? R->opts.context_ns : GAL_NS_HTML;
        NODE(cxn).name = gal_intern_(t, d, R->opts.context);
        p->ctx = cxn;
        i32 root = gal_nodenew_(t, d, GAL_ELEMENT);
        gal_hmkgrow_(p);
        NODE(root).ns = GAL_NS_HTML;
        NODE(root).name = GAL_A_html;
        gal_insert_(d, 0, root, 0);
        p->root = root;
        d->x->fragment = root;
        gal_hpush_(p, root);
        if (NODE(cxn).ns == GAL_NS_HTML) {
            switch (NODE(cxn).name) {
            case GAL_A_title: case GAL_A_textarea: p->tk.state = GAL_TS_RCDATA; break;
            case GAL_A_style: case GAL_A_xmp: case GAL_A_iframe: case GAL_A_noembed: case GAL_A_noframes:
                p->tk.state = GAL_TS_RAWTEXT; break;
            case GAL_A_script: p->tk.state = GAL_TS_SCRIPT; break;
            case GAL_A_noscript: if (p->scripting) p->tk.state = GAL_TS_RAWTEXT; break;
            case GAL_A_plaintext: p->tk.state = GAL_TS_PLAINTEXT; break;
            case GAL_A_template: p->tm[p->ntm++] = GAL_IM_INTEMPLATE; break;
            }
        }
        gal_hresetmode_(p);
    }
    for (;;) {
        i32 acn = gal_hadjcur_(p);
        p->tk.foreign = acn && NODE(acn).ns != GAL_NS_HTML;
        i32 ty = gal_tnext_(&p->tk);
        if (p->skiplf) {
            p->skiplf = 0;
            if (ty == GAL_TK_CHARS) {
                gal_str s = gal_tcharsof_(&p->tk);
                if (s.len && s.data[0] == '\n') {
                    s.data++;
                    s.len--;
                }
                if (s.len) gal_hchars_(p, s);
                continue;
            }
        }
        if (ty == GAL_TK_CHARS) {
            gal_hchars_(p, gal_tcharsof_(&p->tk));
            continue;
        }
        p->ty = ty;
        if (ty == GAL_TK_START || ty == GAL_TK_END) {
            gal_str nm = {p->tk.name.data, p->tk.name.len};
            p->tag = gal_intern_(t, d, nm);
            // past the depth limit: count unmatched start tags, and let
            // end tags uncount them
            if (ty == GAL_TK_END && p->over) { p->over--; continue; }
            if (ty == GAL_TK_START && p->nst >= GAL_HFULL && !p->tk.selfclosing && !gal_hvoid_(p->tag)) {
                gal_limit_(t, S("element nesting deeper than GAL_MAX_DEPTH"));
                i32 par, ref;
                gal_hplace_(p, 0, &par, &ref);
                i32 cur = gal_hcur_(p);
                i32 ns = cur ? NODE(cur).ns : GAL_NS_HTML;
                i32 n = gal_hcreate_(p, ns, p->tag, ns == GAL_NS_SVG ? GAL_ADJ_SVG : ns == GAL_NS_MATHML ? GAL_ADJ_MATHML : 0);
                gal_hput_(p, n, par, ref);
                p->over++;
                continue;
            }
        }
        gal_hdispatch_(p);
        if (ty == GAL_TK_START && p->tk.selfclosing) {
            gal_herr_(p, "non-void-html-element-start-tag-with-trailing-solidus");
            p->tk.selfclosing = 0;
        }
        if (ty == GAL_TK_EOF) break;
    }
    while (p->nst) gal_hpop_(p);
    d->nerrors = p->tk.nerrors;
    if (p->hassc) gal_hselectedcontent_(t, d);
    gal_hflatten_(d);
    gal_numberelems_(t, d);
}

gal_doc *gal_parse_ex(gal_ctx *cx, gal_arena *a, gal_str html, gal_parseopts const *opts)
{
    if (!cx || !a || html.len < 0 || (html.len && !html.data)) return 0;
    gal_parserun R;
    gal_zero_(&R, (iz)sizeof(R));
    R.t.cx = cx;
    R.t.arena = a;
    R.cx = cx;
    R.arena = a;
    R.html = html;
    if (opts) R.opts = *opts;
    if (!gal_run_(&R.t, &cx->host, gal_parse_, &R)) {
        if (!R.doc) return 0;
        R.doc->failed = 1;
        gal_diag_(&R.t, GAL_D_OOM, S("out of memory while parsing"), S(""), -1);
    }
    return R.doc;
}

gal_doc *gal_parse(gal_ctx *cx, gal_arena *a, gal_str html)
{
    return gal_parse_ex(cx, a, html, 0);
}
#undef NODE
