// Unlicense (public domain): see LICENSE in the repository root
//
// Image decoding: PNG, JPEG, GIF (first frame), BMP through stb_image,
// WebP through libwebp, SVG through nanosvg (paths, fills, strokes,
// gradients; no text, filters or CSS). An SVG's intrinsic size comes from
// its root element (width, height, viewBox); it is rasterized at the size
// it is drawn. Pixels become premultiplied ARGB.
#include "gb.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <webp/decode.h>
#include <webp/demux.h>

#define STBI_NO_STDIO
#define STBI_NO_SIMD   // plain C: the SSE2 path needs compiler intrinsics
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS (1 << 14)
#define STB_IMAGE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#include "vendor/stb/stb_image.h"
#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include <stdio.h>
#include <math.h>
#include "vendor/nanosvg/nanosvg.h"
#include "vendor/nanosvg/nanosvgrast.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

static float svg_len(char const *s, char const *end, char const *attr)
{
    ptrdiff_t an = (ptrdiff_t)strlen(attr);
    for (char const *p = s; p + an + 2 < end; p++) {
        if (strncmp(p, attr, (size_t)an) || (p > s && p[-1] != ' ' && p[-1] != '\n' && p[-1] != '\t')) continue;
        char const *q = p + an;
        while (q < end && *q == ' ') q++;
        if (*q != '=') continue;
        q++;
        while (q < end && *q == ' ') q++;
        if (*q == '"' || *q == '\'') q++;
        char *e;
        double v = strtod(q, &e);
        if (e == q) return -1;
        if (*e == '%') return -1;
        if (!strncmp(e, "em", 2)) v *= 16;
        else if (!strncmp(e, "ex", 2)) v *= 8;
        else if (!strncmp(e, "pt", 2)) v *= 4.0 / 3;
        else if (!strncmp(e, "pc", 2)) v *= 16;
        else if (!strncmp(e, "in", 2)) v *= 96;
        else if (!strncmp(e, "cm", 2)) v *= 96 / 2.54;
        else if (!strncmp(e, "mm", 2)) v *= 96 / 25.4;
        return (float)v;
    }
    return -1;
}

static int svg_size(char const *d, ptrdiff_t n, gb_image *out)
{
    char const *end = d + n;
    char const *s = 0;
    for (char const *p = d; p + 4 < end; p++) if (!strncmp(p, "<svg", 4)) { s = p; break; }
    if (!s) return 0;
    char const *e = memchr(s, '>', (size_t)(end - s));
    if (!e) return 0;
    float w = svg_len(s, e, "width"), h = svg_len(s, e, "height");
    float vw = -1, vh = -1;
    for (char const *p = s; p + 8 < e; p++)
        if (!strncmp(p, "viewBox", 7)) {
            char const *q = p + 7;
            while (q < e && (*q == ' ' || *q == '=' || *q == '"' || *q == '\'')) q++;
            float v[4]; char *x;
            int k = 0;
            for (; k < 4; k++) { v[k] = strtof(q, &x); if (x == q) break; q = x; while (q < e && (*q == ' ' || *q == ',')) q++; }
            if (k == 4) { vw = v[2]; vh = v[3]; }
            break;
        }
    out->stretch = vw <= 0;
    out->xs = 1;
    if (w <= 0 && h <= 0 && vw > 0) { w = vw; h = vh; }
    else if (w > 0 && h <= 0 && vw > 0) h = w * vh / vw;
    else if (h > 0 && w <= 0 && vh > 0) w = h * vw / vh;
    if (w <= 0 || h <= 0) { w = 300; h = 150; }
    out->w = (int)(w + .5f);
    out->h = (int)(h + .5f);
    out->ok = 1;
    return 1;
}

int image_decode(void const *data, ptrdiff_t len, char const *ctype, gb_image *out)
{
    memset(out, 0, sizeof *out);
    if (!data || len <= 0) return 0;
    uint8_t const *d = data;
    int svg = (ctype && strstr(ctype, "svg")) || (len > 5 && (!memcmp(d, "<svg", 4) || !memcmp(d, "<?xml", 5)));
    if (svg) {
        if (!svg_size(data, len, out)) return 0;
        // nanosvg parses in place, and stretches a viewBox to the size when
        // preserveAspectRatio is absent; SVG's default is xMidYMid meet
        static char const par[] = " preserveAspectRatio=\"xMidYMid meet\"";
        char *copy = malloc((size_t)len + sizeof par);
        if (copy) {
            char const *d = data, *svgtag = 0;
            for (ptrdiff_t i = 0; i + 4 <= len && !svgtag; i++) if (!memcmp(d + i, "<svg", 4)) svgtag = d + i;
            char const *gt = svgtag ? memchr(svgtag, '>', (size_t)(d + len - svgtag)) : 0;
            int add = 0;
            if (gt) {
                add = 1;
                for (char const *q = svgtag; q + 19 <= gt; q++) if (!memcmp(q, "preserveAspectRatio", 19)) add = 0;
            }
            if (add) {
                ptrdiff_t at = svgtag + 4 - d;
                memcpy(copy, d, (size_t)at);
                memcpy(copy + at, par, sizeof par - 1);
                memcpy(copy + at + sizeof par - 1, d + at, (size_t)(len - at));
                copy[len + sizeof par - 1] = 0;
            } else {
                memcpy(copy, data, (size_t)len);
                copy[len] = 0;
            }
            NSVGimage *im = nsvgParse(copy, "px", 96);
            free(copy);
            if (im && im->width > 0 && im->height > 0 && im->shapes) out->svg = im;
            else if (im) nsvgDelete(im);
        }
        return 1;
    }
    int w = 0, h = 0;
    uint8_t *rgba = 0;
    int webp = len > 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4);
    if (webp) {
        rgba = WebPDecodeRGBA(d, (size_t)len, &w, &h);
        if (!rgba) {   // animated: the first frame
            WebPData wd = {d, (size_t)len};
            WebPAnimDecoderOptions o;
            WebPAnimDecoderOptionsInit(&o);
            o.color_mode = MODE_RGBA;
            WebPAnimDecoder *ad = WebPAnimDecoderNew(&wd, &o);
            WebPAnimInfo ai;
            uint8_t *fr;
            int ts;
            if (ad && WebPAnimDecoderGetInfo(ad, &ai) && ai.canvas_width > 0 && ai.canvas_height > 0 &&
                (uint64_t)ai.canvas_width * ai.canvas_height < (1u << 28) && WebPAnimDecoderGetNext(ad, &fr, &ts)) {
                size_t n = (size_t)ai.canvas_width * ai.canvas_height * 4;
                rgba = WebPMalloc(n);
                if (rgba) { memcpy(rgba, fr, n); w = (int)ai.canvas_width; h = (int)ai.canvas_height; }
            }
            if (ad) WebPAnimDecoderDelete(ad);
        }
    }
    else if (len < (1 << 30)) {
        int c;
        rgba = stbi_load_from_memory(d, (int)len, &w, &h, &c, 4);
    }
    if (!rgba || w <= 0 || h <= 0) {
        if (rgba) { if (webp) WebPFree(rgba); else stbi_image_free(rgba); }
        return 0;
    }
    out->w = w; out->h = h; out->ok = 1;
    out->px = malloc((size_t)w * h * 4);
    if (!out->px) { out->ok = 0; if (webp) WebPFree(rgba); else stbi_image_free(rgba); return 0; }
    for (ptrdiff_t i = 0; i < (ptrdiff_t)w * h; i++) {
        uint32_t r = rgba[4 * i], g = rgba[4 * i + 1], b = rgba[4 * i + 2], a = rgba[4 * i + 3];
        r = (r * a + 127) / 255; g = (g * a + 127) / 255; b = (b * a + 127) / 255;
        out->px[i] = a << 24 | r << 16 | g << 8 | b;
    }
    if (webp) WebPFree(rgba); else stbi_image_free(rgba);
    return 1;
}

uint32_t const *image_raster(gb_image *im, int w, int h)
{
    if (!im->svg || w <= 0 || h <= 0 || w > 8192 || h > 8192) return 0;
    if (im->rpx && im->rw == w && im->rh == h) return im->rpx;
    free(im->rpx);
    im->rpx = 0;
    NSVGimage *s = im->svg;
    static NSVGrasterizer *rast;   // painting is on one thread
    if (!rast) rast = nsvgCreateRasterizer();
    uint8_t *rgba = calloc((size_t)w * h, 4);
    if (!rgba || !rast) { free(rgba); return 0; }
    // preserveAspectRatio xMidYMid meet; without a viewBox the picture is
    // scaled to the box on each axis, as browsers do: x is stretched in
    // the paths themselves (nanosvg scales uniformly)
    if (im->stretch && s->width > 0 && s->height > 0) {
        float r = ((float)w / s->width) / ((float)h / s->height), f = r / im->xs;
        if (fabsf(f - 1) > 1e-4f) {
            for (NSVGshape *sh = s->shapes; sh; sh = sh->next) {
                for (NSVGpath *pa = sh->paths; pa; pa = pa->next) {
                    for (int i = 0; i < pa->npts; i++) pa->pts[2 * i] *= f;
                    pa->bounds[0] *= f; pa->bounds[2] *= f;
                }
                sh->bounds[0] *= f; sh->bounds[2] *= f;
            }
            im->xs = r;
        }
    }
    float k = fminf((float)w / (s->width * (im->stretch ? im->xs : 1)), (float)h / s->height);
    float tx = ((float)w - s->width * (im->stretch ? im->xs : 1) * k) / 2, ty = ((float)h - s->height * k) / 2;
    nsvgRasterize(rast, s, tx, ty, k, rgba, w, h, w * 4);
    im->rpx = malloc((size_t)w * h * 4);
    if (im->rpx) {
        for (ptrdiff_t i = 0; i < (ptrdiff_t)w * h; i++) {
            uint32_t r = rgba[4 * i], g = rgba[4 * i + 1], b = rgba[4 * i + 2], a = rgba[4 * i + 3];
            r = (r * a + 127) / 255; g = (g * a + 127) / 255; b = (b * a + 127) / 255;
            im->rpx[i] = a << 24 | r << 16 | g << 8 | b;
        }
        im->rw = w; im->rh = h;
    }
    free(rgba);
    return im->rpx;
}

void image_free(gb_image *im)
{
    if (im->svg) nsvgDelete(im->svg);
    free(im->rpx);
    free(im->px);
    memset(im, 0, sizeof *im);
}
