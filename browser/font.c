// Unlicense (public domain): see LICENSE in the repository root
//
// Fonts. Font matching goes through fontconfig; shaping through HarfBuzz
// (with its own OpenType functions, unhinted, at the font's units per em);
// rasterizing through FreeType. Measuring for Galley and painting both
// use font_shape, so layout and pixels agree exactly.
//
// A Galley font handle is a "fontset": the faces of the families named in
// font-family that exist, in order, for one weight and style. A code point
// that none of them has falls back to fontconfig's best face for it.
//
// Advances are HarfBuzz's, unhinted and fractional (with kerning), as
// Chromium's with subpixel positioning; glyphs are rendered at
// quarter-pixel offsets. The scale is kept in the measuring cache's key
// so a host may snap per scale later without stale widths.
#include "gb.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_TRUETYPE_TABLES_H
#include <fontconfig/fontconfig.h>
#include <hb.h>
#include <hb-ot.h>
#include <hb-ft.h>

typedef struct {
    char    *path;
    int      index;
    int      weight;       // CSS weight of the face as found, or the variation set
    int      boldify, slant;   // synthetic bold and oblique
    int      wvar;         // variable weight set (0: none)
    FT_Face  ft;
    hb_font_t *hb;
    float    upem;
    float    asc, desc, gap;   // per em, from hhea (or OS/2)
    char     name[96];
} gb_face;

#define GB_SETFACES 16
typedef struct {
    int32_t faces[GB_SETFACES]; int nfaces;
    // a web face's unicode-range (lo, hi pairs), or none: every code point
    uint32_t const *rng[GB_SETFACES]; int nrng[GB_SETFACES];
    int     weight, italic;
    float   stretch;
} gb_fontset;

// An @font-face the pages declared: the font file is fetched when a
// request first names its family, and kept for the process.
typedef struct {
    char    *family, *url;
    int      wlo, whi, style;   // weight range; 0 normal, 1 italic, 2 oblique
    uint32_t *range; int nrange;
    int      state;             // 0 not loaded, 1 loaded, -1 failed
    char    *data; ptrdiff_t len;
} gb_webface;

static pthread_mutex_t F_lock = PTHREAD_MUTEX_INITIALIZER;
static FT_Library F_ft;
static gb_face   *F_faces;  static int F_nfaces, F_capfaces;
static gb_fontset *F_sets;  static int F_nsets, F_capsets;
static gb_webface *F_web;   static int F_nweb, F_capweb;
static pthread_mutex_t F_webload = PTHREAD_MUTEX_INITIALIZER;   // one web font fetch at a time

void font_lock(void)   { pthread_mutex_lock(&F_lock); }
void font_unlock(void) { pthread_mutex_unlock(&F_lock); }

// ------------------------------------------------------------ hash tables

// Open addressing, keys are 64-bit hashes (0 is empty).
typedef struct { uint64_t *keys; int32_t *vals; float *fvals; int64_t n, cap; } gb_map;

static int64_t map_find(gb_map *m, uint64_t k)
{
    if (!m->cap) return -1;
    if (!k) k = 1;
    for (int64_t i = (int64_t)(k & (uint64_t)(m->cap - 1));; i = (i + 1) & (m->cap - 1)) {
        if (m->keys[i] == k) return i;
        if (!m->keys[i]) return -1;
    }
}

static int64_t map_put(gb_map *m, uint64_t k, int isfloat)
{
    if (!k) k = 1;
    if (2 * (m->n + 1) > m->cap) {
        gb_map o = *m;
        m->cap = o.cap ? o.cap * 2 : 1024;
        m->keys = gb_xalloc(m->cap * (int64_t)sizeof *m->keys);
        if (isfloat) m->fvals = gb_xalloc(m->cap * (int64_t)sizeof *m->fvals);
        else m->vals = gb_xalloc(m->cap * (int64_t)sizeof *m->vals);
        m->n = 0;
        for (int64_t i = 0; i < o.cap; i++) {
            if (!o.keys[i]) continue;
            int64_t j = map_put(m, o.keys[i], isfloat);
            if (isfloat) m->fvals[j] = o.fvals[i]; else m->vals[j] = o.vals[i];
        }
        free(o.keys); free(o.vals); free(o.fvals);
    }
    int64_t i = (int64_t)(k & (uint64_t)(m->cap - 1));
    while (m->keys[i] && m->keys[i] != k) i = (i + 1) & (m->cap - 1);
    if (!m->keys[i]) { m->keys[i] = k; m->n++; }
    return i;
}

static void map_set(gb_map *m, uint64_t k, int32_t v) { int64_t i = map_put(m, k, 0); m->vals[i] = v; }
static void map_setf(gb_map *m, uint64_t k, float v) { int64_t i = map_put(m, k, 1); m->fvals[i] = v; }

static gb_map F_setmap;     // request hash -> fontset
static gb_map F_facemap;    // path/index/synthesis hash -> face
static gb_map F_fallmap;    // code point, weight, italic -> face
static gb_map F_widths;     // text measurements

// ------------------------------------------------------------ faces

static int fc_css_weight(int fcw) { return (int)FcWeightToOpenType(fcw); }

// A face from a file (path), or from a loaded web font (web >= 0, whose
// bytes FreeType reads, WOFF and WOFF2 included; HarfBuzz then reads the
// tables through FreeType).
static int32_t face_open_(char const *path, int web, int index, int weight, int wanted, int italic, int slanted)
{
    // Variable weight: when the face has a wght axis, set it to the request.
    int boldify = 0, slant = italic && !slanted, wvar = 0;
    FT_Face ft;
    // check variation support before keying the face
    if (web >= 0 ? FT_New_Memory_Face(F_ft, (FT_Byte const *)F_web[web].data, (FT_Long)F_web[web].len, index, &ft)
                 : FT_New_Face(F_ft, path, index, &ft)) return -1;
    FT_MM_Var *mm = 0;
    if ((ft->face_flags & FT_FACE_FLAG_MULTIPLE_MASTERS) && !FT_Get_MM_Var(ft, &mm)) {
        for (FT_UInt a = 0; a < mm->num_axis; a++)
            if (mm->axis[a].tag == FT_MAKE_TAG('w','g','h','t')) {
                float lo = mm->axis[a].minimum / 65536.f, hi = mm->axis[a].maximum / 65536.f;
                float w = wanted < lo ? lo : wanted > hi ? hi : wanted;
                wvar = (int)w;
            }
    }
    if (!wvar && wanted >= 600 && weight < 600) boldify = 1;
    if (web >= 0) path = F_web[web].url;
    uint64_t key = gb_hash(path, (ptrdiff_t)strlen(path), (uint64_t)index * 1000003u + (uint64_t)boldify * 7 + (uint64_t)slant * 13 + (uint64_t)wvar * 31);
    int64_t s = map_find(&F_facemap, key);
    if (s >= 0) { if (mm) FT_Done_MM_Var(F_ft, mm); FT_Done_Face(ft); return F_facemap.vals[s]; }
    if (F_nfaces == F_capfaces) {
        F_capfaces = F_capfaces ? 2 * F_capfaces : 64;
        F_faces = realloc(F_faces, (size_t)F_capfaces * sizeof *F_faces);
    }
    gb_face *f = &F_faces[F_nfaces];
    memset(f, 0, sizeof *f);
    f->path = gb_strdup(path);
    f->index = index;
    f->weight = wvar ? wvar : weight;
    f->boldify = boldify;
    f->slant = slant;
    f->wvar = wvar;
    f->ft = ft;
    hb_face_t *hf;
    if (web >= 0) hf = hb_ft_face_create_referenced(ft);
    else {
        hb_blob_t *blob = hb_blob_create_from_file_or_fail(path);
        if (!blob) { FT_Done_Face(ft); if (mm) FT_Done_MM_Var(F_ft, mm); return -1; }
        hf = hb_face_create(blob, (unsigned)(index & 0xffff));
        hb_blob_destroy(blob);
    }
    f->hb = hb_font_create(hf);
    f->upem = (float)hb_face_get_upem(hf);
    hb_face_destroy(hf);
    hb_font_set_scale(f->hb, (int)f->upem, (int)f->upem);
    if (index >> 16) hb_font_set_var_named_instance(f->hb, (unsigned)(index >> 16) - 1);
    if (wvar && mm) {
        hb_variation_t v = { HB_TAG('w','g','h','t'), (float)wvar };
        hb_font_set_variations(f->hb, &v, 1);
        FT_Fixed *co = calloc(mm->num_axis, sizeof *co);
        FT_Get_Var_Design_Coordinates(ft, mm->num_axis, co);
        for (FT_UInt a = 0; a < mm->num_axis; a++)
            if (mm->axis[a].tag == FT_MAKE_TAG('w','g','h','t')) co[a] = (FT_Fixed)wvar * 65536;
        FT_Set_Var_Design_Coordinates(ft, mm->num_axis, co);
        free(co);
    }
    if (mm) FT_Done_MM_Var(F_ft, mm);
    float u = ft->units_per_EM ? (float)ft->units_per_EM : f->upem;
    if (!(ft->face_flags & FT_FACE_FLAG_SCALABLE) && ft->num_fixed_sizes) {
        // bitmap-only (color emoji): metrics from the strike
        FT_Select_Size(ft, 0);
        float px = ft->size->metrics.y_ppem ? (float)ft->size->metrics.y_ppem : 1;
        f->asc = ft->size->metrics.ascender / 64.f / px;
        f->desc = -ft->size->metrics.descender / 64.f / px;
        f->gap = ft->size->metrics.height / 64.f / px - f->asc - f->desc;
    } else {
        f->asc = ft->ascender / u;
        f->desc = -ft->descender / u;
        f->gap = (ft->height - ft->ascender + ft->descender) / u;
        TT_OS2 *os2 = FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
        if (os2 && (os2->fsSelection & (1 << 7))) {   // USE_TYPO_METRICS
            f->asc = os2->sTypoAscender / u;
            f->desc = -os2->sTypoDescender / u;
            f->gap = os2->sTypoLineGap / u;
        }
        if (f->gap < 0) f->gap = 0;
    }
    snprintf(f->name, sizeof f->name, "%s%s%s%s", ft->family_name ? ft->family_name : "?",
             ft->style_name ? " " : "", ft->style_name ? ft->style_name : "",
             boldify ? " +bold" : slant ? " +oblique" : "");
    int32_t id = F_nfaces++;
    map_set(&F_facemap, key, id);
    return id;
}

static int32_t face_open(char const *path, int index, int weight, int wanted, int italic, int slanted)
{
    return face_open_(path, -1, index, weight, wanted, italic, slanted);
}

// Match one family through fontconfig. Returns a face, or -1 when the
// family does not exist (fontconfig substituted something unrelated).
static int32_t match_family(char const *fam, int generic, int weight, int italic, float stretch, uint32_t cp)
{
    FcPattern *p = FcPatternCreate();
    if (fam) FcPatternAddString(p, FC_FAMILY, (FcChar8 const *)fam);
    FcPatternAddInteger(p, FC_WEIGHT, FcWeightFromOpenType(weight));
    FcPatternAddInteger(p, FC_SLANT, italic == 1 ? FC_SLANT_ITALIC : italic == 2 ? FC_SLANT_OBLIQUE : FC_SLANT_ROMAN);
    FcPatternAddInteger(p, FC_WIDTH, (int)stretch);
    if (cp) {
        FcCharSet *cs = FcCharSetCreate();
        FcCharSetAddChar(cs, cp);
        FcPatternAddCharSet(p, FC_CHARSET, cs);
        FcCharSetDestroy(cs);
    }
    FcConfigSubstitute(0, p, FcMatchPattern);
    FcDefaultSubstitute(p);
    FcResult r;
    FcPattern *m = FcFontMatch(0, p, &r);
    int32_t id = -1;
    if (m) {
        FcChar8 *file = 0, *got = 0;
        int index = 0, w = FC_WEIGHT_REGULAR, sl = FC_SLANT_ROMAN;
        FcPatternGetString(m, FC_FILE, 0, &file);
        FcPatternGetInteger(m, FC_INDEX, 0, &index);
        FcPatternGetInteger(m, FC_WEIGHT, 0, &w);
        FcPatternGetInteger(m, FC_SLANT, 0, &sl);
        int ok = generic || cp;
        if (!ok && fam) {
            // the family itself, or a metric-compatible replacement, the
            // only substitutes Chromium accepts (FontConfig's
            // IsMetricCompatibleReplacement); anything else falls through
            // to the next family and in the end to the default font
            // (Skia's metric-compatible classes; Helvetica, Times and
            // Courier get there through Blink's alternate names)
            static char const *const alias[][2] = {
                {"arial", "liberation sans"}, {"arial", "arimo"}, {"times new roman", "liberation serif"},
                {"times new roman", "tinos"}, {"courier new", "liberation mono"}, {"courier new", "cousine"},
                {"georgia", "gelasio"}, {"calibri", "carlito"}, {"cambria", "caladea"}, {0, 0} };
            for (int k = 0; FcPatternGetString(m, FC_FAMILY, k, &got) == FcResultMatch; k++) {
                if (!strcasecmp((char const *)got, fam)) ok = 1;
                for (int a = 0; !ok && alias[a][0]; a++)
                    if (!strcasecmp(fam, alias[a][0]) && !strcasecmp((char const *)got, alias[a][1])) ok = 1;
            }
        }
        if (ok && file) {
            if (cp) {
                // fontconfig may still return a face without the code point
                FcCharSet *cs = 0;
                if (FcPatternGetCharSet(m, FC_CHARSET, 0, &cs) == FcResultMatch && !FcCharSetHasChar(cs, cp)) file = 0;
            }
            if (file) id = face_open((char const *)file, index, fc_css_weight(w), weight, italic != 0, sl != FC_SLANT_ROMAN);
        }
        FcPatternDestroy(m);
    }
    FcPatternDestroy(p);
    return id;
}

static char const *generic_family(gal_str f, int *generic)
{
    static struct { char const *css, *fc; } const g[] = {
        {"serif", "Times New Roman"}, {"sans-serif", "Arial"}, {"monospace", "monospace"},
        {"system-ui", "sans-serif"}, {"ui-sans-serif", "sans-serif"}, {"ui-serif", "serif"},
        {"ui-monospace", "monospace"}, {"cursive", "cursive"}, {"fantasy", "fantasy"},
        {"-apple-system", "sans-serif"}, {"blinkmacsystemfont", "sans-serif"}, {"emoji", "Noto Color Emoji"},
    };
    for (size_t i = 0; i < sizeof g / sizeof g[0]; i++)
        if ((ptrdiff_t)strlen(g[i].css) == f.len && !strncasecmp(f.data, g[i].css, (size_t)f.len)) {
            *generic = 1;
            return g[i].fc;
        }
    *generic = 0;
    return 0;
}

void font_init(void)
{
    FcInit();
    FT_Init_FreeType(&F_ft);
}

// ------------------------------------------------------------ web fonts

int32_t font_web_add(gal_fontface const *ff, char const *url)
{
    char fam[256];
    snprintf(fam, sizeof fam, "%.*s", (int)ff->family.len, ff->family.data);
    int style = ff->style == GAL_FONTSTYLE_ITALIC ? 1 : ff->style == GAL_FONTSTYLE_OBLIQUE ? 2 : 0;
    int wlo = ff->weight[0] ? ff->weight[0] : 1, whi = ff->weight[1] ? ff->weight[1] : 1000;
    font_lock();
    for (int i = 0; i < F_nweb; i++) {
        gb_webface *w = &F_web[i];
        if (!strcasecmp(w->family, fam) && !strcmp(w->url, url) && w->wlo == wlo && w->whi == whi &&
            w->style == style && w->nrange == ff->nrange &&
            (!ff->nrange || !memcmp(w->range, ff->range, (size_t)ff->nrange * 2 * sizeof *ff->range))) {
            font_unlock();
            return i;
        }
    }
    if (F_nweb == F_capweb) {
        F_capweb = F_capweb ? 2 * F_capweb : 32;
        F_web = realloc(F_web, (size_t)F_capweb * sizeof *F_web);
    }
    gb_webface *w = &F_web[F_nweb];
    memset(w, 0, sizeof *w);
    w->family = gb_strdup(fam);
    w->url = gb_strdup(url);
    w->wlo = wlo; w->whi = whi; w->style = style;
    if (ff->nrange) {
        w->range = malloc((size_t)ff->nrange * 2 * sizeof *w->range);
        memcpy(w->range, ff->range, (size_t)ff->nrange * 2 * sizeof *w->range);
        w->nrange = ff->nrange;
    }
    int32_t id = F_nweb++;
    font_unlock();
    return id;
}

// Fetch the faces of a family the page declared that are not loaded yet,
// in parallel. Not under the font lock: other threads go on measuring.
static void web_load(gal_str fam, int32_t const *web, int nweb, int canfetch)
{
    if (!canfetch) return;
    pthread_mutex_lock(&F_webload);
    char const *urls[64]; int n = 0;
    font_lock();
    for (int i = 0; i < nweb && n < 64; i++) {
        gb_webface *w = &F_web[web[i]];
        if (w->state || (ptrdiff_t)strlen(w->family) != fam.len || strncasecmp(w->family, fam.data, (size_t)fam.len)) continue;
        int dup = 0;
        for (int k = 0; k < n; k++) dup |= !strcmp(urls[k], w->url);
        if (!dup) urls[n++] = w->url;
    }
    font_unlock();
    if (n) {
        gb_fetch *out = gb_xalloc((ptrdiff_t)n * (ptrdiff_t)sizeof *out);
        net_get_many(urls, n, out, 32 << 20);
        font_lock();
        for (int k = 0; k < n; k++) {
            int ok = out[k].status >= 200 && out[k].status < 300 && out[k].body.len > 12;
            // every entry with this URL shares the bytes
            for (int i = 0; i < F_nweb; i++) {
                gb_webface *w = &F_web[i];
                if (w->state || strcmp(w->url, urls[k])) continue;
                if (ok) {
                    FT_Face t;
                    ok = !FT_New_Memory_Face(F_ft, (FT_Byte const *)out[k].body.data, (FT_Long)out[k].body.len, 0, &t);
                    if (ok) FT_Done_Face(t);
                }
                if (ok) {
                    w->data = malloc((size_t)out[k].body.len);
                    memcpy(w->data, out[k].body.data, (size_t)out[k].body.len);
                    w->len = out[k].body.len;
                }
                w->state = ok ? 1 : -1;
            }
            net_free(&out[k]);
        }
        font_unlock();
        free(out);
    }
    pthread_mutex_unlock(&F_webload);
}

// How well a declared weight range serves a wanted weight (CSS Fonts 4
// font matching): lower is better.
static int weight_cost(int lo, int hi, int want)
{
    if (want >= lo && want <= hi) return 0;
    int d = want < lo ? lo - want : want - hi;
    int up = want < lo;   // the face is heavier
    if (want >= 400 && want <= 500) {
        if (up && lo <= 500) return d;              // up to 500 first
        if (!up) return 1000 + d;                   // then lighter
        return 2000 + d;                            // then heavier
    }
    if (want < 400) return up ? 1000 + d : d;
    return up ? d : 1000 + d;
}

// Add the faces of a declared family to a set: the best weight and style
// (with every face sharing them, each with its unicode-range). Returns
// 1 when the family is a web family, loaded or not.
static int web_family(gb_fontset *set, gal_str fam, int32_t const *web, int nweb, int weight, int italic)
{
    int best = -1, bestcost = 1 << 30, any = 0;
    for (int i = 0; i < nweb; i++) {
        gb_webface *w = &F_web[web[i]];
        if ((ptrdiff_t)strlen(w->family) != fam.len || strncasecmp(w->family, fam.data, (size_t)fam.len)) continue;
        any = 1;
        if (w->state != 1) continue;
        // style first: italic wants italic, then oblique, then normal
        int sc = italic ? (w->style == italic ? 0 : w->style ? 1 : 2) : (w->style ? 2 : 0);
        int cost = sc * 4000 + weight_cost(w->wlo, w->whi, weight);
        if (cost < bestcost) { bestcost = cost; best = web[i]; }
    }
    if (best < 0) return any;
    gb_webface *b = &F_web[best];
    for (int i = 0; i < nweb && set->nfaces < GB_SETFACES; i++) {
        gb_webface *w = &F_web[web[i]];
        if (w->state != 1 || strcasecmp(w->family, b->family) || w->wlo != b->wlo || w->whi != b->whi || w->style != b->style) continue;
        int fw = weight < w->wlo ? w->wlo : weight > w->whi ? w->whi : weight;
        int32_t f = face_open_(0, web[i], 0, fw, weight, italic != 0, w->style != 0);
        if (f < 0) continue;
        int dup = 0;
        for (int k = 0; k < set->nfaces; k++) dup |= set->faces[k] == f && set->rng[k] == w->range;
        if (dup) continue;
        set->rng[set->nfaces] = w->range;
        set->nrng[set->nfaces] = w->nrange;
        set->faces[set->nfaces++] = f;
    }
    return 1;
}

int32_t font_match(void *ctx, gal_fontreq const *q)
{
    (void)ctx;
    return font_match_web(q, 0, 0, 0, 0);
}

int32_t font_match_web(gal_fontreq const *q, int32_t const *web, int nweb, uint64_t webhash, int canfetch)
{
    uint64_t h = (uint64_t)q->weight * 31 + (uint64_t)q->style * 7 + (uint64_t)(q->stretch * 10);
    for (int i = 0; i < q->nfamilies; i++) h = gb_hash(q->families[i].data, q->families[i].len, h + 1);
    // the same names mean other faces on a page that declares web fonts
    int isweb = 0;
    if (nweb) {
        font_lock();
        for (int i = 0; i < q->nfamilies && !isweb; i++)
            for (int k = 0; k < nweb && !isweb; k++) {
                gb_webface *w = &F_web[web[k]];
                isweb = (ptrdiff_t)strlen(w->family) == q->families[i].len &&
                        !strncasecmp(w->family, q->families[i].data, (size_t)q->families[i].len);
            }
        font_unlock();
        if (isweb) {
            h ^= webhash * 0x9e3779b97f4a7c15u;
            for (int i = 0; i < q->nfamilies; i++) web_load(q->families[i], web, nweb, canfetch);
        }
    }
    font_lock();
    int64_t s = map_find(&F_setmap, h);
    if (s >= 0) { int32_t r = F_setmap.vals[s]; font_unlock(); return r; }
    gb_fontset set;
    memset(&set, 0, sizeof set);
    set.weight = q->weight; set.italic = q->style; set.stretch = q->stretch;
    for (int i = 0; i < q->nfamilies && set.nfaces < GB_SETFACES; i++) {
        int generic = 0;
        char const *fc = generic_family(q->families[i], &generic);
        if (!generic && isweb && web_family(&set, q->families[i], web, nweb, q->weight, q->style)) continue;
        char name[256];
        if (!fc) {
            snprintf(name, sizeof name, "%.*s", (int)q->families[i].len, q->families[i].data);
            fc = name;
        }
        int32_t f = match_family(fc, generic, q->weight, q->style, q->stretch, 0);
        if (f < 0 && !generic && fc) {
            // Blink's AlternateFamilyName: Helvetica and Arial, Times and
            // Times New Roman, Courier and Courier New stand for each other
            static char const *const alt[][2] = { {"helvetica", "Arial"}, {"arial", "Helvetica"},
                {"times", "Times New Roman"}, {"times new roman", "Times"}, {"courier", "Courier New"},
                {"courier new", "Courier"} };
            for (size_t a = 0; a < sizeof alt / sizeof alt[0] && f < 0; a++)
                if (!strcasecmp(fc, alt[a][0])) f = match_family(alt[a][1], 0, q->weight, q->style, q->stretch, 0);
        }
        if (f < 0) continue;
        int dup = 0;
        for (int k = 0; k < set.nfaces; k++) dup |= set.faces[k] == f && !set.rng[k];
        if (!dup) set.faces[set.nfaces++] = f;
    }
    if (!set.nfaces) {
        int32_t f = match_family("Times New Roman", 1, q->weight, q->style, q->stretch, 0);
        if (f < 0) f = match_family(0, 1, q->weight, q->style, q->stretch, 0);
        if (f >= 0) set.faces[set.nfaces++] = f;
    }
    if (F_nsets == F_capsets) {
        F_capsets = F_capsets ? 2 * F_capsets : 64;
        F_sets = realloc(F_sets, (size_t)F_capsets * sizeof *F_sets);
    }
    int32_t id = F_nsets++;
    F_sets[id] = set;
    map_set(&F_setmap, h, id);
    font_unlock();
    return id;
}

// Whether slot k of a set serves a code point: within its unicode-range
// and in the face.
static int slot_has(gb_fontset const *s, int k, uint32_t cp);

// The set's primary face (for metrics): the first whose range has a space.
static int32_t set_primary(gb_fontset const *s)
{
    for (int k = 0; k < s->nfaces; k++) {
        if (!s->rng[k]) return s->faces[k];
        for (int r = 0; r < s->nrng[k]; r++) if (s->rng[k][2 * r] <= 0x20 && 0x20 <= s->rng[k][2 * r + 1]) return s->faces[k];
    }
    return s->nfaces ? s->faces[0] : -1;
}

static gb_fontset *getset(int32_t font)
{
    if (font < 0 || font >= F_nsets) {
        if (!F_nsets) {   // no request seen yet: a default
            font_unlock();
            gal_str fam = GAL_S("serif");
            gal_fontreq q = {&fam, 1, 400, 0, 100};
            font_match(0, &q);
            font_lock();
        }
        return &F_sets[0];
    }
    return &F_sets[font];
}

int32_t font_primary(int32_t font)
{
    font_lock();
    int32_t f = set_primary(getset(font));
    font_unlock();
    return f;
}

char const *font_facename(int32_t face)
{
    return face >= 0 && face < F_nfaces ? F_faces[face].name : "?";
}

void font_metrics(void *ctx, int32_t font, float size, gal_metrics *m)
{
    (void)ctx;
    font_lock();
    gb_fontset *s = getset(font);
    memset(m, 0, sizeof *m);
    if (!s->nfaces) { m->ascent = .8f * size; m->descent = .2f * size; font_unlock(); return; }
    gb_face *f = &F_faces[set_primary(s)];
    // Chromium rounds ascent, descent and line gap to whole pixels.
    m->ascent = roundf(f->asc * size);
    m->descent = roundf(f->desc * size);
    m->linegap = roundf(f->gap * size);
    FT_Face ft = f->ft;
    float u = ft->units_per_EM ? (float)ft->units_per_EM : f->upem;
    TT_OS2 *os2 = FT_Get_Sfnt_Table(ft, FT_SFNT_OS2);
    hb_position_t adv;
    hb_codepoint_t g;
    m->xheight = os2 && os2->version >= 2 && os2->sxHeight ? os2->sxHeight / u * size : .5f * size;
    m->capheight = os2 && os2->version >= 2 && os2->sCapHeight ? os2->sCapHeight / u * size : .7f * size;
    m->zero = hb_font_get_nominal_glyph(f->hb, '0', &g) ? (adv = hb_font_get_glyph_h_advance(f->hb, g), adv / f->upem * size) : .5f * size;
    m->ideo = hb_font_get_nominal_glyph(f->hb, 0x6c34, &g) ? hb_font_get_glyph_h_advance(f->hb, g) / f->upem * size : size;
    m->underline = ft->underline_position ? -ft->underline_position / u * size : .1f * size;
    // text field sizes, as Chromium takes them (SimpleFontData rounds
    // both): OS/2 xAvgCharWidth, and the font's bounding box width (Skia's
    // fXMax - fXMin) as the widest glyph
    if (os2 && os2->xAvgCharWidth > 0) {
        m->avgchar = roundf(os2->xAvgCharWidth / u * size);
        m->maxchar = roundf((float)(ft->bbox.xMax - ft->bbox.xMin) / u * size);
    }
    font_unlock();
}

// ------------------------------------------------------------ shaping

static uint32_t utf8_next(char const *s, ptrdiff_t n, ptrdiff_t *i)
{
    uint8_t c = (uint8_t)s[*i];
    uint32_t cp; int k;
    if (c < 0x80) { (*i)++; return c; }
    if (c >= 0xf0) { cp = c & 7; k = 3; } else if (c >= 0xe0) { cp = c & 15; k = 2; } else { cp = c & 31; k = 1; }
    (*i)++;
    while (k-- && *i < n && ((uint8_t)s[*i] & 0xc0) == 0x80) cp = cp << 6 | ((uint8_t)s[(*i)++] & 63);
    return cp;
}

static int has_char(int32_t face, uint32_t cp)
{
    hb_codepoint_t g;
    return hb_font_get_nominal_glyph(F_faces[face].hb, cp, &g);
}

static int slot_has(gb_fontset const *s, int k, uint32_t cp)
{
    if (s->rng[k]) {
        int in = 0;
        for (int r = 0; r < s->nrng[k] && !in; r++) in = s->rng[k][2 * r] <= cp && cp <= s->rng[k][2 * r + 1];
        if (!in) return 0;
    }
    return has_char(s->faces[k], cp);
}

static int32_t fallback(gb_fontset *s, uint32_t cp)
{
    uint64_t key = ((uint64_t)cp << 20) | ((uint64_t)(s->weight >= 600) << 2) | (uint64_t)s->italic;
    int64_t i = map_find(&F_fallmap, key + 1);
    if (i >= 0) return F_fallmap.vals[i];
    int32_t f = match_family(0, 1, s->weight, s->italic, s->stretch, cp);
    map_set(&F_fallmap, key + 1, f);
    return f;
}

static int is_mark(uint32_t cp)
{
    return (cp >= 0x300 && cp < 0x370) || (cp >= 0xfe00 && cp < 0xfe10) || cp == 0x200d ||
           (cp >= 0x1f3fb && cp <= 0x1f3ff) || (cp >= 0xe0100 && cp < 0xe01f0) || (cp >= 0x20d0 && cp < 0x2100);
}

// Shape s into out (cap glyphs); caller holds the lock.
static int32_t shape_locked(int32_t font, float size, float scale, char const *s, ptrdiff_t n,
                            gb_glyph *out, int32_t cap, float *width)
{
    gb_fontset *set = getset(font);
    float pen = 0;   // CSS px
    int32_t ng = 0;
    static __thread hb_buffer_t *buf;
    if (!buf) buf = hb_buffer_create();
    ptrdiff_t i = 0;
    int32_t prevface = set_primary(set);
    while (i < n) {
        // a run of code points sharing a face
        ptrdiff_t start = i;
        int32_t face = -1;
        while (i < n) {
            ptrdiff_t j = i;
            uint32_t cp = utf8_next(s, n, &j);
            int32_t f = -1;
            if (is_mark(cp) && i > start) f = face;
            else {
                for (int k = 0; k < set->nfaces && f < 0; k++) if (slot_has(set, k, cp)) f = set->faces[k];
                if (f < 0 && (cp == ' ' || cp == 0xa0 || cp < 0x20)) f = face >= 0 ? face : prevface;
                if (f < 0) f = fallback(set, cp);
                if (f < 0) f = set->nfaces ? set->faces[0] : -1;
            }
            if (i == start) face = f;
            else if (f != face) break;
            i = j;
        }
        if (face < 0) { pen += size * .5f * (float)(i - start); continue; }
        prevface = face;
        gb_face *F = &F_faces[face];
        hb_buffer_clear_contents(buf);
        hb_buffer_add_utf8(buf, s, (int)n, (unsigned)start, (int)(i - start));
        hb_buffer_guess_segment_properties(buf);
        hb_buffer_set_direction(buf, HB_DIRECTION_LTR);
        hb_shape(F->hb, buf, 0, 0);
        unsigned gn;
        hb_glyph_info_t *gi = hb_buffer_get_glyph_infos(buf, &gn);
        hb_glyph_position_t *gp = hb_buffer_get_glyph_positions(buf, &gn);
        float k = size / F->upem;
        for (unsigned g = 0; g < gn; g++) {
            if (ng < cap) {
                out[ng].face = face;
                out[ng].gid = gi[g].codepoint;
                out[ng].x = pen + gp[g].x_offset * k;
                out[ng].y = -gp[g].y_offset * k;
                out[ng].cluster = (int32_t)gi[g].cluster;
            }
            ng++;
            float a = gp[g].x_advance * k;
            pen += a;
        }
    }
    *width = pen;
    return ng;
}

int32_t font_shape(int32_t font, float size, float scale, char const *s, ptrdiff_t n,
                   gb_glyph *out, int32_t cap, float *width)
{
    font_lock();
    int32_t r = shape_locked(font, size, scale, s, n, out, cap, width);
    font_unlock();
    return r;
}

static float width_locked(int32_t font, float size, float scale, char const *s, ptrdiff_t n)
{
    uint32_t sz; memcpy(&sz, &size, 4);
    uint32_t sc; memcpy(&sc, &scale, 4);
    uint64_t key = gb_hash(s, n, ((uint64_t)(uint32_t)font << 32 | sz) ^ ((uint64_t)sc * 0x9e3779b97f4a7c15u));
    int64_t i = map_find(&F_widths, key);
    if (i >= 0) return F_widths.fvals[i];
    float w;
    shape_locked(font, size, scale, s, n, 0, 0, &w);
    if (F_widths.n > 4000000) {   // bound the cache
        free(F_widths.keys); free(F_widths.fvals);
        memset(&F_widths, 0, sizeof F_widths);
    }
    map_setf(&F_widths, key, w);
    return w;
}

float font_width(int32_t font, float size, float scale, char const *s, ptrdiff_t n)
{
    font_lock();
    float w = width_locked(font, size, scale, s, n);
    font_unlock();
    return w;
}

// Each measuring thread keeps its own cache of widths, so Galley's
// workers take the shared lock only for text they have not seen.
static pthread_key_t F_tlskey;
static pthread_once_t F_tlsonce = PTHREAD_ONCE_INIT;
static void tls_free(void *p) { gb_map *m = p; free(m->keys); free(m->fvals); free(m); }
static void tls_init(void) { pthread_key_create(&F_tlskey, tls_free); }

void font_measure(void *ctx, int32_t font, float size, gal_str const *runs, int32_t n, float *w)
{
    float scale = ctx ? *(float const *)ctx : 1;
    pthread_once(&F_tlsonce, tls_init);
    gb_map *m = pthread_getspecific(F_tlskey);
    if (!m) { m = gb_xalloc((ptrdiff_t)sizeof *m); pthread_setspecific(F_tlskey, m); }
    uint32_t sz, sc;
    memcpy(&sz, &size, 4);
    memcpy(&sc, &scale, 4);
    int locked = 0;
    for (int32_t i = 0; i < n; i++) {
        uint64_t key = gb_hash(runs[i].data, runs[i].len, ((uint64_t)(uint32_t)font << 32 | sz) ^ ((uint64_t)sc * 0x9e3779b97f4a7c15u));
        int64_t k = map_find(m, key);
        if (k >= 0) { w[i] = m->fvals[k]; continue; }
        if (!locked) { font_lock(); locked = 1; }
        w[i] = width_locked(font, size, scale, runs[i].data, runs[i].len);
        if (m->n > 1000000) { free(m->keys); free(m->fvals); memset(m, 0, sizeof *m); }
        map_setf(m, key, w[i]);
    }
    if (locked) font_unlock();
}

// ------------------------------------------------------------ rasterizing

typedef struct { uint64_t key; gb_glyphimg img; } gb_gcache;
static gb_map F_glyphmap;
static gb_glyphimg *F_glyphs; static int32_t F_nglyphs, F_capglyphs;
static ptrdiff_t F_glyphbytes;

static void glyph_flush(void)
{
    for (int32_t i = 0; i < F_nglyphs; i++) free(F_glyphs[i].px);
    F_nglyphs = 0;
    F_glyphbytes = 0;
    free(F_glyphmap.keys); free(F_glyphmap.vals);
    memset(&F_glyphmap, 0, sizeof F_glyphmap);
}

gb_glyphimg const *font_glyph(int32_t face, uint32_t gid, float pxsize, float subx)
{
    if (face < 0 || face >= F_nfaces) return 0;
    int sub = (int)(subx * 4) & 3;
    int psz = (int)(pxsize * 16 + .5f);
    uint64_t key = ((uint64_t)face << 40) ^ ((uint64_t)gid << 12) ^ ((uint64_t)psz << 2) ^ (uint64_t)sub;
    key = gb_hash(&key, 8, 99);
    int64_t s = map_find(&F_glyphmap, key);
    if (s >= 0) return &F_glyphs[F_glyphmap.vals[s]];
    if (F_glyphbytes > (64 << 20)) glyph_flush();
    gb_face *f = &F_faces[face];
    FT_Face ft = f->ft;
    gb_glyphimg img = {0};
    int bitmapfont = !(ft->face_flags & FT_FACE_FLAG_SCALABLE) && ft->num_fixed_sizes;
    float bscale = 1;
    if (bitmapfont) {
        FT_Select_Size(ft, 0);
        bscale = pxsize / (float)(ft->available_sizes[0].y_ppem / 64.f);
        FT_Set_Transform(ft, 0, 0);
        if (FT_Load_Glyph(ft, gid, FT_LOAD_COLOR)) goto store;
    } else {
        FT_Set_Char_Size(ft, 0, (FT_F26Dot6)(pxsize * 64 + .5f), 72, 72);
        FT_Matrix sh = {0x10000, f->slant ? 0x3333 : 0, 0, 0x10000};
        FT_Vector d = {(FT_Pos)(sub * 16), 0};
        FT_Set_Transform(ft, &sh, &d);
        if (FT_Load_Glyph(ft, gid, FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_LIGHT | FT_LOAD_COLOR)) goto store;
        if (f->boldify && ft->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
            FT_Pos st = (FT_Pos)(pxsize * 64 / 24);
            FT_Outline_EmboldenXY(&ft->glyph->outline, st, st);
            FT_Outline_Translate(&ft->glyph->outline, -st / 2, -st / 2);
        }
    }
    if (FT_Render_Glyph(ft->glyph, FT_RENDER_MODE_NORMAL)) goto store;
    {
        FT_Bitmap *bm = &ft->glyph->bitmap;
        if (bm->pixel_mode == FT_PIXEL_MODE_BGRA) {
            // scale the strike to the size, box filter / nearest
            int sw = (int)bm->width, sh2 = (int)bm->rows;
            int w = (int)(sw * bscale + .5f), h = (int)(sh2 * bscale + .5f);
            if (w < 1) w = 1;
            if (h < 1) h = 1;
            img.w = (uint16_t)w; img.h = (uint16_t)h; img.color = 1;
            img.left = (int16_t)(ft->glyph->bitmap_left * bscale);
            img.top = (int16_t)(ft->glyph->bitmap_top * bscale);
            img.px = malloc((size_t)w * h * 4);
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    // average the source pixels covering this one
                    int x0 = (int)(x / bscale), x1 = (int)((x + 1) / bscale), y0 = (int)(y / bscale), y1 = (int)((y + 1) / bscale);
                    if (x1 <= x0) x1 = x0 + 1;
                    if (y1 <= y0) y1 = y0 + 1;
                    if (x1 > sw) x1 = sw;
                    if (y1 > sh2) y1 = sh2;
                    uint32_t acc[4] = {0}, cnt = 0;
                    for (int yy = y0; yy < y1; yy++)
                        for (int xx = x0; xx < x1; xx++) {
                            uint8_t const *p = bm->buffer + yy * bm->pitch + xx * 4;
                            for (int c = 0; c < 4; c++) acc[c] += p[c];
                            cnt++;
                        }
                    for (int c = 0; c < 4; c++) img.px[(y * w + x) * 4 + c] = (uint8_t)(cnt ? acc[c] / cnt : 0);
                }
        } else if (bm->pixel_mode == FT_PIXEL_MODE_GRAY && bm->width && bm->rows) {
            img.w = (uint16_t)bm->width; img.h = (uint16_t)bm->rows;
            img.left = (int16_t)ft->glyph->bitmap_left;
            img.top = (int16_t)ft->glyph->bitmap_top;
            img.px = malloc((size_t)img.w * img.h);
            for (int y = 0; y < img.h; y++) memcpy(img.px + y * img.w, bm->buffer + y * bm->pitch, img.w);
        } else if (bm->pixel_mode == FT_PIXEL_MODE_MONO && bm->width && bm->rows) {
            img.w = (uint16_t)bm->width; img.h = (uint16_t)bm->rows;
            img.left = (int16_t)ft->glyph->bitmap_left;
            img.top = (int16_t)ft->glyph->bitmap_top;
            img.px = malloc((size_t)img.w * img.h);
            for (int y = 0; y < img.h; y++)
                for (int x = 0; x < img.w; x++)
                    img.px[y * img.w + x] = (bm->buffer[y * bm->pitch + x / 8] >> (7 - x % 8)) & 1 ? 255 : 0;
        }
    }
store:
    FT_Set_Transform(ft, 0, 0);
    if (F_nglyphs == F_capglyphs) {
        F_capglyphs = F_capglyphs ? 2 * F_capglyphs : 1024;
        F_glyphs = realloc(F_glyphs, (size_t)F_capglyphs * sizeof *F_glyphs);
    }
    F_glyphs[F_nglyphs] = img;
    F_glyphbytes += (ptrdiff_t)img.w * img.h * (img.color ? 4 : 1) + 64;
    map_set(&F_glyphmap, key, F_nglyphs);
    return &F_glyphs[F_nglyphs++];
}
