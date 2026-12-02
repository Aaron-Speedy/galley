// ----------------------------------------------------------------------
// Math, without libm: the same results on every platform
// ----------------------------------------------------------------------

typedef union { f64 f; u64 u; } gal_f64bits;

static f64 gal_fabs_(f64 x) { return x < 0 ? -x : x; }
static b32 gal_isnan_(f64 x) { return x != x; }
static b32 gal_isinf_(f64 x) { return !gal_isnan_(x) && gal_isnan_(x - x); }
static f64 gal_inf_(void) { gal_f64bits b; b.u = 0x7ff0000000000000ull; return b.f; }
static f64 gal_nan_(void) { gal_f64bits b; b.u = 0x7ff8000000000000ull; return b.f; }

// x = m * 2^e with m in [0.5, 1).
static f64 gal_frexp_(f64 x, i32 *e)
{
    gal_f64bits b;
    b.f = x;
    i32 ex = (i32)(b.u >> 52 & 0x7ff);
    if (!ex) {   // subnormal or zero
        if (x == 0) { *e = 0; return x; }
        x *= 18014398509481984.0;   // 2^54
        b.f = x;
        ex = (i32)(b.u >> 52 & 0x7ff) - 54;
    }
    *e = ex - 1022;
    b.u = (b.u & ~(0x7ffull << 52)) | (1022ull << 52);
    return b.f;
}

static f64 gal_ldexp_(f64 x, i32 e)
{
    while (e > 1000) { x *= 1.0715086071862673e301; e -= 1000; }   // 2^1000
    while (e < -1000) { x *= 9.332636185032189e-302; e += 1000; }  // 2^-1000
    gal_f64bits b;
    b.u = (u64)(e + 1023) << 52;
    return x * b.f;
}

static f64 gal_floor_(f64 x)
{
    if (gal_isnan_(x) || gal_fabs_(x) >= 4503599627370496.0) return x;
    f64 t = (f64)(i64)x;
    return t > x ? t - 1 : t;
}
static f64 gal_ceil_(f64 x) { return -gal_floor_(-x); }
static f64 gal_trunc_(f64 x) { return x < 0 ? gal_ceil_(x) : gal_floor_(x); }

static f64 gal_sqrt_(f64 x)
{
    if (x <= 0 || gal_isnan_(x) || gal_isinf_(x)) return x == 0 ? x : x > 0 ? x : gal_nan_();
    i32 e;
    f64 m = gal_frexp_(x, &e);
    if (e & 1) { m *= 2; e--; }
    f64 r = gal_ldexp_(0.5 + 0.5 * m, e / 2);   // rough start
    for (i32 k = 0; k < 6; k++) r = 0.5 * (r + x / r);
    return r;
}

static f64 const gal_ln2_ = 0.69314718055994530942;
static f64 const gal_pi_ = 3.14159265358979323846;

static f64 gal_exp_(f64 x)
{
    if (gal_isnan_(x)) return x;
    if (x > 709.7) return gal_inf_();
    if (x < -745.2) return 0;
    f64 kf = gal_floor_(x / gal_ln2_ + 0.5);
    i32 k = (i32)kf;
    f64 r = x - kf * 0.6931471803691238 - kf * 1.9082149292705877e-10;
    // Taylor series of exp(r), |r| <= 0.35: 18 terms is past double precision
    f64 s = 1, term = 1;
    for (i32 n = 1; n < 18; n++) { term *= r / n; s += term; }
    return gal_ldexp_(s, k);
}

static f64 gal_log_(f64 x)
{
    if (gal_isnan_(x) || x < 0) return gal_nan_();
    if (x == 0) return -gal_inf_();
    if (gal_isinf_(x)) return x;
    i32 e;
    f64 m = gal_frexp_(x, &e);
    if (m < 0.70710678118654752) { m *= 2; e--; }
    // log(m) = 2 atanh((m-1)/(m+1))
    f64 z = (m - 1) / (m + 1), z2 = z * z, s = 0, p = z;
    for (i32 n = 1; n < 60; n += 2) { s += p / n; p *= z2; }
    return 2 * s + e * gal_ln2_;
}

static f64 gal_pow_(f64 x, f64 y)
{
    if (y == 0) return 1;
    if (gal_isnan_(x) || gal_isnan_(y)) return gal_nan_();
    if (x == 0) return y > 0 ? 0 : gal_inf_();
    b32 yint = gal_floor_(y) == y;
    if (x < 0) {
        if (!yint) return gal_nan_();
        f64 r = gal_exp_(y * gal_log_(-x));
        f64 half = y / 2;
        return gal_floor_(half) == half ? r : -r;
    }
    if (yint && gal_fabs_(y) <= 64) {   // exact for small integer powers
        f64 r = 1, b = x;
        u32 k = (u32)gal_fabs_(y);
        while (k) { if (k & 1) r *= b; b *= b; k >>= 1; }
        return y < 0 ? 1 / r : r;
    }
    return gal_exp_(y * gal_log_(x));
}

// sin and cos on [-pi/4, pi/4] by Taylor series, after reduction.
static f64 gal_sinpoly_(f64 x)
{
    f64 x2 = x * x, s = x, t = x;
    for (i32 n = 1; n < 12; n++) { t *= -x2 / ((2*n) * (2*n + 1)); s += t; }
    return s;
}
static f64 gal_cospoly_(f64 x)
{
    f64 x2 = x * x, s = 1, t = 1;
    for (i32 n = 1; n < 12; n++) { t *= -x2 / ((2*n - 1) * (2*n)); s += t; }
    return s;
}
// quadrant q and remainder r with x = q pi/2 + r
static f64 gal_reduce_(f64 x, i64 *q)
{
    f64 k = gal_floor_(x / (gal_pi_ / 2) + 0.5);
    *q = (i64)k;
    return (x - k * 1.5707963267341256) - k * 6.077100506506192e-11;
}
static f64 gal_sin_(f64 x)
{
    if (gal_isnan_(x) || gal_isinf_(x)) return gal_nan_();
    i64 q;
    f64 r = gal_reduce_(x, &q);
    switch (q & 3) {
    case 0: return gal_sinpoly_(r);
    case 1: return gal_cospoly_(r);
    case 2: return -gal_sinpoly_(r);
    default: return -gal_cospoly_(r);
    }
}
static f64 gal_cos_(f64 x)
{
    if (gal_isnan_(x) || gal_isinf_(x)) return gal_nan_();
    i64 q;
    f64 r = gal_reduce_(x, &q);
    switch (q & 3) {
    case 0: return gal_cospoly_(r);
    case 1: return -gal_sinpoly_(r);
    case 2: return -gal_cospoly_(r);
    default: return gal_sinpoly_(r);
    }
}

static f64 gal_atan_(f64 x)
{
    if (gal_isnan_(x)) return x;
    b32 neg = x < 0;
    if (neg) x = -x;
    b32 inv = x > 1;
    if (inv) x = 1 / x;
    // reduce further: atan(x) = atan(c) + atan((x-c)/(1+xc)), c = 0.5
    f64 base = 0;
    if (x > 0.4142135623730950) {
        base = 0.46364760900080611621;   // atan(0.5)
        x = (x - 0.5) / (1 + 0.5 * x);
    }
    f64 x2 = x * x, s = 0, p = x;
    for (i32 n = 1; n < 80; n += 2) {
        f64 term = p / n;
        s += (n / 2) & 1 ? -term : term;
        p *= x2;
        if (gal_fabs_(p) < 1e-18) break;
    }
    f64 r = base + s;
    if (inv) r = gal_pi_ / 2 - r;
    return neg ? -r : r;
}

static f64 gal_atan2_(f64 y, f64 x)
{
    if (gal_isnan_(x) || gal_isnan_(y)) return gal_nan_();
    if (x == 0) {
        if (y == 0) return 0;
        return y > 0 ? gal_pi_ / 2 : -gal_pi_ / 2;
    }
    f64 a = gal_atan_(y / x);
    if (x < 0) a += y < 0 ? -gal_pi_ : gal_pi_;
    return a;
}

static f64 gal_asin_(f64 x)
{
    if (x < -1 || x > 1) return gal_nan_();
    if (x == 1) return gal_pi_ / 2;
    if (x == -1) return -gal_pi_ / 2;
    return gal_atan_(x / gal_sqrt_(1 - x * x));
}
static f64 gal_acos_(f64 x)
{
    if (x < -1 || x > 1) return gal_nan_();
    return gal_pi_ / 2 - gal_asin_(x);
}

static f64 gal_fmod_(f64 a, f64 b)
{
    if (b == 0 || gal_isnan_(a) || gal_isnan_(b) || gal_isinf_(a)) return gal_nan_();
    if (gal_isinf_(b)) return a;
    return a - gal_trunc_(a / b) * b;
}

static f32 gal_clampf_(f32 v, f32 lo, f32 hi) { return v < lo ? lo : v > hi ? hi : v; }

// ----------------------------------------------------------------------
// Units
// ----------------------------------------------------------------------

// Base types of CSS values (CSS Values 4, "types").
enum { GAL_TY_LENGTH, GAL_TY_ANGLE, GAL_TY_TIME, GAL_TY_FREQ, GAL_TY_RES,
       GAL_TY_FLEX, GAL_TY_PERCENT, GAL_TY_N };

// Units: name, base type, factor to the canonical unit (px, deg, s, Hz,
// dppx), and for relative lengths a nonzero code saying what they
// depend on (resolved at computed-value time).
enum {
    GAL_REL_NONE, GAL_REL_EM, GAL_REL_REM, GAL_REL_EX, GAL_REL_REX,
    GAL_REL_CH, GAL_REL_RCH, GAL_REL_CAP, GAL_REL_RCAP, GAL_REL_IC,
    GAL_REL_RIC, GAL_REL_LH, GAL_REL_RLH, GAL_REL_VW, GAL_REL_VH,
    GAL_REL_VMIN, GAL_REL_VMAX, GAL_REL_VI, GAL_REL_VB,
    GAL_REL_CQW, GAL_REL_CQH, GAL_REL_CQI, GAL_REL_CQB, GAL_REL_CQMIN, GAL_REL_CQMAX,
    GAL_REL_COUNT_
};
#define GAL_UNITS(X) \
    X(NONE, "",     GAL_TY_N,      1, NONE) \
    X(PX,   "px",   GAL_TY_LENGTH, 1, NONE) \
    X(CM,   "cm",   GAL_TY_LENGTH, 37.79527559055118, NONE) \
    X(MM,   "mm",   GAL_TY_LENGTH, 3.779527559055118, NONE) \
    X(Q,    "q",    GAL_TY_LENGTH, 0.9448818897637795, NONE) \
    X(IN,   "in",   GAL_TY_LENGTH, 96, NONE) \
    X(PT,   "pt",   GAL_TY_LENGTH, 1.3333333333333333, NONE) \
    X(PC,   "pc",   GAL_TY_LENGTH, 16, NONE) \
    X(EM,   "em",   GAL_TY_LENGTH, 1, EM) \
    X(REM,  "rem",  GAL_TY_LENGTH, 1, REM) \
    X(EX,   "ex",   GAL_TY_LENGTH, 1, EX) \
    X(REX,  "rex",  GAL_TY_LENGTH, 1, REX) \
    X(CH,   "ch",   GAL_TY_LENGTH, 1, CH) \
    X(RCH,  "rch",  GAL_TY_LENGTH, 1, RCH) \
    X(CAP,  "cap",  GAL_TY_LENGTH, 1, CAP) \
    X(RCAP, "rcap", GAL_TY_LENGTH, 1, RCAP) \
    X(IC,   "ic",   GAL_TY_LENGTH, 1, IC) \
    X(RIC,  "ric",  GAL_TY_LENGTH, 1, RIC) \
    X(LH,   "lh",   GAL_TY_LENGTH, 1, LH) \
    X(RLH,  "rlh",  GAL_TY_LENGTH, 1, RLH) \
    X(VW,   "vw",   GAL_TY_LENGTH, 1, VW) \
    X(VH,   "vh",   GAL_TY_LENGTH, 1, VH) \
    X(VMIN, "vmin", GAL_TY_LENGTH, 1, VMIN) \
    X(VMAX, "vmax", GAL_TY_LENGTH, 1, VMAX) \
    X(VI,   "vi",   GAL_TY_LENGTH, 1, VI) \
    X(VB,   "vb",   GAL_TY_LENGTH, 1, VB) \
    X(SVW,  "svw",  GAL_TY_LENGTH, 1, VW) X(SVH, "svh", GAL_TY_LENGTH, 1, VH) \
    X(LVW,  "lvw",  GAL_TY_LENGTH, 1, VW) X(LVH, "lvh", GAL_TY_LENGTH, 1, VH) \
    X(DVW,  "dvw",  GAL_TY_LENGTH, 1, VW) X(DVH, "dvh", GAL_TY_LENGTH, 1, VH) \
    X(SVMIN, "svmin", GAL_TY_LENGTH, 1, VMIN) X(SVMAX, "svmax", GAL_TY_LENGTH, 1, VMAX) \
    X(LVMIN, "lvmin", GAL_TY_LENGTH, 1, VMIN) X(LVMAX, "lvmax", GAL_TY_LENGTH, 1, VMAX) \
    X(DVMIN, "dvmin", GAL_TY_LENGTH, 1, VMIN) X(DVMAX, "dvmax", GAL_TY_LENGTH, 1, VMAX) \
    X(SVI,  "svi",  GAL_TY_LENGTH, 1, VI) X(SVB, "svb", GAL_TY_LENGTH, 1, VB) \
    X(LVI,  "lvi",  GAL_TY_LENGTH, 1, VI) X(LVB, "lvb", GAL_TY_LENGTH, 1, VB) \
    X(DVI,  "dvi",  GAL_TY_LENGTH, 1, VI) X(DVB, "dvb", GAL_TY_LENGTH, 1, VB) \
    X(CQW,  "cqw",  GAL_TY_LENGTH, 1, CQW) X(CQH, "cqh", GAL_TY_LENGTH, 1, CQH) \
    X(CQI,  "cqi",  GAL_TY_LENGTH, 1, CQI) X(CQB, "cqb", GAL_TY_LENGTH, 1, CQB) \
    X(CQMIN, "cqmin", GAL_TY_LENGTH, 1, CQMIN) X(CQMAX, "cqmax", GAL_TY_LENGTH, 1, CQMAX) \
    X(DEG,  "deg",  GAL_TY_ANGLE,  1, NONE) \
    X(GRAD, "grad", GAL_TY_ANGLE,  0.9, NONE) \
    X(RAD,  "rad",  GAL_TY_ANGLE,  57.29577951308232, NONE) \
    X(TURN, "turn", GAL_TY_ANGLE,  360, NONE) \
    X(S,    "s",    GAL_TY_TIME,   1, NONE) \
    X(MS,   "ms",   GAL_TY_TIME,   0.001, NONE) \
    X(HZ,   "hz",   GAL_TY_FREQ,   1, NONE) \
    X(KHZ,  "khz",  GAL_TY_FREQ,   1000, NONE) \
    X(DPPX, "dppx", GAL_TY_RES,    1, NONE) \
    X(X,    "x",    GAL_TY_RES,    1, NONE) \
    X(DPI,  "dpi",  GAL_TY_RES,    0.010416666666666666, NONE) \
    X(DPCM, "dpcm", GAL_TY_RES,    0.026458333333333334, NONE) \
    X(FR,   "fr",   GAL_TY_FLEX,   1, NONE) \
    X(PCT,  "%",    GAL_TY_PERCENT, 1, NONE)

enum {
#define X(id, s, ty, f, rel) GAL_U_##id,
    GAL_UNITS(X)
#undef X
    GAL_U_COUNT,
    GAL_U_CUSTOM = 128,   // units from gal_ext_unit: GAL_U_CUSTOM + index
};
typedef struct { gal_str name; u8 type, rel; f64 factor; } gal_unitdef;
static gal_unitdef const gal_units_[] = {
#define X(id, s, ty, f, rel) {{s, (iz)sizeof(s)-1}, ty, GAL_REL_##rel, f},
    GAL_UNITS(X)
#undef X
};

// The unit with the name (ASCII case-insensitive), or -1.
static i32 gal_unitfind_(gal_str s)
{
    for (i32 i = 1; i < GAL_U_COUNT; i++) {
        if (gal_strieq_(gal_units_[i].name, s)) return i;
    }
    return -1;
}

// ----------------------------------------------------------------------
// Math functions: calc(), min(), max(), clamp() and the rest of Values 4
// ----------------------------------------------------------------------

// An expression is stored in postfix order: leaves push a value, an
// operator pops its arity and pushes its result. Evaluation needs only a
// stack of at most GAL_MAX_CALC entries; nothing recurses.
enum {
    GAL_C_LEAF,          // v in unit
    GAL_C_ADD, GAL_C_MUL, GAL_C_NEG, GAL_C_INV,
    GAL_C_MIN, GAL_C_MAX, GAL_C_CLAMP,
    GAL_C_ROUND,         // unit holds the strategy: 0 nearest, 1 up, 2 down, 3 to-zero
    GAL_C_MOD, GAL_C_REM,
    GAL_C_SIN, GAL_C_COS, GAL_C_TAN, GAL_C_ASIN, GAL_C_ACOS, GAL_C_ATAN, GAL_C_ATAN2,
    GAL_C_POW, GAL_C_SQRT, GAL_C_HYPOT, GAL_C_LOG, GAL_C_EXP, GAL_C_ABS, GAL_C_SIGN,
    GAL_C_CHAN,          // relative color channel v (a number), replaced before evaluating
};
typedef struct { u8 op, unit; u16 arity; f64 v; } gal_cop;
struct gal_calc {
    gal_cop const *op;
    i32 n;
    u8  type;          // base type of the result (GAL_TY_), GAL_TY_N for numbers
    u8  haspct;
    u8  integer;       // round to an integer (in <integer> contexts)
};

// A type: exponents of each base type, and whether a percentage was
// resolved into it.
typedef struct { i8 e[GAL_TY_PERCENT]; u8 pct; u8 bad; } gal_ctype;

static gal_ctype gal_ctype_of_(i32 unit)
{
    gal_ctype t;
    gal_zero_(&t, (iz)sizeof(t));
    if (unit == GAL_U_NONE) return t;
    i32 ty = unit >= GAL_U_CUSTOM ? GAL_TY_LENGTH : gal_units_[unit].type;
    if (ty < GAL_TY_PERCENT) t.e[ty] = 1;
    return t;
}

static b32 gal_ctype_eq_(gal_ctype a, gal_ctype b)
{
    for (i32 i = 0; i < GAL_TY_PERCENT; i++) if (a.e[i] != b.e[i]) return 0;
    return 1;
}
static b32 gal_ctype_isnum_(gal_ctype a)
{
    for (i32 i = 0; i < GAL_TY_PERCENT; i++) if (a.e[i]) return 0;
    return 1;
}

// A value parser: tokens [i, end) of ts.
typedef struct gal_vp gal_vp;
struct gal_vp {
    gal_t *t;
    gal_ctx *cx;
    gal_ctoks const *ts;
    i32 i, end;
    i32 depth;
    // calc parsing
    gal_cop *ops; i32 nops, cops;
    i32 pctas;      // the base type % resolves to here, GAL_TY_N for numbers, -1 none
    b32 bad;
    char const *const *relch;   // relative color: the 4 channel keywords, else 0
};

static gal_ctok const *gal_vpeek_(gal_vp *p)
{
    while (p->i < p->end && p->ts->t[p->i].type == GAL_T_WS) p->i++;
    if (p->i >= p->end) return 0;
    return &p->ts->t[p->i];
}
static b32 gal_vdone_(gal_vp *p) { return !gal_vpeek_(p); }
static b32 gal_vdelim_(gal_ctok const *k, char c) { return k && k->type == GAL_T_DELIM && k->s.len == 1 && k->s.data[0] == c; }
static b32 gal_vident_(gal_ctok const *k, char const *z)
{
    if (!k || k->type != GAL_T_IDENT) return 0;
    iz n = 0;
    while (z[n]) n++;
    gal_str s = {z, n};
    return gal_strieq_(k->s, s);
}

static void gal_cemit_(gal_vp *p, i32 op, i32 unit, i32 arity, f64 v)
{
    if (p->nops >= GAL_MAX_CALC) { p->bad = 1; return; }
    gal_cop *o = PUSH(p->t, p->ops, p->nops, p->cops);
    o->op = (u8)op;
    o->unit = (u8)unit;
    o->arity = (u16)arity;
    o->v = v;
}

static b32 gal_isfuncname_math_(gal_str s);
static void gal_csum_(gal_vp *p);
static i32 gal_unitfind2_(gal_ctx *cx, gal_str s);

// Parse the comma-separated arguments of a function whose opening token
// is at p->i - 1 (its contents [p->i, close)). Returns the count, -1 bad.
static i32 gal_cargs_(gal_vp *p, i32 close)
{
    i32 n = 0, end = p->end;
    for (;;) {
        // each argument runs to the next top-level comma
        i32 j = p->i;
        while (j < close && p->ts->t[j].type != GAL_T_COMMA) j = gal_cnext_(p->ts, j, close);
        p->end = j;
        gal_csum_(p);
        if (!gal_vdone_(p)) p->bad = 1;
        p->end = end;
        n++;
        if (p->bad) return -1;
        if (j >= close) break;
        p->i = j + 1;
    }
    p->i = close + 1;
    return n;
}

// A value: number, dimension, percentage, constant, ( sum ), or function.
static void gal_cvalue_(gal_vp *p)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || p->bad) { p->bad = 1; return; }
    if (k->type == GAL_T_NUMBER) { gal_cemit_(p, GAL_C_LEAF, GAL_U_NONE, 0, k->num); p->i++; return; }
    if (k->type == GAL_T_PERCENTAGE) {
        if (p->pctas < 0) { p->bad = 1; return; }
        if (p->pctas == GAL_TY_N) gal_cemit_(p, GAL_C_LEAF, GAL_U_NONE, 0, k->num / 100);
        else gal_cemit_(p, GAL_C_LEAF, GAL_U_PCT, 0, k->num);
        p->i++;
        return;
    }
    if (k->type == GAL_T_DIMENSION) {
        i32 u = gal_unitfind2_(p->cx, k->s);
        if (u < 0 || u == GAL_U_PCT) { p->bad = 1; return; }
        gal_cemit_(p, GAL_C_LEAF, u, 0, k->num);
        p->i++;
        return;
    }
    if (k->type == GAL_T_IDENT) {
        f64 v;
        if (gal_vident_(k, "e")) v = 2.718281828459045;
        else if (gal_vident_(k, "pi")) v = gal_pi_;
        else if (gal_vident_(k, "infinity")) v = gal_inf_();
        else if (gal_vident_(k, "-infinity")) v = -gal_inf_();
        else if (gal_vident_(k, "nan")) v = gal_nan_();
        else if (p->relch) {
            i32 ch = -1;
            for (i32 q = 0; q < 4; q++) if (gal_vident_(k, p->relch[q])) ch = q;
            if (ch < 0) { p->bad = 1; return; }
            gal_cemit_(p, GAL_C_CHAN, GAL_U_NONE, 0, ch);
            p->i++;
            return;
        } else { p->bad = 1; return; }
        gal_cemit_(p, GAL_C_LEAF, GAL_U_NONE, 0, v);
        p->i++;
        return;
    }
    if (k->type == GAL_T_LPAREN || k->type == GAL_T_FUNCTION) {
        if (++p->depth > GAL_MAX_CSS_DEPTH) { p->bad = 1; return; }
        i32 close = k->match;
        if (p->ts->t[close].type == GAL_T_EOF || close > p->end) close = close > p->end ? p->end : close;
        gal_str name = k->s;
        p->i++;
        if (k->type == GAL_T_LPAREN || gal_strieq_(name, S("calc")) || gal_strieq_(name, S("-webkit-calc"))) {
            i32 end = p->end;
            p->end = close;
            gal_csum_(p);
            if (!gal_vdone_(p)) p->bad = 1;
            p->end = end;
            p->i = close + 1;
            p->depth--;
            return;
        }
        struct { char const *name; i32 op, minargs, maxargs; } const fns[] = {
            {"min", GAL_C_MIN, 1, 1000}, {"max", GAL_C_MAX, 1, 1000}, {"clamp", GAL_C_CLAMP, 3, 3},
            {"mod", GAL_C_MOD, 2, 2}, {"rem", GAL_C_REM, 2, 2},
            {"sin", GAL_C_SIN, 1, 1}, {"cos", GAL_C_COS, 1, 1}, {"tan", GAL_C_TAN, 1, 1},
            {"asin", GAL_C_ASIN, 1, 1}, {"acos", GAL_C_ACOS, 1, 1}, {"atan", GAL_C_ATAN, 1, 1},
            {"atan2", GAL_C_ATAN2, 2, 2}, {"pow", GAL_C_POW, 2, 2}, {"sqrt", GAL_C_SQRT, 1, 1},
            {"hypot", GAL_C_HYPOT, 1, 1000}, {"log", GAL_C_LOG, 1, 2}, {"exp", GAL_C_EXP, 1, 1},
            {"abs", GAL_C_ABS, 1, 1}, {"sign", GAL_C_SIGN, 1, 1}, {"round", GAL_C_ROUND, 1, 3},
        };
        i32 f = -1;
        for (i32 q = 0; q < countof(fns); q++) {
            iz nl = 0;
            while (fns[q].name[nl]) nl++;
            gal_str fs = {fns[q].name, nl};
            if (gal_strieq_(name, fs)) { f = q; break; }
        }
        if (f < 0) { p->bad = 1; return; }
        i32 strategy = 0;
        if (fns[f].op == GAL_C_ROUND) {
            gal_ctok const *s = gal_vpeek_(p);
            i32 st = -1;
            if (gal_vident_(s, "nearest")) st = 0;
            else if (gal_vident_(s, "up")) st = 1;
            else if (gal_vident_(s, "down")) st = 2;
            else if (gal_vident_(s, "to-zero")) st = 3;
            if (st >= 0) {
                strategy = st;
                p->i++;
                gal_ctok const *c = gal_vpeek_(p);
                if (!c || c->type != GAL_T_COMMA) { p->bad = 1; return; }
                p->i++;
            }
        }
        i32 n = gal_cargs_(p, close);
        if (n < fns[f].minargs || n > fns[f].maxargs || (fns[f].op == GAL_C_ROUND && n > 2)) {
            p->bad = 1;
            return;
        }
        if (fns[f].op == GAL_C_ROUND && n == 1) {
            // round(A) is round(A, 1) for numbers only; checked by the type pass
            gal_cemit_(p, GAL_C_LEAF, GAL_U_NONE, 0, 1);
            n = 2;
            strategy |= 0x80;   // B was implied
        }
        gal_cemit_(p, fns[f].op, strategy, n, 0);
        p->depth--;
        return;
    }
    p->bad = 1;
}

static void gal_cproduct_(gal_vp *p)
{
    gal_cvalue_(p);
    i32 n = 1;
    for (;;) {
        i32 save = p->i;   // the sum needs to see the whitespace before + or -
        gal_ctok const *k = gal_vpeek_(p);
        if (p->bad || !k) { p->i = save; break; }
        if (gal_vdelim_(k, '*')) { p->i++; gal_cvalue_(p); n++; continue; }
        if (gal_vdelim_(k, '/')) { p->i++; gal_cvalue_(p); gal_cemit_(p, GAL_C_INV, 0, 1, 0); n++; continue; }
        p->i = save;
        break;
    }
    if (n > 1) gal_cemit_(p, GAL_C_MUL, 0, n, 0);
}

static void gal_csum_(gal_vp *p)
{
    gal_cproduct_(p);
    i32 n = 1;
    for (;;) {
        if (p->bad) return;
        // + and - must have whitespace on both sides
        i32 i = p->i;
        if (i >= p->end || p->ts->t[i].type != GAL_T_WS) break;
        gal_ctok const *k = gal_vpeek_(p);
        if (!k) break;
        b32 plus = gal_vdelim_(k, '+'), minus = gal_vdelim_(k, '-');
        if (!plus && !minus) { p->i = i; break; }
        if (p->i + 1 >= p->end || p->ts->t[p->i + 1].type != GAL_T_WS) { p->bad = 1; return; }
        p->i++;
        gal_cproduct_(p);
        if (minus) gal_cemit_(p, GAL_C_NEG, 0, 1, 0);
        n++;
    }
    if (n > 1) gal_cemit_(p, GAL_C_ADD, 0, n, 0);
}

static b32 gal_isfuncname_math_(gal_str s)
{
    static char const *const names[] = {"calc", "-webkit-calc", "min", "max", "clamp", "mod", "rem", "sin", "cos",
        "tan", "asin", "acos", "atan", "atan2", "pow", "sqrt", "hypot", "log", "exp", "abs", "sign", "round"};
    for (i32 i = 0; i < countof(names); i++) {
        iz n = 0;
        while (names[i][n]) n++;
        gal_str z = {names[i], n};
        if (gal_strieq_(s, z)) return 1;
    }
    return 0;
}

// Check the types of an expression; the result's type, bad when invalid.
static gal_ctype gal_ctypecheck_(gal_cop const *op, i32 n)
{
    gal_ctype st[GAL_MAX_CALC], bad;
    gal_zero_(&bad, (iz)sizeof(bad));
    bad.bad = 1;
    i32 sp = 0;
    for (i32 k = 0; k < n; k++) {
        gal_cop const *o = &op[k];
        if (o->op == GAL_C_LEAF || o->op == GAL_C_CHAN) {
            st[sp] = gal_ctype_of_(o->unit == GAL_U_PCT ? GAL_U_NONE : o->unit);
            if (o->unit == GAL_U_PCT) st[sp].pct = 1;
            sp++;
            continue;
        }
        i32 a = o->arity;
        if (a > sp) return bad;
        gal_ctype *args = &st[sp - a], r = args[0];
        switch (o->op) {
        case GAL_C_ADD: case GAL_C_MIN: case GAL_C_MAX: case GAL_C_CLAMP: case GAL_C_HYPOT:
        case GAL_C_MOD: case GAL_C_REM: case GAL_C_ROUND: case GAL_C_ATAN2:
            for (i32 q = 1; q < a; q++) {
                if (o->op == GAL_C_ROUND && (o->unit & 0x80)) {
                    if (!gal_ctype_isnum_(args[0]) || args[0].pct) return bad;
                    continue;
                }
                if (args[q].pct && !r.pct && gal_ctype_isnum_(r)) r.pct = 1;
                // a percentage leaf has the number type until resolved: it
                // takes the type of the length (or angle...) it is added to
                if (args[q].pct && gal_ctype_isnum_(args[q])) { r.pct = 1; continue; }
                if (r.pct && gal_ctype_isnum_(r) && !gal_ctype_isnum_(args[q])) {
                    gal_ctype keep = args[q];
                    keep.pct = 1;
                    r = keep;
                    continue;
                }
                if (!gal_ctype_eq_(r, args[q])) return bad;
                r.pct |= args[q].pct;
            }
            if (o->op == GAL_C_ATAN2) { gal_zero_(&r, (iz)sizeof(r)); r.e[GAL_TY_ANGLE] = 1; }
            break;
        case GAL_C_MUL:
            for (i32 q = 1; q < a; q++) {
                if (r.pct && args[q].pct) return bad;
                for (i32 b = 0; b < GAL_TY_PERCENT; b++) r.e[b] = (i8)(r.e[b] + args[q].e[b]);
                r.pct |= args[q].pct;
            }
            break;
        case GAL_C_INV:
            if (r.pct) return bad;   // dividing by a percentage needs its type
            for (i32 b = 0; b < GAL_TY_PERCENT; b++) r.e[b] = (i8)-r.e[b];
            break;
        case GAL_C_NEG: case GAL_C_ABS:
            break;
        case GAL_C_SIGN:
            gal_zero_(&r, (iz)sizeof(r));
            break;
        case GAL_C_SIN: case GAL_C_COS: case GAL_C_TAN: {
            gal_ctype ang;
            gal_zero_(&ang, (iz)sizeof(ang));
            ang.e[GAL_TY_ANGLE] = 1;
            if (r.pct || !(gal_ctype_isnum_(r) || gal_ctype_eq_(r, ang))) return bad;
            gal_zero_(&r, (iz)sizeof(r));
            break;
        }
        case GAL_C_ASIN: case GAL_C_ACOS: case GAL_C_ATAN:
            if (r.pct || !gal_ctype_isnum_(r)) return bad;
            r.e[GAL_TY_ANGLE] = 1;
            break;
        case GAL_C_POW: case GAL_C_LOG:
            for (i32 q = 0; q < a; q++) if (args[q].pct || !gal_ctype_isnum_(args[q])) return bad;
            break;
        case GAL_C_SQRT: case GAL_C_EXP:
            if (r.pct || !gal_ctype_isnum_(r)) return bad;
            break;
        default:
            return bad;
        }
        sp -= a;
        st[sp++] = r;
    }
    if (sp != 1) return bad;
    return st[0];
}

// The single base type of a type (GAL_TY_N for a number), or -1 if it
// is a product type no property accepts (px*px).
static i32 gal_ctype_base_(gal_ctype t)
{
    i32 base = GAL_TY_N;
    for (i32 b = 0; b < GAL_TY_PERCENT; b++) {
        if (!t.e[b]) continue;
        if (t.e[b] != 1 || base != GAL_TY_N) return -1;
        base = b;
    }
    return base;
}

static void gal_calc_fixtrig_(gal_calc *c);

// Parse a math function at the current token. want is the base type the
// context accepts (GAL_TY_N for numbers); pctas as in gal_vp. Null when
// invalid; the parser is then past nothing.
static gal_calc *gal_calcparse_(gal_vp *p, i32 want, i32 pctas)
{
    i32 save = p->i;
    gal_vp q = *p;
    q.ops = 0; q.nops = 0; q.cops = 0;
    q.pctas = pctas;
    q.bad = 0;
    q.depth = 0;
    gal_cvalue_(&q);
    if (q.bad) { p->i = save; return 0; }
    gal_ctype ty = gal_ctypecheck_(q.ops, q.nops);
    if (ty.bad) { p->i = save; return 0; }
    i32 base = gal_ctype_base_(ty);
    if (ty.pct && base == GAL_TY_N) base = pctas;   // calc(50%)
    if (base != want) { p->i = save; return 0; }
    gal_calc *c = NEW(p->t, 1, gal_calc);
    c->op = q.ops;
    c->n = q.nops;
    c->type = (u8)base;
    c->haspct = ty.pct;
    gal_calc_fixtrig_(c);
    p->i = q.i;
    return c;
}

// Values given to relative units: the font and viewport sizes in px.
typedef struct {
    f64 rel[GAL_REL_COUNT_];   // px per unit, by GAL_REL_
} gal_ureso;

// The canonical value (px, deg, s, Hz, dppx) of v in unit u.
static f64 gal_tocanon_(f64 v, i32 u, gal_ureso const *r)
{
    if (u == GAL_U_NONE || u == GAL_U_PCT || u >= GAL_U_COUNT) return v;
    gal_unitdef const *d = &gal_units_[u];
    if (d->rel) return r ? v * r->rel[d->rel] : v;
    return v * d->factor;
}

// Evaluate an expression. pct leaves resolve against basis (NaN: a
// percentage makes the result NaN). Lengths become px, angles deg.
static f64 gal_calceval_(gal_calc const *c, gal_ureso const *r, f64 basis)
{
    f64 st[GAL_MAX_CALC];
    i32 sp = 0;
    for (i32 k = 0; k < c->n; k++) {
        gal_cop const *o = &c->op[k];
        if (o->op == GAL_C_LEAF) {
            st[sp++] = o->unit == GAL_U_PCT ? o->v * basis / 100 : gal_tocanon_(o->v, o->unit, r);
            continue;
        }
        i32 a = o->arity;
        f64 *x = &st[sp - a], v = x[0];
        switch (o->op) {
        case GAL_C_ADD: for (i32 q = 1; q < a; q++) v += x[q]; break;
        case GAL_C_MUL: for (i32 q = 1; q < a; q++) v *= x[q]; break;
        case GAL_C_NEG: v = -v; break;
        case GAL_C_INV: v = 1 / v; break;
        case GAL_C_MIN: for (i32 q = 1; q < a; q++) if (x[q] < v || gal_isnan_(x[q])) v = x[q]; break;
        case GAL_C_MAX: for (i32 q = 1; q < a; q++) if (x[q] > v || gal_isnan_(x[q])) v = x[q]; break;
        case GAL_C_CLAMP: {
            f64 lo = x[0], mid = x[1], hi = x[2];
            v = mid < hi ? mid : hi;
            if (lo > v) v = lo;
            break;
        }
        case GAL_C_ROUND: {
            f64 b = x[1];
            if (b == 0) { v = gal_nan_(); break; }
            b = gal_fabs_(b);
            f64 lo = gal_floor_(v / b) * b, hi = lo + b;
            switch (o->unit & 3) {
            case 0: v = (v - lo < hi - v) ? lo : hi; break;
            case 1: v = v == lo ? lo : hi; break;
            case 2: v = lo; break;
            case 3: v = gal_trunc_(v / b) * b; break;
            }
            break;
        }
        case GAL_C_MOD: {
            f64 b = x[1];
            v = gal_fmod_(v, b);
            if (v != 0 && ((v < 0) != (b < 0))) v += b;
            break;
        }
        case GAL_C_REM: v = gal_fmod_(v, x[1]); break;
        // unit 1: the argument is a number, in radians; else an angle in deg
        case GAL_C_SIN: v = gal_sin_(o->unit ? v : v * gal_pi_ / 180); break;
        case GAL_C_COS: v = gal_cos_(o->unit ? v : v * gal_pi_ / 180); break;
        case GAL_C_TAN: { f64 rad = o->unit ? v : v * gal_pi_ / 180; v = gal_sin_(rad) / gal_cos_(rad); break; }
        case GAL_C_ASIN: v = gal_asin_(v) * 180 / gal_pi_; break;
        case GAL_C_ACOS: v = gal_acos_(v) * 180 / gal_pi_; break;
        case GAL_C_ATAN: v = gal_atan_(v) * 180 / gal_pi_; break;
        case GAL_C_ATAN2: v = gal_atan2_(x[0], x[1]) * 180 / gal_pi_; break;
        case GAL_C_POW: v = gal_pow_(x[0], x[1]); break;
        case GAL_C_SQRT: v = gal_sqrt_(v); break;
        case GAL_C_HYPOT: { f64 s = 0; for (i32 q = 0; q < a; q++) s += x[q] * x[q]; v = gal_sqrt_(s); break; }
        case GAL_C_LOG: v = gal_log_(x[0]); if (a == 2) v /= gal_log_(x[1]); break;
        case GAL_C_EXP: v = gal_exp_(v); break;
        case GAL_C_ABS: v = gal_fabs_(v); break;
        case GAL_C_SIGN: v = v > 0 ? 1 : v < 0 ? -1 : v; break;
        }
        sp -= a;
        st[sp++] = v;
    }
    return sp ? st[0] : 0;
}

// Trigonometric functions take radians when given numbers, degrees (the
// canonical angle) when given angles: mark which on the operator.
static void gal_calc_fixtrig_(gal_calc *c)
{
    // Walk back from each trig operator to the start of its argument
    // subexpression, using arities (postfix spans).
    gal_cop *op = (gal_cop *)c->op;
    for (i32 k = 0; k < c->n; k++) {
        if (op[k].op != GAL_C_SIN && op[k].op != GAL_C_COS && op[k].op != GAL_C_TAN) continue;
        // find the span of the argument: need counts
        i32 need = 1, j = k - 1;
        while (j >= 0 && need) {
            need += op[j].op == GAL_C_LEAF ? -1 : op[j].arity - 1;
            if (need) j--;
        }
        // the argument is [j, k): if it is a number (no angle units), scale
        b32 angle = 0;
        for (i32 q = j; q < k; q++) {
            if (op[q].op == GAL_C_LEAF && op[q].unit != GAL_U_NONE && op[q].unit < GAL_U_COUNT &&
                gal_units_[op[q].unit].type == GAL_TY_ANGLE) angle = 1;
        }
        if (!angle) op[k].unit = 1;
    }
}

// Linear reduction for computed values: an expression in lengths and
// percentages that is a sum of scaled terms becomes px + pct. Returns 0
// when the expression is not linear in its percentages.
static b32 gal_calclinear_(gal_calc const *c, gal_ureso const *r, f64 *px, f64 *pct)
{
    if (!c->haspct) { *px = gal_calceval_(c, r, 0); *pct = 0; return 1; }
    // Evaluate at two bases and check linearity at a third.
    f64 a = gal_calceval_(c, r, 0), b = gal_calceval_(c, r, 100), m = gal_calceval_(c, r, 37);
    f64 lin = a + (b - a) * 0.37;
    if (gal_isnan_(a) || gal_isnan_(b) || gal_fabs_(m - lin) > 1e-6 * (1 + gal_fabs_(m))) return 0;
    // also at a negative and a large basis (min/max kinks)
    f64 n = gal_calceval_(c, r, -1000), g = gal_calceval_(c, r, 100000);
    if (gal_fabs_(n - (a - (b - a) * 10)) > 1e-6 * (1 + gal_fabs_(n))) return 0;
    if (gal_fabs_(g - (a + (b - a) * 1000)) > 1e-6 * (1 + gal_fabs_(g))) return 0;
    *px = a;
    *pct = b - a;
    return 1;
}

// A copy of an expression with every length leaf in px (for layout).
static gal_calc *gal_calcabs_(gal_t *t, gal_calc const *c, gal_ureso const *r)
{
    gal_calc *n = NEW(t, 1, gal_calc);
    *n = *c;
    gal_cop *op = NEWRAW(t, c->n, gal_cop);
    for (i32 k = 0; k < c->n; k++) {
        op[k] = c->op[k];
        if (op[k].op == GAL_C_LEAF && op[k].unit != GAL_U_PCT && op[k].unit != GAL_U_NONE && op[k].unit < GAL_U_COUNT &&
            gal_units_[op[k].unit].type == GAL_TY_LENGTH) {
            op[k].v = gal_tocanon_(op[k].v, op[k].unit, r);
            op[k].unit = GAL_U_PX;
        }
    }
    n->op = op;
    return n;
}

float gal_len_resolve(gal_len const *l, float basis, float fallback)
{
    if (!l) return fallback;
    switch (l->kind) {
    case GAL_L_LEN: return l->px + (l->haspct ? l->pct * basis / 100 : 0);
    case GAL_L_FIT_CONTENT: if (l->hasarg) return l->px + l->pct * basis / 100; return fallback;
    case GAL_L_CALC: return l->calc ? (f32)gal_calceval_(l->calc, 0, basis) : fallback;
    }
    return fallback;
}

// ----------------------------------------------------------------------
// Colors (CSS Color 4 and 5)
// ----------------------------------------------------------------------

static struct { char const *name; u32 rgb; } const gal_named_[] = {
    {"aliceblue", 0xf0f8ff}, {"antiquewhite", 0xfaebd7}, {"aqua", 0x00ffff},
    {"aquamarine", 0x7fffd4}, {"azure", 0xf0ffff}, {"beige", 0xf5f5dc}, {"bisque", 0xffe4c4},
    {"black", 0x000000}, {"blanchedalmond", 0xffebcd}, {"blue", 0x0000ff},
    {"blueviolet", 0x8a2be2}, {"brown", 0xa52a2a}, {"burlywood", 0xdeb887},
    {"cadetblue", 0x5f9ea0}, {"chartreuse", 0x7fff00}, {"chocolate", 0xd2691e},
    {"coral", 0xff7f50}, {"cornflowerblue", 0x6495ed}, {"cornsilk", 0xfff8dc},
    {"crimson", 0xdc143c}, {"cyan", 0x00ffff}, {"darkblue", 0x00008b}, {"darkcyan", 0x008b8b},
    {"darkgoldenrod", 0xb8860b}, {"darkgray", 0xa9a9a9}, {"darkgreen", 0x006400},
    {"darkgrey", 0xa9a9a9}, {"darkkhaki", 0xbdb76b}, {"darkmagenta", 0x8b008b},
    {"darkolivegreen", 0x556b2f}, {"darkorange", 0xff8c00}, {"darkorchid", 0x9932cc},
    {"darkred", 0x8b0000}, {"darksalmon", 0xe9967a}, {"darkseagreen", 0x8fbc8f},
    {"darkslateblue", 0x483d8b}, {"darkslategray", 0x2f4f4f}, {"darkslategrey", 0x2f4f4f},
    {"darkturquoise", 0x00ced1}, {"darkviolet", 0x9400d3}, {"deeppink", 0xff1493},
    {"deepskyblue", 0x00bfff}, {"dimgray", 0x696969}, {"dimgrey", 0x696969},
    {"dodgerblue", 0x1e90ff}, {"firebrick", 0xb22222}, {"floralwhite", 0xfffaf0},
    {"forestgreen", 0x228b22}, {"fuchsia", 0xff00ff}, {"gainsboro", 0xdcdcdc},
    {"ghostwhite", 0xf8f8ff}, {"gold", 0xffd700}, {"goldenrod", 0xdaa520}, {"gray", 0x808080},
    {"green", 0x008000}, {"greenyellow", 0xadff2f}, {"grey", 0x808080}, {"honeydew", 0xf0fff0},
    {"hotpink", 0xff69b4}, {"indianred", 0xcd5c5c}, {"indigo", 0x4b0082}, {"ivory", 0xfffff0},
    {"khaki", 0xf0e68c}, {"lavender", 0xe6e6fa}, {"lavenderblush", 0xfff0f5},
    {"lawngreen", 0x7cfc00}, {"lemonchiffon", 0xfffacd}, {"lightblue", 0xadd8e6},
    {"lightcoral", 0xf08080}, {"lightcyan", 0xe0ffff}, {"lightgoldenrodyellow", 0xfafad2},
    {"lightgray", 0xd3d3d3}, {"lightgreen", 0x90ee90}, {"lightgrey", 0xd3d3d3},
    {"lightpink", 0xffb6c1}, {"lightsalmon", 0xffa07a}, {"lightseagreen", 0x20b2aa},
    {"lightskyblue", 0x87cefa}, {"lightslategray", 0x778899}, {"lightslategrey", 0x778899},
    {"lightsteelblue", 0xb0c4de}, {"lightyellow", 0xffffe0}, {"lime", 0x00ff00},
    {"limegreen", 0x32cd32}, {"linen", 0xfaf0e6}, {"magenta", 0xff00ff}, {"maroon", 0x800000},
    {"mediumaquamarine", 0x66cdaa}, {"mediumblue", 0x0000cd}, {"mediumorchid", 0xba55d3},
    {"mediumpurple", 0x9370db}, {"mediumseagreen", 0x3cb371}, {"mediumslateblue", 0x7b68ee},
    {"mediumspringgreen", 0x00fa9a}, {"mediumturquoise", 0x48d1cc},
    {"mediumvioletred", 0xc71585}, {"midnightblue", 0x191970}, {"mintcream", 0xf5fffa},
    {"mistyrose", 0xffe4e1}, {"moccasin", 0xffe4b5}, {"navajowhite", 0xffdead},
    {"navy", 0x000080}, {"oldlace", 0xfdf5e6}, {"olive", 0x808000}, {"olivedrab", 0x6b8e23},
    {"orange", 0xffa500}, {"orangered", 0xff4500}, {"orchid", 0xda70d6},
    {"palegoldenrod", 0xeee8aa}, {"palegreen", 0x98fb98}, {"paleturquoise", 0xafeeee},
    {"palevioletred", 0xdb7093}, {"papayawhip", 0xffefd5}, {"peachpuff", 0xffdab9},
    {"peru", 0xcd853f}, {"pink", 0xffc0cb}, {"plum", 0xdda0dd}, {"powderblue", 0xb0e0e6},
    {"purple", 0x800080}, {"rebeccapurple", 0x663399}, {"red", 0xff0000},
    {"rosybrown", 0xbc8f8f}, {"royalblue", 0x4169e1}, {"saddlebrown", 0x8b4513},
    {"salmon", 0xfa8072}, {"sandybrown", 0xf4a460}, {"seagreen", 0x2e8b57},
    {"seashell", 0xfff5ee}, {"sienna", 0xa0522d}, {"silver", 0xc0c0c0}, {"skyblue", 0x87ceeb},
    {"slateblue", 0x6a5acd}, {"slategray", 0x708090}, {"slategrey", 0x708090},
    {"snow", 0xfffafa}, {"springgreen", 0x00ff7f}, {"steelblue", 0x4682b4}, {"tan", 0xd2b48c},
    {"teal", 0x008080}, {"thistle", 0xd8bfd8}, {"tomato", 0xff6347}, {"turquoise", 0x40e0d0},
    {"violet", 0xee82ee}, {"wheat", 0xf5deb3}, {"white", 0xffffff}, {"whitesmoke", 0xf5f5f5},
    {"yellow", 0xffff00}, {"yellowgreen", 0x9acd32},
};

// Color spaces of specified colors.
enum {
    GAL_CS_SRGB, GAL_CS_SRGB_LINEAR, GAL_CS_DISPLAY_P3, GAL_CS_A98, GAL_CS_PROPHOTO,
    GAL_CS_REC2020, GAL_CS_XYZ_D50, GAL_CS_XYZ_D65, GAL_CS_LAB, GAL_CS_LCH,
    GAL_CS_OKLAB, GAL_CS_OKLCH, GAL_CS_CMYK, GAL_CS_CUSTOM,
};
static char const *const gal_csnames_[] = {
    "srgb", "srgb-linear", "display-p3", "a98-rgb", "prophoto-rgb", "rec2020",
    "xyz-d50", "xyz-d65", "lab", "lch", "oklab", "oklch", "device-cmyk", "",
};

// A specified color: components in its own space (sRGB in 0..1), as
// written, for computing and for serialization.
enum { GAL_SC_COLOR, GAL_SC_CURRENT, GAL_SC_LIGHTDARK, GAL_SC_SYSTEM, GAL_SC_MIX, GAL_SC_REL };
// color-mix() spaces besides GAL_CS_: hsl and hwb (sRGB, polar)
enum { GAL_MIX_HSL = 100, GAL_MIX_HWB };
// color-mix() hue interpolation
enum { GAL_HUE_SHORTER, GAL_HUE_LONGER, GAL_HUE_INCREASING, GAL_HUE_DECREASING };
typedef struct gal_scolor gal_scolor;
struct gal_scolor {
    u8  kind;     // GAL_SC_
    u8  space;    // GAL_CS_
    u8  legacy;   // serializes as rgb()/rgba() (named, hex, rgb(), hsl(), hwb())
    u8  none;     // bit k: component k is none (bit 3: alpha)
    f32 c[4];     // components (c[3]: cmyk's black), sRGB in 0..1
    f32 alpha;
    gal_str custom;              // color(--name ...)
    gal_scolor const *pair;      // light-dark(), color-mix(): two colors
    gal_calc const *const *rel;  // relative color (pair[0] the origin):
                                 // the 4 components (null: none), in the
                                 // function's ranges (rgb() legacy: 0..255)
    u8  hue;                     // color-mix(): GAL_HUE_ (space: the
                                 // interpolation space; c[0], c[1]: the
                                 // percentages, -1 when not given)
};

static void gal_mat3_(f64 const m[9], f64 const in[3], f64 out[3])
{
    f64 a = in[0], b = in[1], c = in[2];
    out[0] = m[0]*a + m[1]*b + m[2]*c;
    out[1] = m[3]*a + m[4]*b + m[5]*c;
    out[2] = m[6]*a + m[7]*b + m[8]*c;
}

static f64 const gal_xyz65_to_srgb_[9] = {
    3.2409699419045226, -1.537383177570094, -0.4986107602930034,
    -0.9692436362808796, 1.8759675015077202, 0.04155505740717559,
    0.05563007969699366, -0.20397695888897652, 1.0569715142428786,
};
static f64 const gal_d50_to_d65_[9] = {
    0.9554734527042182, -0.023098536874261423, 0.0632593086610217,
    -0.028369706963208136, 1.0099954580058226, 0.021041398966943008,
    0.012314001688319899, -0.020507696433477912, 1.3303659366080753,
};
static f64 const gal_p3_to_xyz_[9] = {
    0.4865709486482162, 0.26566769316909306, 0.1982172852343625,
    0.2289745640697488, 0.6917385218365064, 0.079286914093745,
    0.0, 0.04511338185890264, 1.043944368900976,
};
static f64 const gal_a98_to_xyz_[9] = {
    0.5766690429101305, 0.1855582379065463, 0.1882286462349947,
    0.29734497525053605, 0.6273635662554661, 0.07529145849399788,
    0.02703136138641234, 0.07068885253582723, 0.9913375368376388,
};
static f64 const gal_rec2020_to_xyz_[9] = {
    0.6369580483012914, 0.14461690358620832, 0.1688809751641721,
    0.2627002120112671, 0.6779980715188708, 0.05930171646986196,
    0.0, 0.028072693049087428, 1.060985057710791,
};
static f64 const gal_prophoto_to_xyz50_[9] = {
    0.7977604896723027, 0.13518583717574031, 0.0313493495815248,
    0.2880711282292934, 0.7118432178101014, 0.00008565396060525902,
    0.0, 0.0, 0.8251046025104601,
};

static f64 gal_srgb_tolin_(f64 c)
{
    f64 a = gal_fabs_(c);
    f64 r = a <= 0.04045 ? a / 12.92 : gal_pow_((a + 0.055) / 1.055, 2.4);
    return c < 0 ? -r : r;
}
static f64 gal_srgb_fromlin_(f64 c)
{
    f64 a = gal_fabs_(c);
    f64 r = a > 0.0031308 ? 1.055 * gal_pow_(a, 1 / 2.4) - 0.055 : 12.92 * a;
    return c < 0 ? -r : r;
}

static void gal_hsl2rgb_(f64 h, f64 s, f64 l, f64 out[3])
{
    h = gal_fmod_(h, 360);
    if (h < 0) h += 360;
    for (i32 k = 0; k < 3; k++) {
        f64 n = (f64)(k == 0 ? 0 : k == 1 ? 8 : 4);
        f64 kk = gal_fmod_(n + h / 30, 12);
        f64 a = s * (l < 1 - l ? l : 1 - l);
        f64 m = kk - 3 < 9 - kk ? kk - 3 : 9 - kk;
        if (m > 1) m = 1;
        if (m < -1) m = -1;
        out[k] = l - a * m;
    }
}

static void gal_hwb2rgb_(f64 h, f64 w, f64 b, f64 out[3])
{
    if (w + b >= 1) {
        f64 g = w / (w + b);
        out[0] = out[1] = out[2] = g;
        return;
    }
    gal_hsl2rgb_(h, 1, 0.5, out);
    for (i32 k = 0; k < 3; k++) out[k] = out[k] * (1 - w - b) + w;
}

// A specified color to sRGB (gamma encoded), for computed values.
static gal_color gal_tosrgb_(gal_scolor const *c)
{
    gal_color r;
    f64 v[3], x[3], o[3];
    for (i32 k = 0; k < 3; k++) v[k] = (c->none >> k & 1) ? 0 : c->c[k];
    r.a = (c->none & 8) ? 0 : c->alpha;
    switch (c->space) {
    case GAL_CS_SRGB: o[0] = v[0]; o[1] = v[1]; o[2] = v[2]; break;
    case GAL_CS_SRGB_LINEAR: for (i32 k = 0; k < 3; k++) o[k] = gal_srgb_fromlin_(v[k]); break;
    case GAL_CS_DISPLAY_P3: case GAL_CS_A98: case GAL_CS_REC2020: case GAL_CS_PROPHOTO: {
        f64 lin[3];
        for (i32 k = 0; k < 3; k++) {
            f64 a = gal_fabs_(v[k]), s = v[k] < 0 ? -1 : 1, l;
            switch (c->space) {
            case GAL_CS_DISPLAY_P3: l = gal_srgb_tolin_(a); break;
            case GAL_CS_A98: l = gal_pow_(a, 563.0 / 256); break;
            case GAL_CS_PROPHOTO: l = a <= 16.0 / 512 ? a / 16 : gal_pow_(a, 1.8); break;
            default: {
                f64 al = 1.09929682680944, be = 0.018053968510807;
                l = a < be * 4.5 ? a / 4.5 : gal_pow_((a + al - 1) / al, 1 / 0.45);
            }
            }
            lin[k] = s * l;
        }
        if (c->space == GAL_CS_PROPHOTO) {
            f64 x50[3];
            gal_mat3_(gal_prophoto_to_xyz50_, lin, x50);
            gal_mat3_(gal_d50_to_d65_, x50, x);
        } else {
            gal_mat3_(c->space == GAL_CS_DISPLAY_P3 ? gal_p3_to_xyz_ : c->space == GAL_CS_A98 ?
                      gal_a98_to_xyz_ : gal_rec2020_to_xyz_, lin, x);
        }
        gal_mat3_(gal_xyz65_to_srgb_, x, o);
        for (i32 k = 0; k < 3; k++) o[k] = gal_srgb_fromlin_(o[k]);
        break;
    }
    case GAL_CS_XYZ_D50: case GAL_CS_XYZ_D65:
        if (c->space == GAL_CS_XYZ_D50) gal_mat3_(gal_d50_to_d65_, v, x);
        else { x[0] = v[0]; x[1] = v[1]; x[2] = v[2]; }
        gal_mat3_(gal_xyz65_to_srgb_, x, o);
        for (i32 k = 0; k < 3; k++) o[k] = gal_srgb_fromlin_(o[k]);
        break;
    case GAL_CS_LAB: case GAL_CS_LCH: {
        f64 L = v[0], a = v[1], b = v[2];
        if (c->space == GAL_CS_LCH) {
            f64 h = v[2] * gal_pi_ / 180;
            a = v[1] * gal_cos_(h);
            b = v[1] * gal_sin_(h);
        }
        f64 kappa = 24389.0 / 27, eps = 216.0 / 24389;
        f64 f1 = (L + 16) / 116, f0 = a / 500 + f1, f2 = f1 - b / 200;
        f64 xr = f0*f0*f0 > eps ? f0*f0*f0 : (116 * f0 - 16) / kappa;
        f64 yr = L > kappa * eps ? f1*f1*f1 : L / kappa;
        f64 zr = f2*f2*f2 > eps ? f2*f2*f2 : (116 * f2 - 16) / kappa;
        f64 x50[3] = {xr * 0.9642956764295677, yr, zr * 0.8251046025104602};
        gal_mat3_(gal_d50_to_d65_, x50, x);
        gal_mat3_(gal_xyz65_to_srgb_, x, o);
        for (i32 k = 0; k < 3; k++) o[k] = gal_srgb_fromlin_(o[k]);
        break;
    }
    case GAL_CS_OKLAB: case GAL_CS_OKLCH: {
        f64 L = v[0], a = v[1], b = v[2];
        if (c->space == GAL_CS_OKLCH) {
            f64 h = v[2] * gal_pi_ / 180;
            a = v[1] * gal_cos_(h);
            b = v[1] * gal_sin_(h);
        }
        f64 l_ = L + 0.3963377774 * a + 0.2158037573 * b;
        f64 m_ = L - 0.1055613458 * a - 0.0638541728 * b;
        f64 s_ = L - 0.0894841775 * a - 1.2914855480 * b;
        f64 l = l_*l_*l_, m = m_*m_*m_, s = s_*s_*s_;
        o[0] = gal_srgb_fromlin_(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s);
        o[1] = gal_srgb_fromlin_(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s);
        o[2] = gal_srgb_fromlin_(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s);
        break;
    }
    case GAL_CS_CMYK: {
        f64 k = c->c[3];
        for (i32 q = 0; q < 3; q++) o[q] = (1 - v[q]) * (1 - k);
        break;
    }
    default: o[0] = o[1] = o[2] = 0; break;
    }
    r.r = (f32)o[0]; r.g = (f32)o[1]; r.b = (f32)o[2];
    return r;
}

// System colors (CSS Color 4), with light-scheme values.
static struct { char const *name; u32 rgb; } const gal_syscolors_[] = {
    {"canvas", 0xffffff}, {"canvastext", 0x000000}, {"linktext", 0x0000ee},
    {"visitedtext", 0x551a8b}, {"activetext", 0xff0000}, {"buttonface", 0xefefef},
    {"buttontext", 0x000000}, {"buttonborder", 0x767676}, {"field", 0xffffff},
    {"fieldtext", 0x000000}, {"highlight", 0xb5d5ff}, {"highlighttext", 0x000000},
    {"selecteditem", 0x0060df}, {"selecteditemtext", 0xffffff}, {"mark", 0xffff00},
    {"marktext", 0x000000}, {"graytext", 0x808080}, {"accentcolor", 0x0060df},
    {"accentcolortext", 0xffffff},
    // deprecated system colors (CSS Color 4, appendix A)
    {"activeborder", 0x767676}, {"activecaption", 0xffffff}, {"appworkspace", 0xffffff},
    {"background", 0xffffff}, {"buttonhighlight", 0xefefef}, {"buttonshadow", 0xefefef},
    {"captiontext", 0x000000}, {"inactiveborder", 0x767676}, {"inactivecaption", 0xffffff},
    {"inactivecaptiontext", 0x808080}, {"infobackground", 0xffffff}, {"infotext", 0x000000},
    {"menu", 0xffffff}, {"menutext", 0x000000}, {"scrollbar", 0xffffff},
    {"threeddarkshadow", 0x767676}, {"threedface", 0xc0c0c0}, {"threedhighlight", 0x767676},
    {"threedlightshadow", 0x767676}, {"threedshadow", 0x767676}, {"window", 0xffffff},
    {"windowframe", 0x767676}, {"windowtext", 0x000000},
};

// Parse a hue: a number (degrees) or an angle; none allowed.
static b32 gal_vhue_(gal_vp *p, f64 *out, b32 *none)
{
    gal_ctok const *k = gal_vpeek_(p);
    *none = 0;
    if (!k) return 0;
    if (gal_vident_(k, "none")) { *none = 1; *out = 0; p->i++; return 1; }
    if (k->type == GAL_T_NUMBER) { *out = k->num; p->i++; return 1; }
    if (k->type == GAL_T_DIMENSION) {
        i32 u = gal_unitfind_(k->s);
        if (u < 0 || gal_units_[u].type != GAL_TY_ANGLE) return 0;
        *out = k->num * gal_units_[u].factor;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        gal_calc *c = gal_calcparse_(p, GAL_TY_ANGLE, -1);
        if (!c) {
            c = gal_calcparse_(p, GAL_TY_N, -1);
            if (!c) return 0;
        }
        *out = gal_calceval_(c, 0, 0);
        return 1;
    }
    return 0;
}

// A number or percentage component: pct100 is what 100% means. kind of
// what was given in *what: 1 number, 2 percentage, 3 none.
static b32 gal_vcomp_(gal_vp *p, f64 pct100, b32 allownum, b32 allowpct, f64 *out, i32 *what)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k) return 0;
    if (gal_vident_(k, "none")) { *out = 0; *what = 3; p->i++; return 1; }
    if (k->type == GAL_T_NUMBER && allownum) { *out = k->num; *what = 1; p->i++; return 1; }
    if (k->type == GAL_T_PERCENTAGE && allowpct) { *out = k->num * pct100 / 100; *what = 2; p->i++; return 1; }
    if (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        gal_calc *c = allownum ? gal_calcparse_(p, GAL_TY_N, -1) : 0;
        if (c) { *out = gal_calceval_(c, 0, 0); *what = 1; return 1; }
        if (allowpct) {
            c = gal_calcparse_(p, GAL_TY_N, GAL_TY_N);   // % as fraction
            if (c) { *out = gal_calceval_(c, 0, 0) * pct100; *what = 2; return 1; }
        }
    }
    return 0;
}

// The alpha after "/": number or percentage, clamped to 0..1.
static b32 gal_valpha_(gal_vp *p, gal_scolor *c)
{
    f64 a;
    i32 w;
    if (!gal_vcomp_(p, 1, 1, 1, &a, &w)) return 0;
    if (w == 3) { c->none |= 8; a = 0; }
    c->alpha = (f32)(a < 0 ? 0 : a > 1 ? 1 : a);
    return 1;
}


// The arguments of a color function at its token. Returns 1 if valid.
static b32 gal_vcolor_(gal_vp *p, gal_scolor *c, b32 dark);

// rgb(from <color> ...), hsl(), hwb(), lab(), lch(), oklab(), oklch(),
// color(from <color> <space> ...): each component is a channel keyword, a
// number, a percentage, an angle (hues), none, or a math function of the
// channels (CSS Color 5).
static b32 gal_vrelcolor_(gal_vp *p, gal_scolor *c, gal_str name, b32 dark)
{
    static char const *const rgbch[4] = {"r", "g", "b", "alpha"}, *const hslch[4] = {"h", "s", "l", "alpha"},
                             *const hwbch[4] = {"h", "w", "b", "alpha"}, *const labch[4] = {"l", "a", "b", "alpha"},
                             *const lchch[4] = {"l", "c", "h", "alpha"}, *const xyzch[4] = {"x", "y", "z", "alpha"};
    gal_scolor *org = NEW(p->t, 1, gal_scolor);
    if (!gal_vcolor_(p, org, dark)) return 0;
    i32 sp = -1, hueat = -1;
    b32 legacy = 0;
    char const *const *chn = 0;
    f64 pct[4] = {1, 1, 1, 1};   // what 100% is, per component
    if (gal_strieq_(name, S("rgb")) || gal_strieq_(name, S("rgba"))) { sp = GAL_CS_SRGB; legacy = 1; chn = rgbch; pct[0] = pct[1] = pct[2] = 255; }
    else if (gal_strieq_(name, S("hsl")) || gal_strieq_(name, S("hsla"))) { sp = GAL_MIX_HSL; legacy = 1; chn = hslch; hueat = 0; pct[1] = pct[2] = 100; }
    else if (gal_strieq_(name, S("hwb"))) { sp = GAL_MIX_HWB; legacy = 1; chn = hwbch; hueat = 0; pct[1] = pct[2] = 100; }
    else if (gal_strieq_(name, S("lab"))) { sp = GAL_CS_LAB; chn = labch; pct[0] = 100; pct[1] = pct[2] = 125; }
    else if (gal_strieq_(name, S("oklab"))) { sp = GAL_CS_OKLAB; chn = labch; pct[1] = pct[2] = 0.4; }
    else if (gal_strieq_(name, S("lch"))) { sp = GAL_CS_LCH; chn = lchch; hueat = 2; pct[0] = 100; pct[1] = 150; }
    else if (gal_strieq_(name, S("oklch"))) { sp = GAL_CS_OKLCH; chn = lchch; hueat = 2; pct[1] = 0.4; }
    else if (gal_strieq_(name, S("color"))) {
        gal_ctok const *s = gal_vpeek_(p);
        if (!s || s->type != GAL_T_IDENT) return 0;
        if (gal_strieq_(s->s, S("xyz"))) sp = GAL_CS_XYZ_D65;
        else for (i32 q = 0; q < GAL_CS_CMYK; q++) {
            iz nl = 0;
            while (gal_csnames_[q][nl]) nl++;
            gal_str z = {gal_csnames_[q], nl};
            if (gal_strieq_(s->s, z)) sp = q;
        }
        if (sp < 0 || sp == GAL_CS_LAB || sp == GAL_CS_LCH || sp == GAL_CS_OKLAB || sp == GAL_CS_OKLCH) return 0;
        p->i++;
        chn = sp == GAL_CS_XYZ_D50 || sp == GAL_CS_XYZ_D65 ? xyzch : rgbch;
    } else return 0;
    gal_calc const **rel = NEW(p->t, 4, gal_calc const *);
    for (i32 q = 0; q < 4; q++) {
        gal_ctok const *k = gal_vpeek_(p);
        if (q == 3) {
            if (!k) {
                // alpha defaults to the origin's
                gal_cop *op = NEW(p->t, 1, gal_cop);
                op->op = GAL_C_CHAN; op->unit = GAL_U_NONE; op->v = 3;
                gal_calc *e = NEW(p->t, 1, gal_calc);
                e->op = op; e->n = 1; e->type = GAL_TY_N;
                rel[3] = e;
                break;
            }
            if (!gal_vdelim_(k, '/')) return 0;
            p->i++;
            k = gal_vpeek_(p);
        }
        if (!k) return 0;
        if (gal_vident_(k, "none")) { p->i++; rel[q] = 0; continue; }
        gal_cop *op = NEW(p->t, 1, gal_cop);
        op->unit = GAL_U_NONE;
        op->op = GAL_C_LEAF;
        if (k->type == GAL_T_IDENT) {
            i32 ch = -1;
            for (i32 r = 0; r < 4; r++) if (gal_vident_(k, chn[r])) ch = r;
            if (ch < 0) return 0;
            op->op = GAL_C_CHAN;
            op->v = ch;
            p->i++;
        } else if (k->type == GAL_T_NUMBER) { op->v = k->num; p->i++; }
        else if (k->type == GAL_T_PERCENTAGE && q != hueat) { op->v = k->num / 100 * pct[q]; p->i++; }
        else if (k->type == GAL_T_DIMENSION && q == hueat) {
            f64 deg;
            if (!gal_vhue_(p, &deg, &(b32){0})) return 0;
            op->v = deg;
        } else if (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
            gal_vp sub = *p;
            sub.relch = chn;
            gal_calc *e = gal_calcparse_(&sub, GAL_TY_N, -1);
            if (!e && q == hueat) e = gal_calcparse_(&sub, GAL_TY_ANGLE, -1);
            if (!e) return 0;
            p->i = sub.i;
            rel[q] = e;
            continue;
        } else return 0;
        gal_calc *e = NEW(p->t, 1, gal_calc);
        e->op = op; e->n = 1; e->type = GAL_TY_N;
        rel[q] = e;
    }
    if (!gal_vdone_(p)) return 0;
    c->kind = GAL_SC_REL;
    c->space = (u8)sp;
    c->legacy = (u8)legacy;
    c->pair = org;
    c->rel = rel;
    return 1;
}

static b32 gal_vcolorfn_(gal_vp *p, gal_scolor *c, b32 dark)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_str name = k->s;
    i32 close = k->match;
    if (close > p->end) return 0;
    i32 end = p->end;
    p->i++;
    p->end = close;
    b32 ok = 0;
    c->kind = GAL_SC_COLOR;
    c->alpha = 1;
    f64 v[4] = {0, 0, 0, 0};
    i32 w[4] = {0, 0, 0, 0};
    b32 rgb = gal_strieq_(name, S("rgb")) || gal_strieq_(name, S("rgba"));
    b32 hsl = gal_strieq_(name, S("hsl")) || gal_strieq_(name, S("hsla"));
    if (gal_vident_(gal_vpeek_(p), "from")) {
        p->i++;
        ok = gal_vrelcolor_(p, c, name, dark);
        goto out;
    }
    if (rgb || hsl) {
        // legacy syntax with commas, or modern with spaces and /
        i32 save = p->i;
        b32 legacy = 0;
        for (i32 j = p->i; j < close; j = gal_cnext_(p->ts, j, close)) {
            if (p->ts->t[j].type == GAL_T_COMMA) { legacy = 1; break; }
        }
        c->legacy = 1;
        c->space = GAL_CS_SRGB;
        if (rgb) {
            if (legacy) {
                // all numbers or all percentages; no none
                for (i32 q = 0; q < 3; q++) {
                    if (q && (!gal_vpeek_(p) || gal_vpeek_(p)->type != GAL_T_COMMA)) goto out;
                    if (q) p->i++;
                    if (!gal_vcomp_(p, 255, 1, 1, &v[q], &w[q]) || w[q] == 3) goto out;
                    if (q && w[q] != w[0]) goto out;
                }
                if (gal_vpeek_(p)) {
                    if (gal_vpeek_(p)->type != GAL_T_COMMA) goto out;
                    p->i++;
                    f64 a;
                    i32 aw;
                    if (!gal_vcomp_(p, 1, 1, 1, &a, &aw) || aw == 3) goto out;
                    c->alpha = (f32)(a < 0 ? 0 : a > 1 ? 1 : a);
                }
            } else {
                for (i32 q = 0; q < 3; q++) {
                    if (!gal_vcomp_(p, 255, 1, 1, &v[q], &w[q])) goto out;
                    if (w[q] == 3) c->none |= (u8)(1 << q);
                }
                if (gal_vpeek_(p)) {
                    if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
                    p->i++;
                    if (!gal_valpha_(p, c)) goto out;
                }
            }
            if (!gal_vdone_(p)) goto out;
            for (i32 q = 0; q < 3; q++) {
                f64 x = v[q] / 255;
                c->c[q] = (f32)(x < 0 ? 0 : x > 1 ? 1 : x);
            }
            // none in legacy-serialized colors serializes as 0
            c->none &= 8;
            ok = 1;
        } else {
            f64 h;
            b32 hn;
            if (legacy) {
                if (!gal_vhue_(p, &h, &hn) || hn) goto out;
                for (i32 q = 1; q < 3; q++) {
                    if (!gal_vpeek_(p) || gal_vpeek_(p)->type != GAL_T_COMMA) goto out;
                    p->i++;
                    if (!gal_vcomp_(p, 100, 0, 1, &v[q], &w[q]) || w[q] == 3) goto out;
                }
                if (gal_vpeek_(p)) {
                    if (gal_vpeek_(p)->type != GAL_T_COMMA) goto out;
                    p->i++;
                    f64 a;
                    i32 aw;
                    if (!gal_vcomp_(p, 1, 1, 1, &a, &aw) || aw == 3) goto out;
                    c->alpha = (f32)(a < 0 ? 0 : a > 1 ? 1 : a);
                }
            } else {
                if (!gal_vhue_(p, &h, &hn)) goto out;
                for (i32 q = 1; q < 3; q++) {
                    if (!gal_vcomp_(p, 100, 1, 1, &v[q], &w[q])) goto out;
                }
                if (gal_vpeek_(p)) {
                    if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
                    p->i++;
                    if (!gal_valpha_(p, c)) goto out;
                }
            }
            if (!gal_vdone_(p)) goto out;
            f64 s = v[1] / 100, l = v[2] / 100, o[3];
            if (s < 0) s = 0;
            gal_hsl2rgb_(h, s, l, o);
            for (i32 q = 0; q < 3; q++) c->c[q] = (f32)(o[q] < 0 ? 0 : o[q] > 1 ? 1 : o[q]);
            c->none &= 8;
            ok = 1;
        }
        (void)save;
    } else if (gal_strieq_(name, S("hwb"))) {
        f64 h;
        b32 hn;
        c->legacy = 1;
        c->space = GAL_CS_SRGB;
        if (!gal_vhue_(p, &h, &hn)) goto out;
        for (i32 q = 1; q < 3; q++) if (!gal_vcomp_(p, 100, 1, 1, &v[q], &w[q])) goto out;
        if (gal_vpeek_(p)) {
            if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
            p->i++;
            if (!gal_valpha_(p, c)) goto out;
        }
        if (!gal_vdone_(p)) goto out;
        f64 o[3];
        gal_hwb2rgb_(h, v[1] / 100, v[2] / 100, o);
        for (i32 q = 0; q < 3; q++) c->c[q] = (f32)(o[q] < 0 ? 0 : o[q] > 1 ? 1 : o[q]);
        c->none &= 8;
        ok = 1;
    } else if (gal_strieq_(name, S("lab")) || gal_strieq_(name, S("oklab")) ||
               gal_strieq_(name, S("lch")) || gal_strieq_(name, S("oklch"))) {
        b32 ok_ = name.len == 5;
        b32 lch = (name.data[name.len - 1] | 32) == 'h';
        c->space = (u8)(lch ? (ok_ ? GAL_CS_OKLCH : GAL_CS_LCH) : (ok_ ? GAL_CS_OKLAB : GAL_CS_LAB));
        f64 lmax = ok_ ? 1 : 100;
        f64 abmax = ok_ ? 0.4 : 125, cmax = ok_ ? 0.4 : 150;
        if (!gal_vcomp_(p, lmax, 1, 1, &v[0], &w[0])) goto out;
        if (!gal_vcomp_(p, lch ? cmax : abmax, 1, 1, &v[1], &w[1])) goto out;
        if (lch) {
            b32 hn;
            if (!gal_vhue_(p, &v[2], &hn)) goto out;
            w[2] = hn ? 3 : 1;
        } else if (!gal_vcomp_(p, abmax, 1, 1, &v[2], &w[2])) goto out;
        if (gal_vpeek_(p)) {
            if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
            p->i++;
            if (!gal_valpha_(p, c)) goto out;
        }
        if (!gal_vdone_(p)) goto out;
        (void)lmax;
        if (lch) {
            v[2] = gal_fmod_(v[2], 360);
            if (v[2] < 0) v[2] += 360;
        }
        for (i32 q = 0; q < 3; q++) {
            c->c[q] = (f32)v[q];
            if (w[q] == 3) c->none |= (u8)(1 << q);
        }
        ok = 1;
    } else if (gal_strieq_(name, S("color"))) {
        gal_ctok const *s = gal_vpeek_(p);
        if (!s || s->type != GAL_T_IDENT) goto out;
        i32 sp = -1;
        for (i32 q = 0; q < GAL_CS_CMYK; q++) {
            iz nl = 0;
            while (gal_csnames_[q][nl]) nl++;
            gal_str z = {gal_csnames_[q], nl};
            if (gal_strieq_(s->s, z)) sp = q;
        }
        if (sp == GAL_CS_LAB || sp == GAL_CS_LCH || sp == GAL_CS_OKLAB || sp == GAL_CS_OKLCH) sp = -1;
        if (gal_strieq_(s->s, S("xyz"))) sp = GAL_CS_XYZ_D65;
        b32 custom = s->s.len > 2 && s->s.data[0] == '-' && s->s.data[1] == '-';
        if (sp < 0 && !custom) goto out;
        p->i++;
        i32 nc = 0;
        if (custom) {
            c->space = GAL_CS_CUSTOM;
            c->custom = s->s;
            while (gal_vpeek_(p) && !gal_vdelim_(gal_vpeek_(p), '/') && nc < 4) {
                if (!gal_vcomp_(p, 1, 1, 1, &v[nc], &w[nc])) goto out;
                nc++;
            }
            if (gal_vpeek_(p) && !gal_vdelim_(gal_vpeek_(p), '/')) goto out;
        } else {
            c->space = (u8)sp;
            for (nc = 0; nc < 3; nc++) if (!gal_vcomp_(p, 1, 1, 1, &v[nc], &w[nc])) goto out;
        }
        if (gal_vpeek_(p)) {
            if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
            p->i++;
            if (!gal_valpha_(p, c)) goto out;
        }
        if (!gal_vdone_(p)) goto out;
        for (i32 q = 0; q < nc; q++) {
            c->c[q] = (f32)v[q];
            if (w[q] == 3) c->none |= (u8)(1 << q);
        }
        if (custom) c->none = (u8)(c->none | (nc << 4));   // component count, for serializing
        ok = 1;
    } else if (gal_strieq_(name, S("device-cmyk"))) {
        c->space = GAL_CS_CMYK;
        b32 commas = 0;
        for (i32 j = p->i; j < close; j = gal_cnext_(p->ts, j, close)) commas |= p->ts->t[j].type == GAL_T_COMMA;
        for (i32 q = 0; q < 4; q++) {
            if (commas && q) {
                if (!gal_vpeek_(p) || gal_vpeek_(p)->type != GAL_T_COMMA) goto out;
                p->i++;
            }
            // the legacy comma form takes numbers only
            if (!gal_vcomp_(p, 1, 1, !commas, &v[q], &w[q]) || w[q] == 3) goto out;
            if (v[q] < 0) v[q] = 0;
            if (v[q] > 1) v[q] = 1;
        }
        if (gal_vpeek_(p)) {
            if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
            p->i++;
            if (!gal_valpha_(p, c)) goto out;
        }
        if (!gal_vdone_(p)) goto out;
        for (i32 q = 0; q < 4; q++) c->c[q] = (f32)v[q];
        ok = 1;
    } else if (gal_strieq_(name, S("color-mix"))) {
        // in <space> [<hue-method> hue]? , <color> && <percentage>? , <color> && <percentage>?
        gal_ctok const *k1 = gal_vpeek_(p);
        if (!gal_vident_(k1, "in")) goto out;
        p->i++;
        k1 = gal_vpeek_(p);
        if (!k1 || k1->type != GAL_T_IDENT) goto out;
        i32 sp = -1;
        if (gal_strieq_(k1->s, S("xyz"))) sp = GAL_CS_XYZ_D65;
        else if (gal_strieq_(k1->s, S("hsl"))) sp = GAL_MIX_HSL;
        else if (gal_strieq_(k1->s, S("hwb"))) sp = GAL_MIX_HWB;
        else for (i32 q = 0; q < GAL_CS_CMYK; q++) {
            char const *nm = gal_csnames_[q];
            iz nl = 0;
            while (nm[nl]) nl++;
            gal_str z = {nm, nl};
            if (gal_strieq_(k1->s, z)) sp = q;
        }
        if (sp < 0) goto out;
        p->i++;
        b32 polar = sp == GAL_CS_LCH || sp == GAL_CS_OKLCH || sp == GAL_MIX_HSL || sp == GAL_MIX_HWB;
        k1 = gal_vpeek_(p);
        i32 hue = GAL_HUE_SHORTER;
        if (k1 && k1->type == GAL_T_IDENT) {
            hue = gal_vident_(k1, "shorter") ? GAL_HUE_SHORTER : gal_vident_(k1, "longer") ? GAL_HUE_LONGER :
                  gal_vident_(k1, "increasing") ? GAL_HUE_INCREASING : gal_vident_(k1, "decreasing") ? GAL_HUE_DECREASING : -1;
            if (hue < 0 || !polar) goto out;
            p->i++;
            if (!gal_vident_(gal_vpeek_(p), "hue")) goto out;
            p->i++;
        }
        gal_scolor *pair = NEW(p->t, 2, gal_scolor);
        f64 pct[2] = {-1, -1};
        for (i32 q = 0; q < 2; q++) {
            gal_ctok const *cm = gal_vpeek_(p);
            if (!cm || cm->type != GAL_T_COMMA) goto out;
            p->i++;
            b32 got = 0;
            for (i32 r = 0; r < 2; r++) {
                gal_ctok const *z = gal_vpeek_(p);
                if (z && z->type == GAL_T_PERCENTAGE && pct[q] < 0) {
                    if (z->num < 0 || z->num > 100) goto out;
                    pct[q] = z->num;
                    p->i++;
                } else if (!got && z && z->type != GAL_T_COMMA) {
                    if (!gal_vcolor_(p, &pair[q], dark)) goto out;
                    got = 1;
                }
            }
            if (!got) goto out;
        }
        if (!gal_vdone_(p)) goto out;
        if (pct[0] >= 0 && pct[1] >= 0 && pct[0] + pct[1] <= 0) goto out;
        c->kind = GAL_SC_MIX;
        c->space = (u8)sp;
        c->hue = (u8)hue;
        c->c[0] = (f32)pct[0];
        c->c[1] = (f32)pct[1];
        c->pair = pair;
        ok = 1;
    } else if (gal_strieq_(name, S("light-dark"))) {
        gal_scolor *pair = NEW(p->t, 2, gal_scolor);
        if (!gal_vcolor_(p, &pair[0], dark)) goto out;
        gal_ctok const *cm = gal_vpeek_(p);
        if (!cm || cm->type != GAL_T_COMMA) goto out;
        p->i++;
        if (!gal_vcolor_(p, &pair[1], dark)) goto out;
        if (!gal_vdone_(p)) goto out;
        c->kind = GAL_SC_LIGHTDARK;
        c->pair = pair;
        ok = 1;
    }
out:
    p->end = end;
    p->i = close + 1;
    return ok;
}

// Parse a color at the current token. dark selects light-dark()'s second
// color when the caller wants it resolved (it is kept as a pair).
static b32 gal_vcolor_(gal_vp *p, gal_scolor *c, b32 dark)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(c, (iz)sizeof(*c));
    (void)dark;
    if (!k) return 0;
    c->alpha = 1;
    if (k->type == GAL_T_HASH) {
        gal_str h = k->s;
        u32 d[8];
        if (h.len != 3 && h.len != 4 && h.len != 6 && h.len != 8) return 0;
        for (iz q = 0; q < h.len; q++) {
            if (!gal_ishex_((u8)h.data[q])) return 0;
            d[q] = (u32)gal_hexval_((u8)h.data[q]);
        }
        u32 r, g, b, a = 255;
        if (h.len <= 4) {
            r = d[0] * 17; g = d[1] * 17; b = d[2] * 17;
            if (h.len == 4) a = d[3] * 17;
        } else {
            r = d[0] * 16 + d[1]; g = d[2] * 16 + d[3]; b = d[4] * 16 + d[5];
            if (h.len == 8) a = d[6] * 16 + d[7];
        }
        c->legacy = 1;
        c->c[0] = (f32)r / 255; c->c[1] = (f32)g / 255; c->c[2] = (f32)b / 255;
        c->alpha = (f32)a / 255;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_IDENT) {
        gal_str s = k->s;
        if (gal_strieq_(s, S("currentcolor"))) { c->kind = GAL_SC_CURRENT; p->i++; return 1; }
        if (gal_strieq_(s, S("transparent"))) { c->legacy = 1; c->alpha = 0; p->i++; return 1; }
        // binary search over the sorted names, case-insensitively
        i32 lo = 0, hi = (i32)countof(gal_named_) - 1;
        while (lo <= hi) {
            i32 mid = (lo + hi) / 2;
            char const *nm = gal_named_[mid].name;
            i32 cmp = 0;
            iz q = 0;
            for (; !cmp && q < s.len && nm[q]; q++) cmp = (i32)gal_lower_((u8)s.data[q]) - (i32)(u8)nm[q];
            if (!cmp) cmp = q < s.len ? 1 : nm[q] ? -1 : 0;
            if (!cmp) {
                u32 v = gal_named_[mid].rgb;
                c->legacy = 1;
                c->c[0] = (f32)(v >> 16) / 255; c->c[1] = (f32)(v >> 8 & 255) / 255; c->c[2] = (f32)(v & 255) / 255;
                p->i++;
                return 1;
            }
            if (cmp < 0) hi = mid - 1; else lo = mid + 1;
        }
        for (i32 q = 0; q < countof(gal_syscolors_); q++) {
            iz nl = 0;
            while (gal_syscolors_[q].name[nl]) nl++;
            gal_str z = {gal_syscolors_[q].name, nl};
            if (gal_strieq_(s, z)) {
                u32 v = gal_syscolors_[q].rgb;
                c->kind = GAL_SC_SYSTEM;
                c->legacy = 1;
                c->c[0] = (f32)(v >> 16) / 255; c->c[1] = (f32)(v >> 8 & 255) / 255; c->c[2] = (f32)(v & 255) / 255;
                p->i++;
                return 1;
            }
        }
        return 0;
    }
    if (k->type == GAL_T_FUNCTION) return gal_vcolorfn_(p, c, dark);
    return 0;
}

// sRGB (gamma encoded) to a color-mix() interpolation space.
static void gal_tospace_(gal_color s, i32 sp, f64 o[3])
{
    static f64 const srgb_to_xyz65[9] = {
        0.41239079926595934, 0.357584339383878, 0.1804807884018343,
        0.21263900587151027, 0.715168678767756, 0.07219231536073371,
        0.01933081871559182, 0.11919477979462598, 0.9505321522496607,
    };
    static f64 const d65_to_d50[9] = {
        1.0479298208405488, 0.022946793341019088, -0.05019222954313557,
        0.029627815688159344, 0.990434484573249, -0.01707382502938514,
        -0.009243058152591178, 0.015055144896577895, 0.7518742899580008,
    };
    f64 g[3] = {s.r, s.g, s.b}, lin[3], x[3], x50[3];
    for (i32 k = 0; k < 3; k++) lin[k] = gal_srgb_tolin_(g[k]);
    switch (sp) {
    case GAL_CS_SRGB_LINEAR: for (i32 k = 0; k < 3; k++) o[k] = lin[k]; return;
    case GAL_CS_XYZ_D65: gal_mat3_(srgb_to_xyz65, lin, o); return;
    case GAL_CS_XYZ_D50: gal_mat3_(srgb_to_xyz65, lin, x); gal_mat3_(d65_to_d50, x, o); return;
    case GAL_CS_LAB: case GAL_CS_LCH: {
        gal_mat3_(srgb_to_xyz65, lin, x);
        gal_mat3_(d65_to_d50, x, x50);
        f64 kappa = 24389.0 / 27, eps = 216.0 / 24389, f[3];
        f64 w[3] = {x50[0] / 0.9642956764295677, x50[1], x50[2] / 0.8251046025104602};
        for (i32 k = 0; k < 3; k++) f[k] = w[k] > eps ? gal_pow_(w[k], 1.0 / 3) : (kappa * w[k] + 16) / 116;
        o[0] = 116 * f[1] - 16; o[1] = 500 * (f[0] - f[1]); o[2] = 200 * (f[1] - f[2]);
        break;
    }
    case GAL_CS_OKLAB: case GAL_CS_OKLCH: {
        f64 l = 0.4122214708 * lin[0] + 0.5363325363 * lin[1] + 0.0514459929 * lin[2];
        f64 m = 0.2119034982 * lin[0] + 0.6806995451 * lin[1] + 0.1073969566 * lin[2];
        f64 z = 0.0883024619 * lin[0] + 0.2817188376 * lin[1] + 0.6299787005 * lin[2];
        l = l < 0 ? -gal_pow_(-l, 1.0 / 3) : gal_pow_(l, 1.0 / 3);
        m = m < 0 ? -gal_pow_(-m, 1.0 / 3) : gal_pow_(m, 1.0 / 3);
        z = z < 0 ? -gal_pow_(-z, 1.0 / 3) : gal_pow_(z, 1.0 / 3);
        o[0] = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * z;
        o[1] = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * z;
        o[2] = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * z;
        break;
    }
    case GAL_MIX_HSL: case GAL_MIX_HWB: {
        f64 mx = g[0] > g[1] ? (g[0] > g[2] ? g[0] : g[2]) : (g[1] > g[2] ? g[1] : g[2]);
        f64 mn = g[0] < g[1] ? (g[0] < g[2] ? g[0] : g[2]) : (g[1] < g[2] ? g[1] : g[2]);
        f64 d = mx - mn, h = 0;
        if (d > 0) {
            if (mx == g[0]) h = gal_fmod_((g[1] - g[2]) / d, 6);
            else if (mx == g[1]) h = (g[2] - g[0]) / d + 2;
            else h = (g[0] - g[1]) / d + 4;
            h *= 60;
            if (h < 0) h += 360;
        }
        o[0] = h;
        if (sp == GAL_MIX_HWB) { o[1] = mn; o[2] = 1 - mx; return; }
        f64 L = (mx + mn) / 2;
        o[1] = d == 0 ? 0 : d / (1 - gal_fabs_(2 * L - 1));
        o[2] = L;
        return;
    }
    default: for (i32 k = 0; k < 3; k++) o[k] = g[k]; return;
    }
    if (sp == GAL_CS_LCH || sp == GAL_CS_OKLCH) {
        f64 a = o[1], b = o[2], h = gal_atan2_(b, a) * 180 / gal_pi_;
        o[1] = gal_sqrt_(a * a + b * b);
        o[2] = h < 0 ? h + 360 : h;
    }
}

// color-mix(): premultiplied interpolation in the mix's space (CSS Color 5).
static gal_color gal_mix_(gal_scolor const *c, gal_color a, gal_color b)
{
    i32 sp = c->space;
    f64 p1 = c->c[0], p2 = c->c[1];
    if (p1 < 0 && p2 < 0) p1 = p2 = 50;
    else if (p1 < 0) p1 = 100 - p2;
    else if (p2 < 0) p2 = 100 - p1;
    f64 sum = p1 + p2, mult = sum < 100 ? sum / 100 : 1;
    if (sum <= 0) { gal_color z = {0, 0, 0, 0}; return z; }
    p1 /= sum; p2 /= sum;
    f64 u[3], v[3], o[3];
    gal_tospace_(a, sp, u);
    gal_tospace_(b, sp, v);
    i32 hk = sp == GAL_CS_LCH || sp == GAL_CS_OKLCH ? 2 : sp == GAL_MIX_HSL || sp == GAL_MIX_HWB ? 0 : -1;
    // powerless hues (achromatic colors) take the other color's
    b32 nu = 0, nv = 0;
    if (hk == 2) { nu = u[1] < 1e-4 * (sp == GAL_CS_LCH ? 100 : 1); nv = v[1] < 1e-4 * (sp == GAL_CS_LCH ? 100 : 1); }
    else if (sp == GAL_MIX_HSL) { nu = u[1] < 1e-6; nv = v[1] < 1e-6; }
    else if (sp == GAL_MIX_HWB) { nu = u[1] + u[2] >= 1 - 1e-6; nv = v[1] + v[2] >= 1 - 1e-6; }
    f64 al = a.a * p1 + b.a * p2;
    for (i32 k = 0; k < 3; k++) {
        if (k == hk) {
            f64 h1 = u[k], h2 = v[k];
            if (nu && nv) h1 = h2 = 0;
            else if (nu) h1 = h2;
            else if (nv) h2 = h1;
            f64 d = h2 - h1;
            switch (c->hue) {
            case GAL_HUE_SHORTER: if (d > 180) h1 += 360; else if (d < -180) h2 += 360; break;
            case GAL_HUE_LONGER: if (d > 0 && d < 180) h1 += 360; else if (d > -180 && d <= 0) h2 += 360; break;
            case GAL_HUE_INCREASING: if (d < 0) h2 += 360; break;
            default: if (d > 0) h1 += 360; break;
            }
            o[k] = gal_fmod_(h1 * p1 + h2 * p2, 360);
            continue;
        }
        o[k] = al > 0 ? (u[k] * a.a * p1 + v[k] * b.a * p2) / al : u[k] * p1 + v[k] * p2;
    }
    gal_color r;
    if (sp == GAL_MIX_HSL || sp == GAL_MIX_HWB) {
        f64 rgb[3];
        if (sp == GAL_MIX_HSL) gal_hsl2rgb_(o[0], o[1], o[2], rgb); else gal_hwb2rgb_(o[0], o[1], o[2], rgb);
        r.r = (f32)rgb[0]; r.g = (f32)rgb[1]; r.b = (f32)rgb[2];
    } else {
        gal_scolor t;
        gal_zero_(&t, (iz)sizeof(t));
        t.space = (u8)sp;
        for (i32 k = 0; k < 3; k++) t.c[k] = (f32)o[k];
        t.alpha = 1;
        r = gal_tosrgb_(&t);
    }
    r.a = (f32)(al * mult);
    return r;
}

// Relative color: the origin's channels in the function's space and
// ranges, the components evaluated over them, then converted to sRGB.
static gal_color gal_relresolve_(gal_scolor const *c, gal_color org)
{
    f64 ch[4], o[3], v[4];
    i32 sp = c->space;
    gal_tospace_(org, sp, o);
    for (i32 q = 0; q < 3; q++) ch[q] = o[q];
    if (sp == GAL_CS_SRGB && c->legacy) for (i32 q = 0; q < 3; q++) ch[q] = o[q] * 255;
    if (sp == GAL_MIX_HSL || sp == GAL_MIX_HWB) { ch[1] *= 100; ch[2] *= 100; }
    ch[3] = org.a;
    u8 none = 0;
    for (i32 q = 0; q < 4; q++) {
        gal_calc const *e = c->rel[q];
        if (!e) { v[q] = 0; none |= (u8)(1 << q); continue; }
        gal_cop tmp[GAL_MAX_CALC];
        if (e->n > GAL_MAX_CALC) { v[q] = 0; continue; }
        for (i32 k = 0; k < e->n; k++) {
            tmp[k] = e->op[k];
            if (tmp[k].op == GAL_C_CHAN) { tmp[k].op = GAL_C_LEAF; tmp[k].v = ch[(i32)e->op[k].v]; }
        }
        gal_calc ec = *e;
        ec.op = tmp;
        v[q] = gal_calceval_(&ec, 0, 0);
        if (gal_isnan_(v[q])) v[q] = 0;
    }
    gal_scolor r;
    gal_zero_(&r, (iz)sizeof(r));
    r.kind = GAL_SC_COLOR;
    r.space = (u8)sp;
    r.none = none;
    r.alpha = (f32)(v[3] < 0 ? 0 : v[3] > 1 ? 1 : v[3]);
    if (sp == GAL_MIX_HSL || sp == GAL_MIX_HWB) {
        f64 rgb[3];
        if (sp == GAL_MIX_HSL) gal_hsl2rgb_(v[0], (v[1] < 0 ? 0 : v[1]) / 100, v[2] / 100, rgb);
        else gal_hwb2rgb_(v[0], v[1] / 100, v[2] / 100, rgb);
        r.space = GAL_CS_SRGB;
        r.none &= 8;
        for (i32 q = 0; q < 3; q++) r.c[q] = (f32)rgb[q];
    } else {
        f64 sc = sp == GAL_CS_SRGB && c->legacy ? 255 : 1;
        if (sp == GAL_CS_LCH || sp == GAL_CS_OKLCH) { v[2] = gal_fmod_(v[2], 360); if (v[2] < 0) v[2] += 360; }
        for (i32 q = 0; q < 3; q++) r.c[q] = (f32)(v[q] / sc);
    }
    gal_color out = gal_tosrgb_(&r);
    out.r = out.r < 0 ? 0 : out.r > 1 ? 1 : out.r;
    out.g = out.g < 0 ? 0 : out.g > 1 ? 1 : out.g;
    out.b = out.b < 0 ? 0 : out.b > 1 ? 1 : out.b;
    return out;
}

// Resolve a specified color for an element: currentcolor is the given
// current color, light-dark() picks by scheme.
static gal_color gal_colorresolve_(gal_scolor const *c, gal_color current, b32 dark)
{
    if (c->kind == GAL_SC_CURRENT) return current;
    if (c->kind == GAL_SC_LIGHTDARK) return gal_colorresolve_(&c->pair[dark ? 1 : 0], current, dark);
    if (c->kind == GAL_SC_MIX)
        return gal_mix_(c, gal_colorresolve_(&c->pair[0], current, dark), gal_colorresolve_(&c->pair[1], current, dark));
    if (c->kind == GAL_SC_REL) return gal_relresolve_(c, gal_colorresolve_(&c->pair[0], current, dark));
    return gal_tosrgb_(c);
}

// Serialize a specified color as CSS Color 4 says (in its own space).
static void gal_colorserial_(gal_t *t, gal_buf *b, gal_scolor const *c)
{
    if (c->kind == GAL_SC_CURRENT) { gal_bputs_(t, b, S("currentcolor")); return; }
    if (c->kind == GAL_SC_MIX || c->kind == GAL_SC_REL) {
        // resolved (currentcolor as black), in sRGB
        gal_color k = {0, 0, 0, 1}, r = gal_colorresolve_(c, k, 0);
        gal_scolor s;
        gal_zero_(&s, (iz)sizeof(s));
        s.space = GAL_CS_SRGB;
        s.c[0] = r.r; s.c[1] = r.g; s.c[2] = r.b; s.alpha = r.a;
        gal_colorserial_(t, b, &s);
        return;
    }
    if (c->legacy) {
        b32 a = c->alpha < 1;
        gal_bputs_(t, b, a ? S("rgba(") : S("rgb("));
        for (i32 q = 0; q < 3; q++) {
            if (q) gal_bputs_(t, b, S(", "));
            gal_bputnum_(t, b, c->c[q] * 255.0, 3);
        }
        if (a) { gal_bputs_(t, b, S(", ")); gal_bputnum_(t, b, c->alpha, 4); }
        gal_bputc_(t, b, ')');
        return;
    }
    i32 nc = 3;
    if (c->space == GAL_CS_LAB || c->space == GAL_CS_LCH || c->space == GAL_CS_OKLAB || c->space == GAL_CS_OKLCH) {
        char const *nm = gal_csnames_[c->space];
        iz nl = 0;
        while (nm[nl]) nl++;
        gal_bput_(t, b, nm, nl);
        gal_bputc_(t, b, '(');
    } else {
        gal_bputs_(t, b, S("color("));
        if (c->space == GAL_CS_CUSTOM) { gal_bputs_(t, b, c->custom); nc = c->none >> 4; }
        else {
            char const *nm = gal_csnames_[c->space];
            iz nl = 0;
            while (nm[nl]) nl++;
            gal_bput_(t, b, nm, nl);
        }
        if (c->space == GAL_CS_CMYK) nc = 4;
        if (nc) gal_bputc_(t, b, ' ');
    }
    for (i32 q = 0; q < nc; q++) {
        if (q) gal_bputc_(t, b, ' ');
        if (q < 3 && (c->none >> q & 1)) gal_bputs_(t, b, S("none"));
        else gal_bputnum_(t, b, c->c[q], 6);
    }
    if (c->none & 8) gal_bputs_(t, b, S(" / none"));
    else if (c->alpha < 1) { gal_bputs_(t, b, S(" / ")); gal_bputnum_(t, b, c->alpha, 6); }
    gal_bputc_(t, b, ')');
}

typedef struct {
    gal_t *t;
    gal_str css;
    b32 ok, dark;
    gal_color out;
    gal_buf ser;
} gal_colorjob;

static void gal_colorjob_(void *arg)
{
    gal_colorjob *j = (gal_colorjob *)arg;
    gal_ctoks *ts = gal_ctokenize_(j->t, j->css, 0);
    gal_vp p;
    gal_zero_(&p, (iz)sizeof(p));
    p.t = j->t;
    p.cx = j->t->cx;
    p.ts = ts;
    p.end = ts->n - 1;
    gal_scolor c;
    if (!gal_vcolor_(&p, &c, j->dark) || !gal_vdone_(&p)) return;
    j->ok = 1;
    gal_color black = {0, 0, 0, 1};
    j->out = gal_colorresolve_(&c, black, j->dark);
    gal_scolor s = c;
    if (c.kind == GAL_SC_LIGHTDARK) {
        s = c.pair[j->dark ? 1 : 0];
        s.legacy = 0;   // a resolved light-dark() serializes in color()
    }
    gal_colorserial_(j->t, &j->ser, &s);
}

int32_t gal_parse_color(gal_ctx *cx, gal_str css, int32_t dark, gal_color *out, char *serial,
                        ptrdiff_t cap, ptrdiff_t *nserial)
{
    if (!cx) return 0;
    // a scratch arena on the context's arena, reset after
    gal_mark m = gal_save(cx->arena);
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_colorjob j;
    gal_zero_(&j, (iz)sizeof(j));
    j.t = &t;
    j.css = css;
    j.dark = dark != 0;
    b32 ran = gal_run_(&t, &cx->host, gal_colorjob_, &j);
    if (ran && j.ok) {
        if (out) *out = j.out;
        if (serial) {
            iz n = j.ser.len < cap ? j.ser.len : cap;
            gal_cpy_(serial, j.ser.data, n);
        }
        if (nserial) *nserial = j.ser.len;
    }
    gal_reset(cx->arena, m);
    return ran && j.ok;
}
