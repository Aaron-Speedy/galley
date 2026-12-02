// ======================================================================
//                            IMPLEMENTATION
// ======================================================================
#ifdef GALLEY_IMPLEMENTATION

// Out of memory unwinds to the public entry point, which returns at once
// without touching its locals, so GCC's warning that they might be
// clobbered does not apply.
#if defined(__GNUC__) && !defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wclobbered"
#endif

// Short names for the implementation only; undefined again at the end.
#define i8  int8_t
#define i16 int16_t
#define i32 int32_t
#define i64 int64_t
#define u8  uint8_t
#define u16 uint16_t
#define u32 uint32_t
#define u64 uint64_t
#define iz  ptrdiff_t
#define uz  size_t
#define b32 int32_t
#define f32 float
#define f64 double

#if defined(__GNUC__) || defined(__clang__)
#  define gal_alignof_(t) __alignof__(t)
#  define GAL_NOINLINE __attribute__((noinline))
#  define GAL_LIKELY(x) __builtin_expect(!!(x), 1)
#  define GAL_UNLIKELY(x) __builtin_expect(!!(x), 0)
#  ifdef GALLEY_DEBUG
#    define gal_assert(c) while (!(c)) __builtin_trap()
#  else
#    define gal_assert(c) while (!(c)) __builtin_unreachable()
#  endif
#else
#  define gal_alignof_(t) 16
#  define GAL_NOINLINE
#  define GAL_LIKELY(x) (x)
#  define GAL_UNLIKELY(x) (x)
#  define gal_assert(c) (void)0
#endif

#define countof(a)  ((iz)(sizeof(a) / sizeof(*(a))))
#define S(s)        GAL_S(s)
#define GAL_MIN(a, b) ((a) < (b) ? (a) : (b))
#define GAL_MAX(a, b) ((a) > (b) ? (a) : (b))

// ----------------------------------------------------------------------
// Memory
// ----------------------------------------------------------------------

typedef struct gal_chunk gal_chunk;
struct gal_chunk {
    gal_chunk *prev;
    iz         size;
};

// Plain loops: compilers turn them into memset and memcpy (see
// "Requirements"), and they keep the core free of <string.h>.
static void gal_zero_(void *p, iz n)
{
    u8 *d = (u8 *)p;
    for (iz i = 0; i < n; i++) d[i] = 0;
}

static void gal_cpy_(void *dst, void const *src, iz n)
{
    u8 *d = (u8 *)dst;
    u8 const *s = (u8 const *)src;
    for (iz i = 0; i < n; i++) d[i] = s[i];
}

static void gal_move_(void *dst, void const *src, iz n)
{
    u8 *d = (u8 *)dst;
    u8 const *s = (u8 const *)src;
    if (d < s) for (iz i = 0; i < n; i++) d[i] = s[i];
    else for (iz i = n; i-- > 0;) d[i] = s[i];
}

void *gal_alloc(gal_arena *a, iz size, iz align)
{
    if (size < 0 || align <= 0 || (align & (align-1))) return 0;
    for (;;) {
        if (a->beg) {
            iz pad = (iz)(-(uintptr_t)a->beg & (uintptr_t)(align - 1));
            if (size <= a->end - a->beg - pad) {
                char *r = a->beg + pad;
                a->beg = r + size;
                gal_zero_(r, size);
                return r;
            }
        }
        if (!a->grow) return 0;
        iz hdr = (iz)sizeof(gal_chunk);
        if (size > PTRDIFF_MAX/2 - hdr - align) return 0;
        iz want = size + hdr + align;
        iz got  = want;
        void *blk = a->grow(a->ctx, &got);
        if (!blk) return 0;
        if (got < want) {
            if (a->drop) a->drop(a->ctx, blk, got);
            return 0;
        }
        gal_chunk *c = (gal_chunk *)blk;
        c->prev  = (gal_chunk *)a->chain;
        c->size  = got;
        a->chain = c;
        a->beg   = (char *)(c + 1);
        a->end   = (char *)blk + got;
    }
}

gal_mark gal_save(gal_arena *a)
{
    gal_mark m = {a->beg, a->end, a->chain};
    return m;
}

void gal_reset(gal_arena *a, gal_mark m)
{
    while (a->chain && a->chain != m.chain) {
        gal_chunk *c = (gal_chunk *)a->chain;
        a->chain = c->prev;
        if (a->drop) a->drop(a->ctx, c, c->size);
    }
    a->beg = m.beg;
    a->end = m.end;
}

void gal_freechain(gal_arena *a)
{
    gal_mark none = {0, 0, 0};
    gal_reset(a, none);
}

// Move every block grown in src onto dst's chain, so that dst frees them;
// src is left empty. Used to hand worker arenas back to the document.
static void gal_splice_(gal_arena *dst, gal_arena *src)
{
    gal_chunk *newest = (gal_chunk *)src->chain;
    if (!newest) return;
    gal_chunk *oldest = newest;
    while (oldest->prev) oldest = oldest->prev;
    // dst's current block stays the one it allocates from; the spliced
    // blocks go below it in the chain, so a later gal_reset to a mark
    // taken before them still frees them.
    oldest->prev = (gal_chunk *)dst->chain;
    if (dst->chain) {
        gal_chunk *top = (gal_chunk *)dst->chain;
        oldest->prev = top->prev;
        top->prev = newest;
    } else {
        dst->chain = newest;
    }
    src->chain = 0;
    src->beg = src->end = 0;
}

// ----------------------------------------------------------------------
// Work: an arena and a place to unwind to
// ----------------------------------------------------------------------

// A gal_t is the state of one thread of work inside an entry point: the
// arena it allocates from, and where out-of-memory unwinds to. Workers
// each get their own. Every internal function that may allocate takes one.
typedef struct gal_t gal_t;
struct gal_t {
    gal_ctx   *cx;
    gal_arena *arena;
    gal_doc   *doc;
    void      *env[GAL_ENV_WORDS];
    b32        oom;
    i32        limit;     // a GAL_D_LIMIT was reported (once per entry)
    i32        worker;    // worker number, 0 on the calling thread
    gal_str    urlbase;   // url() values parsed now resolve against this (empty: as written)
};

#if defined(GALLEY_SETJMP)
// For compilers without __builtin_setjmp (and to use the C library's):
// setjmp and longjmp, with the jmp_buf in the env words.
#  include <setjmp.h>
#  define GAL_BUILTIN_UNWIND 1
typedef char gal_jmpfits_[sizeof(jmp_buf) <= sizeof(void *) * GAL_ENV_WORDS ? 1 : -1];
GAL_NOINLINE static i32 gal_bexec_(void **env, void (*fn)(void *), void *arg)
{
    if (setjmp(*(jmp_buf *)env)) return 0;
    fn(arg);
    return 1;
}
GAL_NOINLINE static void gal_braise_(void **env)
{
    longjmp(*(jmp_buf *)env, 1);
}
#elif defined(__GNUC__) || defined(__clang__)
#  define GAL_BUILTIN_UNWIND 1
GAL_NOINLINE static i32 gal_bexec_(void **env, void (*fn)(void *), void *arg)
{
    if (__builtin_setjmp(env)) return 0;
    fn(arg);
    return 1;
}
GAL_NOINLINE static void gal_braise_(void **env)
{
    __builtin_longjmp(env, 1);
}
#endif

// Run fn(arg) under t; 0 if it unwound (out of memory).
static b32 gal_run_(gal_t *t, gal_host const *h, void (*fn)(void *), void *arg)
{
    if (h && h->execute) return h->execute(t->env, fn, arg);
#ifdef GAL_BUILTIN_UNWIND
    return gal_bexec_(t->env, fn, arg);
#else
    fn(arg);
    return 1;
#endif
}

static void gal_raise_(gal_t *t);

// Out of memory: unwind to the entry point.
static void gal_oom_(gal_t *t)
{
    t->oom = 1;
    gal_raise_(t);
}

static void *gal_new_(gal_t *t, iz count, iz size, iz align)
{
    if (count < 0 || (size && count > PTRDIFF_MAX/size)) gal_oom_(t);
    void *p = gal_alloc(t->arena, count*size, align);
    if (!p) gal_oom_(t);
    return p;
}
#define NEW(t, n, ty) ((ty *)gal_new_(t, n, (iz)sizeof(ty), (iz)gal_alignof_(ty)))

// Allocation without zeroing, for buffers about to be filled.
static void *gal_newraw_(gal_t *t, iz count, iz size, iz align)
{
    if (count < 0 || (size && count > PTRDIFF_MAX/size)) gal_oom_(t);
    gal_arena *a = t->arena;
    iz n = count*size;
    if (a->beg) {
        iz pad = (iz)(-(uintptr_t)a->beg & (uintptr_t)(align - 1));
        if (n <= a->end - a->beg - pad) {
            char *r = a->beg + pad;
            a->beg = r + n;
            return r;
        }
    }
    return gal_new_(t, count, size, align);
}
#define NEWRAW(t, n, ty) ((ty *)gal_newraw_(t, n, (iz)sizeof(ty), (iz)gal_alignof_(ty)))

// Grow an array allocated in the arena to hold at least need elements.
// When the array is the last allocation in the arena it is extended in
// place; otherwise it moves (the old copy is garbage until the arena is
// freed, at most doubling the space used).
static void *gal_grow_(gal_t *t, void *p, i32 *cap, iz need, iz size, iz align)
{
    if (need <= *cap) return p;
    if (need > 0x3fffffff) gal_oom_(t);
    iz c = *cap ? *cap : 8;
    while (c < need) c *= 2;
    gal_arena *a = t->arena;
    if (p && (char *)p + *cap*size == a->beg && (c - *cap)*size <= a->end - a->beg) {
        gal_zero_(a->beg, (c - *cap)*size);
        a->beg += (c - *cap)*size;
        *cap = (i32)c;
        return p;
    }
    void *n = gal_newraw_(t, c, size, align);
    if (p) gal_cpy_(n, p, (iz)*cap*size);
    gal_zero_((char *)n + *cap*size, (c - *cap)*size);
    *cap = (i32)c;
    return n;
}
#define GROW(t, arr, cap, need) \
    ((iz)(need) <= (iz)(cap) ? (arr) : \
     ((arr) = gal_grow_(t, arr, &(cap), need, (iz)sizeof(*(arr)), (iz)gal_alignof_(*(arr)))))
#define PUSH(t, arr, n, cap) (GROW(t, arr, cap, (iz)(n)+1), &(arr)[(n)++])

// A growable byte buffer.
typedef struct { char *data; i32 len, cap; } gal_buf;

static void gal_bput_(gal_t *t, gal_buf *b, char const *s, iz n)
{
    if (n <= 0) return;
    if (n > 0x3fffffff - b->len) gal_oom_(t);
    GROW(t, b->data, b->cap, b->len + n);
    gal_cpy_(b->data + b->len, s, n);
    b->len += (i32)n;
}
static void gal_bputc_(gal_t *t, gal_buf *b, char c)
{
    if (b->len < b->cap) b->data[b->len++] = c;
    else gal_bput_(t, b, &c, 1);
}
static void gal_bputs_(gal_t *t, gal_buf *b, gal_str s) { gal_bput_(t, b, s.data, s.len); }

// The scheme of an absolute URL ("https:"), 0 when s has none.
static iz gal_urlscheme_(gal_str s)
{
    iz i = 0;
    if (!s.len || !((s.data[0] | 32) >= 'a' && (s.data[0] | 32) <= 'z')) return 0;
    while (i < s.len) {
        char c = s.data[i];
        if (c == ':') return i >= 1 ? i + 1 : 0;
        if (!((c | 32) >= 'a' && (c | 32) <= 'z') && !(c >= '0' && c <= '9') && c != '+' && c != '-' && c != '.') return 0;
        i++;
    }
    return 0;
}

// Append path p to b with dot segments removed (RFC 3986 5.2.4).
static void gal_urlpath_(gal_t *t, gal_buf *b, gal_str p)
{
    iz root = b->len;
    iz i = 0;
    while (i < p.len) {
        iz e = i + 1;
        while (e < p.len && p.data[e] != '/') e++;
        if (p.data[i] != '/') {     // a relative path's first segment
            while (e < p.len && p.data[e] != '/') e++;
        }
        gal_str seg = {p.data + i, e - i};   // "/name" (or "name" first)
        gal_str nm = seg.len && seg.data[0] == '/' ? (gal_str){seg.data + 1, seg.len - 1} : seg;
        b32 last = e >= p.len;
        if (nm.len == 1 && nm.data[0] == '.') {
            if (last) gal_bputc_(t, b, '/');
        } else if (nm.len == 2 && nm.data[0] == '.' && nm.data[1] == '.') {
            while (b->len > root && b->data[b->len - 1] != '/') b->len--;
            if (b->len > root) b->len--;
            if (last) gal_bputc_(t, b, '/');
        } else {
            if (seg.data[0] != '/' && b->len > root) gal_bputc_(t, b, '/');
            gal_bputs_(t, b, seg);
        }
        i = e;
    }
}

// Resolve reference r against absolute URL base (RFC 3986 5.2). r comes
// back as written when base is not absolute, r is absolute, or r is
// empty or a fragment ("#id": a reference into the document itself).
static b32 gal_strieq_(gal_str a, gal_str b);

// As the URL parser takes input: leading and trailing C0 controls and
// spaces trimmed, tabs and newlines anywhere dropped (attribute values
// often wrap). r itself when nothing changes.
static gal_str gal_urlclean_(gal_t *t, gal_str r)
{
    while (r.len && (u8)r.data[0] <= ' ') { r.data++; r.len--; }
    while (r.len && (u8)r.data[r.len - 1] <= ' ') r.len--;
    iz i = 0;
    while (i < r.len && r.data[i] != '\t' && r.data[i] != '\n' && r.data[i] != '\r') i++;
    if (i == r.len) return r;
    gal_buf b = {0, 0, 0};
    for (i = 0; i < r.len; i++) if (r.data[i] != '\t' && r.data[i] != '\n' && r.data[i] != '\r') gal_bputc_(t, &b, r.data[i]);
    return (gal_str){b.data ? b.data : "", b.len};
}

// A resolved URL percent-encoded as the URL parser leaves it: spaces,
// controls, quotes, angle brackets, backticks and non-ASCII bytes (and
// braces in the path); "\" is "/" in the path of a hierarchical URL.
static gal_str gal_urlencode_(gal_t *t, gal_str u, iz pathstart)
{
    iz i = 0;
    for (; i < u.len; i++) {
        u8 c = (u8)u.data[i];
        if (c <= ' ' || c >= 0x7f || c == '"' || c == '<' || c == '>' || c == '`' || c == '\\' || c == '{' || c == '}') break;
    }
    if (i == u.len) return u;
    static char const hex[] = "0123456789ABCDEF";
    gal_buf b = {0, 0, 0};
    b32 inpath = 1;
    for (i = 0; i < u.len; i++) {
        u8 c = (u8)u.data[i];
        if (c == '?' || c == '#') inpath = 0;
        if (c == '\\' && inpath && i >= pathstart) c = '/';
        if (c <= ' ' || c >= 0x7f || c == '"' || c == '<' || c == '>' || c == '`' ||
            (inpath && i >= pathstart && (c == '{' || c == '}'))) {
            gal_bputc_(t, &b, '%');
            gal_bputc_(t, &b, hex[c >> 4]);
            gal_bputc_(t, &b, hex[c & 15]);
        } else gal_bputc_(t, &b, (char)c);
    }
    return (gal_str){b.data, b.len};
}

static gal_str gal_urljoin_(gal_t *t, gal_str base, gal_str r)
{
    iz bs = gal_urlscheme_(base);
    r = gal_urlclean_(t, r);
    iz rs = gal_urlscheme_(r);
    if (rs) {
        // an absolute URL: only hierarchical (http, https, file) ones are
        // normalised; data: and the like stay as written
        gal_str sch = {r.data, rs};
        b32 hier = gal_strieq_(sch, S("http:")) || gal_strieq_(sch, S("https:")) || gal_strieq_(sch, S("file:"));
        return hier ? gal_urlencode_(t, r, rs) : r;
    }
    if (!bs || !r.len || r.data[0] == '#') return r;
    // base: scheme, authority, path, (query dropped)
    iz ae = bs, pe;
    b32 auth = bs + 1 < base.len && base.data[bs] == '/' && base.data[bs + 1] == '/';
    if (auth) { ae = bs + 2; while (ae < base.len && base.data[ae] != '/' && base.data[ae] != '?' && base.data[ae] != '#') ae++; }
    pe = ae;
    while (pe < base.len && base.data[pe] != '?' && base.data[pe] != '#') pe++;
    gal_buf b = {0, 0, 0};
    if (r.len >= 2 && r.data[0] == '/' && r.data[1] == '/') {          // network-path
        gal_bput_(t, &b, base.data, bs);
        gal_bputs_(t, &b, r);
    } else {
        iz rq = 0;     // r's path ends at ? or #
        while (rq < r.len && r.data[rq] != '?' && r.data[rq] != '#') rq++;
        gal_str rp = {r.data, rq}, rest = {r.data + rq, r.len - rq};
        gal_bput_(t, &b, base.data, ae);
        if (!rp.len) {
            gal_bput_(t, &b, base.data + ae, pe - ae);
            if (rest.len && rest.data[0] == '#') {   // keep the base's query
                iz qe = pe;
                while (qe < base.len && base.data[qe] != '#') qe++;
                gal_bput_(t, &b, base.data + pe, qe - pe);
            }
        } else if (rp.data[0] == '/') {
            gal_urlpath_(t, &b, rp);
        } else {
            // merge: the base path up to its last slash, then r's path
            gal_buf m = {0, 0, 0};
            iz ls = pe;
            while (ls > ae && base.data[ls - 1] != '/') ls--;
            if (ls == ae) gal_bputc_(t, &m, '/');
            else gal_bput_(t, &m, base.data + ae, ls - ae);
            gal_bputs_(t, &m, rp);
            gal_urlpath_(t, &b, (gal_str){m.data, m.len});
        }
        gal_bputs_(t, &b, rest);
    }
    return gal_urlencode_(t, (gal_str){b.data ? b.data : "", b.len}, bs);
}

// A url() value as parsed now: resolved against t->urlbase.
static gal_str gal_urlres_(gal_t *t, gal_str r) { return t->urlbase.len ? gal_urljoin_(t, t->urlbase, r) : r; }

static gal_str gal_strdup_(gal_t *t, gal_str s)
{
    gal_str r = {0, 0};
    if (s.len <= 0) { r.data = ""; return r; }
    char *p = NEWRAW(t, s.len, char);
    gal_cpy_(p, s.data, s.len);
    r.data = p;
    r.len = s.len;
    return r;
}

// ----------------------------------------------------------------------
// Strings and characters
// ----------------------------------------------------------------------

static b32 gal_streq_(gal_str a, gal_str b)
{
    if (a.len != b.len) return 0;
    for (iz i = 0; i < a.len; i++) if (a.data[i] != b.data[i]) return 0;
    return 1;
}

static u8 gal_lower_(u8 c) { return c >= 'A' && c <= 'Z' ? (u8)(c + 32) : c; }
static u8 gal_upper_(u8 c) { return c >= 'a' && c <= 'z' ? (u8)(c - 32) : c; }

// ASCII case-insensitive equality.
static b32 gal_strieq_(gal_str a, gal_str b)
{
    if (a.len != b.len) return 0;
    for (iz i = 0; i < a.len; i++) {
        if (gal_lower_((u8)a.data[i]) != gal_lower_((u8)b.data[i])) return 0;
    }
    return 1;
}

static b32 gal_isdigit_(i32 c) { return c >= '0' && c <= '9'; }
static b32 gal_isalpha_(i32 c) { return (c|32) >= 'a' && (c|32) <= 'z'; }
static b32 gal_ishex_(i32 c) { return gal_isdigit_(c) || ((c|32) >= 'a' && (c|32) <= 'f'); }
static i32 gal_hexval_(i32 c) { return c <= '9' ? c - '0' : (c|32) - 'a' + 10; }
// HTML's ASCII whitespace: tab, newline, form feed, carriage return, space.
static b32 gal_isspace_(i32 c) { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; }

static gal_str gal_trim_(gal_str s)
{
    while (s.len && gal_isspace_((u8)s.data[0])) { s.data++; s.len--; }
    while (s.len && gal_isspace_((u8)s.data[s.len-1])) s.len--;
    return s;
}

// Decode one code point of UTF-8 at s[*i], advancing *i. Invalid or
// truncated sequences give U+FFFD and advance by the maximal subpart, as
// the WHATWG decoder does.
static i32 gal_utf8_(u8 const *s, iz n, iz *i)
{
    iz k = *i;
    u8 c = s[k];
    if (c < 0x80) { *i = k + 1; return c; }
    i32 cp, need;
    u8 lo = 0x80, hi = 0xbf;
    if (c >= 0xc2 && c <= 0xdf)      { need = 1; cp = c & 0x1f; }
    else if (c >= 0xe0 && c <= 0xef) { need = 2; cp = c & 0x0f;
                                       if (c == 0xe0) lo = 0xa0;
                                       if (c == 0xed) hi = 0x9f; }
    else if (c >= 0xf0 && c <= 0xf4) { need = 3; cp = c & 0x07;
                                       if (c == 0xf0) lo = 0x90;
                                       if (c == 0xf4) hi = 0x8f; }
    else { *i = k + 1; return 0xfffd; }
    k++;
    for (i32 j = 0; j < need; j++, k++) {
        if (k >= n) { *i = k; return 0xfffd; }
        u8 b = s[k];
        if (b < lo || b > hi) { *i = k; return 0xfffd; }
        lo = 0x80; hi = 0xbf;
        cp = cp << 6 | (b & 0x3f);
    }
    *i = k;
    return cp;
}

// Encode a code point as UTF-8 into out (4 bytes room); returns the length.
static i32 gal_utf8enc_(i32 cp, char *out)
{
    u8 *o = (u8 *)out;
    if (cp < 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) cp = 0xfffd;
    if (cp < 0x80) { o[0] = (u8)cp; return 1; }
    if (cp < 0x800) { o[0] = (u8)(0xc0 | cp >> 6); o[1] = (u8)(0x80 | (cp & 63)); return 2; }
    if (cp < 0x10000) {
        o[0] = (u8)(0xe0 | cp >> 12); o[1] = (u8)(0x80 | (cp >> 6 & 63));
        o[2] = (u8)(0x80 | (cp & 63)); return 3;
    }
    o[0] = (u8)(0xf0 | cp >> 18); o[1] = (u8)(0x80 | (cp >> 12 & 63));
    o[2] = (u8)(0x80 | (cp >> 6 & 63)); o[3] = (u8)(0x80 | (cp & 63));
    return 4;
}

static u32 gal_hash_(gal_str s)
{
    u32 h = 0x811c9dc5u;
    for (iz i = 0; i < s.len; i++) h = (h ^ (u8)s.data[i]) * 0x01000193u;
    return h;
}

// Append a number to a buffer: integers exactly, others with up to
// `digits` decimals, trailing zeros dropped ("12.5", "-0.33").
static void gal_bputnum_(gal_t *t, gal_buf *b, f64 v, i32 digits)
{
    char tmp[64];
    i32 n = 0;
    if (v != v) { gal_bput_(t, b, "NaN", 3); return; }
    if (v < 0) { tmp[n++] = '-'; v = -v; }
    if (v > 1e15) { gal_bput_(t, b, tmp, n); gal_bput_(t, b, "inf", 3); return; }
    f64 scale = 1;
    for (i32 k = 0; k < digits; k++) scale *= 10;
    while (digits > 0 && v * scale > 1e18) { digits--; scale /= 10; }   // stay within u64
    u64 whole = (u64)(v * scale + 0.5);
    u64 ip = whole / (u64)scale, fp = whole % (u64)scale;
    if (n == 1 && whole == 0) n = 0;   // no "-0"
    char rev[24];
    i32 r = 0;
    do { rev[r++] = (char)('0' + ip % 10); ip /= 10; } while (ip);
    while (r) tmp[n++] = rev[--r];
    if (fp) {
        tmp[n++] = '.';
        for (i32 k = digits - 1; k >= 0; k--) {
            u64 p = 1;
            for (i32 j = 0; j < k; j++) p *= 10;
            tmp[n++] = (char)('0' + fp / p % 10);
        }
        while (tmp[n-1] == '0') n--;
    }
    gal_bput_(t, b, tmp, n);
}

static void gal_bputint_(gal_t *t, gal_buf *b, i64 v)
{
    char tmp[24];
    i32 n = 0;
    u64 u = v < 0 ? (u64)0 - (u64)v : (u64)v;
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (v < 0) tmp[n++] = '-';
    while (n) gal_bputc_(t, b, tmp[--n]);
}
