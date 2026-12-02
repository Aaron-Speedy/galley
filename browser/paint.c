// Unlicense (public domain): see LICENSE in the repository root
//
// The painter: a small rasterizer over 0xAARRGGBB pixels (antialiased
// rectangles, rounded rectangles, border rings, gradients, blurred
// shadows, scaled images, glyph masks), and the page painter, which walks
// Galley's box tree in CSS painting order (stacking contexts by z-index,
// then backgrounds, floats, inline content and positioned boxes, as
// CSS 2 Appendix E describes, simplified) and draws each box.
//
// Coordinates: Galley's are CSS px on the page; the canvas is device
// px. device = (page - scroll) * scale + viewport origin. Boxes inside
// position: fixed ignore the scroll.
#include "gb.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO_DISABLED
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "vendor/stb/stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

// Mask painting: images and gradients are drawn as white with their
// alpha, so the canvas ends up holding the mask's alpha in every channel.
static int alpha_mode;

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float minf(float a, float b) { return a < b ? a : b; }
static float maxf(float a, float b) { return a > b ? a : b; }

// ------------------------------------------------------------ pixels

uint32_t pt_color(gal_color c, float opacity)
{
    int r = (int)(clampf(c.r, 0, 1) * 255 + .5f), g = (int)(clampf(c.g, 0, 1) * 255 + .5f);
    int b = (int)(clampf(c.b, 0, 1) * 255 + .5f), a = (int)(clampf(c.a * opacity, 0, 1) * 255 + .5f);
    return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

// Blend a straight-alpha color at coverage cov (0..256).
static inline void blend(uint32_t *d, uint32_t c, int cov)
{
    int a = (int)((c >> 24) * (uint32_t)cov) >> 8;
    if (a <= 0) return;
    if (a >= 255) { *d = c | 0xff000000u; return; }
    uint32_t x = *d;
    int ia = 255 - a;
    int r = ((int)(c >> 16 & 255) * a + (int)(x >> 16 & 255) * ia + 127) / 255;
    int g = ((int)(c >> 8 & 255) * a + (int)(x >> 8 & 255) * ia + 127) / 255;
    int b = ((int)(c & 255) * a + (int)(x & 255) * ia + 127) / 255;
    *d = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

// Blend a premultiplied ARGB pixel scaled by alpha (0..256).
static inline void blend_pm(uint32_t *d, uint32_t s, int alpha)
{
    if (alpha_mode) { uint32_t a = s >> 24; s = a << 24 | a << 16 | a << 8 | a; }
    uint32_t sa = (s >> 24) * (uint32_t)alpha >> 8;
    if (!sa) return;
    uint32_t sr = (s >> 16 & 255) * (uint32_t)alpha >> 8, sg = (s >> 8 & 255) * (uint32_t)alpha >> 8, sb = (s & 255) * (uint32_t)alpha >> 8;
    uint32_t x = *d, ia = 255 - sa;
    uint32_t r = sr + ((x >> 16 & 255) * ia + 127) / 255;
    uint32_t g = sg + ((x >> 8 & 255) * ia + 127) / 255;
    uint32_t b = sb + ((x & 255) * ia + 127) / 255;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    *d = 0xff000000u | r << 16 | g << 8 | b;
}

void pt_clip(gb_canvas *c, int x0, int y0, int x1, int y1)
{
    if (x0 > c->cx0) c->cx0 = x0;
    if (y0 > c->cy0) c->cy0 = y0;
    if (x1 < c->cx1) c->cx1 = x1;
    if (y1 < c->cy1) c->cy1 = y1;
}

void pt_noclip(gb_canvas *c) { c->cx0 = 0; c->cy0 = 0; c->cx1 = c->w; c->cy1 = c->h; }

void pt_fill(gb_canvas *c, uint32_t argb)
{
    for (int y = c->cy0; y < c->cy1; y++)
        for (int x = c->cx0; x < c->cx1; x++) c->px[(ptrdiff_t)y * c->stride + x] = argb | 0xff000000u;
}

// The integer span [*a, *b) of pixels touched by [x0, x1), clipped.
static int span(float x0, float x1, int lo, int hi, int *a, int *b)
{
    float f0 = floorf(x0), f1 = ceilf(x1);
    *a = f0 < lo ? lo : f0 > hi ? hi : (int)f0;
    *b = f1 > hi ? hi : f1 < lo ? lo : (int)f1;
    return *a < *b;
}

static inline float cover1(int p, float a, float b) { return clampf(minf((float)p + 1, b) - maxf((float)p, a), 0, 1); }

void pt_rect(gb_canvas *c, float x0, float y0, float x1, float y1, uint32_t argb)
{
    if (!(argb >> 24) || x1 <= x0 || y1 <= y0) return;
    int ax, bx, ay, by;
    if (!span(x0, x1, c->cx0, c->cx1, &ax, &bx) || !span(y0, y1, c->cy0, c->cy1, &ay, &by)) return;
    int opaque = (argb >> 24) == 255;
    // the pixels fully inside: [ix0, ix1)
    int ix0 = (int)ceilf(x0), ix1 = (int)floorf(x1);
    if (ix0 < ax) ix0 = ax;
    if (ix1 > bx) ix1 = bx;
    for (int y = ay; y < by; y++) {
        float cy = cover1(y, y0, y1);
        uint32_t *row = c->px + (ptrdiff_t)y * c->stride;
        if (opaque && cy >= 1 && ix0 < ix1) {
            for (int x = ax; x < ix0; x++) blend(row + x, argb, (int)(cover1(x, x0, x1) * 256 + .5f));
            for (int x = ix0; x < ix1; x++) row[x] = argb;
            for (int x = ix1 < ix0 ? ix0 : ix1; x < bx; x++) blend(row + x, argb, (int)(cover1(x, x0, x1) * 256 + .5f));
            continue;
        }
        for (int x = ax; x < bx; x++) {
            float cv = cy * ((x >= ix0 && x < ix1) ? 1 : cover1(x, x0, x1));
            blend(row + x, argb, (int)(cv * 256 + .5f));
        }
    }
}

void pt_frame(gb_canvas *c, float x0, float y0, float x1, float y1, float t, uint32_t argb)
{
    pt_rect(c, x0, y0, x1, y0 + t, argb);
    pt_rect(c, x0, y1 - t, x1, y1, argb);
    pt_rect(c, x0, y0 + t, x0 + t, y1 - t, argb);
    pt_rect(c, x1 - t, y0 + t, x1, y1 - t, argb);
}

// A polygon (nonzero winding), antialiased by 4x4 sampling. For icons.
void pt_poly(gb_canvas *c, float const *xy, int n, uint32_t argb)
{
    if (n < 3) return;
    float x0 = xy[0], x1 = xy[0], y0 = xy[1], y1 = xy[1];
    for (int i = 1; i < n; i++) {
        x0 = minf(x0, xy[2 * i]); x1 = maxf(x1, xy[2 * i]);
        y0 = minf(y0, xy[2 * i + 1]); y1 = maxf(y1, xy[2 * i + 1]);
    }
    int ax, bx, ay, by;
    if (!span(x0, x1, c->cx0, c->cx1, &ax, &bx) || !span(y0, y1, c->cy0, c->cy1, &ay, &by)) return;
    for (int y = ay; y < by; y++)
        for (int x = ax; x < bx; x++) {
            int hits = 0;
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) {
                    float px = (float)x + (i + .5f) / 4, py = (float)y + (j + .5f) / 4;
                    int wind = 0;
                    for (int k = 0; k < n; k++) {
                        float ax_ = xy[2 * k], ay_ = xy[2 * k + 1], bx_ = xy[2 * ((k + 1) % n)], by_ = xy[2 * ((k + 1) % n) + 1];
                        if ((ay_ <= py) != (by_ <= py)) {
                            float t = (py - ay_) / (by_ - ay_);
                            if (px < ax_ + t * (bx_ - ax_)) wind += by_ > ay_ ? 1 : -1;
                        }
                    }
                    hits += wind != 0;
                }
            if (hits) blend(c->px + (ptrdiff_t)y * c->stride + x, argb, hits * 16);
        }
}

// Coverage of pixel (x, y) by a rounded rectangle, 0..1.
static float rr_cover(int x, int y, float x0, float y0, float x1, float y1, float const r[4][2])
{
    float cx = cover1(x, x0, x1), cy = cover1(y, y0, y1);
    if (cx <= 0 || cy <= 0) return 0;
    // which corner zone, if any
    int k = -1;
    float ex = 0, ey = 0, rx = 0, ry = 0;
    if (x < x0 + r[0][0] && y < y0 + r[0][1]) { k = 0; rx = r[0][0]; ry = r[0][1]; ex = x0 + rx; ey = y0 + ry; }
    else if (x + 1 > x1 - r[1][0] && y < y0 + r[1][1]) { k = 1; rx = r[1][0]; ry = r[1][1]; ex = x1 - rx; ey = y0 + ry; }
    else if (x + 1 > x1 - r[2][0] && y + 1 > y1 - r[2][1]) { k = 2; rx = r[2][0]; ry = r[2][1]; ex = x1 - rx; ey = y1 - ry; }
    else if (x < x0 + r[3][0] && y + 1 > y1 - r[3][1]) { k = 3; rx = r[3][0]; ry = r[3][1]; ex = x0 + rx; ey = y1 - ry; }
    if (k < 0 || rx <= 0 || ry <= 0) return cx * cy;
    int n = 0;
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 4; i++) {
            float sx = (float)x + (i + .5f) / 4, sy = (float)y + (j + .5f) / 4;
            if (sx < x0 || sx > x1 || sy < y0 || sy > y1) continue;
            int inzone = (k == 0 && sx < ex && sy < ey) || (k == 1 && sx > ex && sy < ey) ||
                         (k == 2 && sx > ex && sy > ey) || (k == 3 && sx < ex && sy > ey);
            if (inzone) {
                float dx = (sx - ex) / rx, dy = (sy - ey) / ry;
                if (dx * dx + dy * dy > 1) continue;
            }
            n++;
        }
    return n / 16.f;
}

static int has_radius(float const r[4][2])
{
    for (int i = 0; i < 4; i++) if (r[i][0] > 0 && r[i][1] > 0) return 1;
    return 0;
}

void pt_rrect(gb_canvas *c, float x0, float y0, float x1, float y1, float const r[4][2], uint32_t argb)
{
    if (!has_radius(r)) { pt_rect(c, x0, y0, x1, y1, argb); return; }
    if (!(argb >> 24) || x1 <= x0 || y1 <= y0) return;
    int ax, bx, ay, by;
    if (!span(x0, x1, c->cx0, c->cx1, &ax, &bx) || !span(y0, y1, c->cy0, c->cy1, &ay, &by)) return;
    float top = maxf(r[0][1], r[1][1]), bot = maxf(r[2][1], r[3][1]);
    for (int y = ay; y < by; y++) {
        uint32_t *row = c->px + (ptrdiff_t)y * c->stride;
        int plain = y >= y0 + top + 1 && y + 1 <= y1 - bot - 1;
        if (plain) {   // a row clear of the corners: a plain span
            gb_canvas row1 = *c;
            row1.cy0 = y; row1.cy1 = y + 1;
            pt_rect(&row1, x0, y0, x1, y1, argb);
            continue;
        }
        for (int x = ax; x < bx; x++) {
            float cv = plain ? cover1(x, x0, x1) * cover1(y, y0, y1) : rr_cover(x, y, x0, y0, x1, y1, r);
            if (cv > 0) blend(row + x, argb, (int)(cv * 256 + .5f));
        }
    }
}

// Radii shrunk by border widths (the inner edge of a border).
static void inner_radii(float const r[4][2], float const bw[4], float out[4][2])
{
    // corners tl tr br bl; widths top right bottom left
    out[0][0] = maxf(0, r[0][0] - bw[3]); out[0][1] = maxf(0, r[0][1] - bw[0]);
    out[1][0] = maxf(0, r[1][0] - bw[1]); out[1][1] = maxf(0, r[1][1] - bw[0]);
    out[2][0] = maxf(0, r[2][0] - bw[1]); out[2][1] = maxf(0, r[2][1] - bw[2]);
    out[3][0] = maxf(0, r[3][0] - bw[3]); out[3][1] = maxf(0, r[3][1] - bw[2]);
}

// Rounded clipping, by corners: save the four corner squares of a rounded
// rectangle, paint, then mix each corner pixel back toward what was saved
// by how much of it lies outside the curve. Overflow clips with
// border-radius and images with rounded corners use it.
typedef struct {
    float rect[4], r[4][2];
    int   sq[4][4];          // per corner: x0 y0 x1 y1 in canvas px
    uint32_t *save[4];
} rclip;

static void rclip_begin(gb_canvas const *c, float const rect[4], float const r[4][2], rclip *k)
{
    memset(k, 0, sizeof *k);
    memcpy(k->rect, rect, sizeof k->rect);
    memcpy(k->r, r, sizeof k->r);
    for (int i = 0; i < 4; i++) {
        float rx = r[i][0], ry = r[i][1];
        if (rx <= 0 || ry <= 0) continue;
        float fx0 = i == 0 || i == 3 ? rect[0] : rect[2] - rx, fy0 = i < 2 ? rect[1] : rect[3] - ry;
        int x0 = (int)floorf(fx0), y0 = (int)floorf(fy0), x1 = (int)ceilf(fx0 + rx), y1 = (int)ceilf(fy0 + ry);
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > c->w) x1 = c->w;
        if (y1 > c->h) y1 = c->h;
        if (x1 <= x0 || y1 <= y0) continue;
        k->save[i] = malloc((size_t)(x1 - x0) * (size_t)(y1 - y0) * 4);
        if (!k->save[i]) continue;
        k->sq[i][0] = x0; k->sq[i][1] = y0; k->sq[i][2] = x1; k->sq[i][3] = y1;
        for (int y = y0; y < y1; y++)
            memcpy(k->save[i] + (ptrdiff_t)(y - y0) * (x1 - x0), c->px + (ptrdiff_t)y * c->stride + x0, (size_t)(x1 - x0) * 4);
    }
}

static void rclip_end(gb_canvas *c, rclip *k)
{
    for (int i = 0; i < 4; i++) {
        if (!k->save[i]) continue;
        int x0 = k->sq[i][0], y0 = k->sq[i][1], x1 = k->sq[i][2], y1 = k->sq[i][3];
        for (int y = y0; y < y1; y++) {
            uint32_t *row = c->px + (ptrdiff_t)y * c->stride, *sv = k->save[i] + (ptrdiff_t)(y - y0) * (x1 - x0);
            for (int x = x0; x < x1; x++) {
                float cv = rr_cover(x, y, k->rect[0], k->rect[1], k->rect[2], k->rect[3], k->r);
                if (cv >= 1) continue;
                uint32_t p = row[x], q = sv[x - x0], o = 0;
                int a = (int)(cv * 256 + .5f);
                for (int sh = 0; sh < 32; sh += 8) {
                    int pv = (int)(p >> sh & 255), qv = (int)(q >> sh & 255);
                    o |= (uint32_t)(qv + ((pv - qv) * a >> 8)) << sh;
                }
                row[x] = o;
            }
        }
        free(k->save[i]);
        k->save[i] = 0;
    }
}

// Overflow clips with rounded corners waiting for their stacking context
// to finish painting (their descendants paint in its phases).
static rclip *R_pend; static int R_npend, R_cappend;

// Chromium's darker and lighter shades for 3D border styles: scale the
// color so its brightest channel moves by a third (black becomes grey).
static uint32_t shade(uint32_t c, int lighter)
{
    float r = (float)(c >> 16 & 255), g = (float)(c >> 8 & 255), b = (float)(c & 255);
    float v = maxf(r, maxf(g, b)) / 255;
    if (v <= 0) return (c & 0xff000000u) | (lighter ? 0x545454u : 0x545454u);
    float k = lighter ? minf(1, v + .33f) / v : maxf(0, (v - .33f) / v);
    float R = roundf(clampf(r * k, 0, 255)), G = roundf(clampf(g * k, 0, 255)), B = roundf(clampf(b * k, 0, 255));
    // as Blink: only when the change moves the color toward black (or
    // white) at all; a near-white light edge stays its own color
    float e = lighter ? 255 : 0;
    float dc = (r - e) * (r - e) + (g - e) * (g - e) + (b - e) * (b - e);
    float dn = (r - R) * (r - R) + (g - G) * (g - G) + (b - B) * (b - B);
    if (!(dc > dn)) return c;
    return (c & 0xff000000u) | (uint32_t)R << 16 | (uint32_t)G << 8 | (uint32_t)B;
}

// Borders: the ring between the outer rounded rectangle and the inner one,
// each pixel colored by its nearest side (which splits corners along the
// miter), with dotted, dashed, double and 3D styles.
void pt_border(gb_canvas *c, float x0, float y0, float x1, float y1, float const bw[4],
                      float const r[4][2], uint32_t const col[4], uint8_t const sty[4])
{
    float ir[4][2];
    inner_radii(r, bw, ir);
    float ix0 = x0 + bw[3], iy0 = y0 + bw[0], ix1 = x1 - bw[1], iy1 = y1 - bw[2];
    int ax, bx, ay, by;
    if (!span(x0, x1, c->cx0, c->cx1, &ax, &bx) || !span(y0, y1, c->cy0, c->cy1, &ay, &by)) return;
    int round_ = has_radius(r);
    float topz = maxf(bw[0], maxf(r[0][1], r[1][1])), botz = maxf(bw[2], maxf(r[2][1], r[3][1]));
    float lefz = maxf(bw[3], maxf(r[0][0], r[3][0])), rigz = maxf(bw[1], maxf(r[1][0], r[2][0]));
    for (int y = ay; y < by; y++) {
        uint32_t *row = c->px + (ptrdiff_t)y * c->stride;
        int band = y < y0 + topz + 1 || y + 1 > y1 - botz - 1;
        for (int x = ax; x < bx; x++) {
            if (!band && x > x0 + lefz + 1 && x + 1 < x1 - rigz - 1) { x = (int)(x1 - rigz - 1) - 1; if (x < ax) x = ax; continue; }
            float co, ci;
            if (round_) {
                co = rr_cover(x, y, x0, y0, x1, y1, r);
                ci = ix1 > ix0 && iy1 > iy0 ? rr_cover(x, y, ix0, iy0, ix1, iy1, ir) : 0;
            } else {
                co = cover1(x, x0, x1) * cover1(y, y0, y1);
                ci = ix1 > ix0 && iy1 > iy0 ? cover1(x, ix0, ix1) * cover1(y, iy0, iy1) : 0;
            }
            float cv = co - ci;
            if (cv <= 0.002f) continue;
            float px = (float)x + .5f, py = (float)y + .5f;
            // nearest side, by depth relative to width
            float d[4] = {
                bw[0] > 0 ? (py - y0) / bw[0] : 1e9f, bw[1] > 0 ? (x1 - px) / bw[1] : 1e9f,
                bw[2] > 0 ? (y1 - py) / bw[2] : 1e9f, bw[3] > 0 ? (px - x0) / bw[3] : 1e9f,
            };
            int s = 0;
            for (int k = 1; k < 4; k++) if (d[k] < d[s]) s = k;
            float w = bw[s], depth = d[s] * w;   // px from the outer edge
            uint32_t col1 = col[s];
            switch (sty[s]) {
            case GAL_BORDERSTYLE_DOTTED: case GAL_BORDERSTYLE_DASHED: {
                // whole dashes or dots, one at each end of the side
                float along = (s == 0 || s == 2) ? px - x0 : py - y0;
                float len = (s == 0 || s == 2) ? x1 - x0 : y1 - y0;
                if (sty[s] == GAL_BORDERSTYLE_DASHED) {
                    float dash = w < 3 ? 3 * w : 2 * w + 1 > 3 * w ? 3 * w : 2 * w + (w > 3 ? w : 1);
                    if (dash < 2) dash = 2;
                    int n = (int)floorf((len + dash) / (2 * dash) + .5f);
                    if (n < 2) break;
                    float per = (len - dash) / (float)(n - 1);
                    float ph = fmodf(along, per);
                    if (ph > dash) cv = 0;
                } else {
                    int n = (int)floorf((len + w) / (2 * w) + .5f);
                    if (n < 2) break;
                    float per = (len - w) / (float)(n - 1);
                    float k = floorf((along - w / 2) / per + .5f);
                    float ph = along - (w / 2 + k * per), dc = depth - w / 2;
                    float dd = sqrtf(ph * ph + dc * dc);
                    cv *= clampf(w / 2 - dd + .5f, 0, 1);
                }
                break;
            }
            case GAL_BORDERSTYLE_DOUBLE:
                if (w >= 3 && depth > w / 3 && depth < w - w / 3) cv = 0;
                break;
            case GAL_BORDERSTYLE_INSET: col1 = shade(col1, !(s == 0 || s == 3)); break;
            case GAL_BORDERSTYLE_OUTSET: col1 = shade(col1, s == 0 || s == 3); break;
            case GAL_BORDERSTYLE_GROOVE: case GAL_BORDERSTYLE_RIDGE: {
                int outer = depth < w / 2, topleft = s == 0 || s == 3;
                int dark = outer == topleft;
                if (sty[s] == GAL_BORDERSTYLE_RIDGE) dark = !dark;
                col1 = shade(col1, !dark);
                break;
            }
            default: break;
            }
            if (cv > 0) blend(row + x, col1, (int)(cv * 256 + .5f));
        }
    }
}

// An image scaled into [x0,x1)x[y0,y1), bilinear, clipped.
void pt_image(gb_canvas *c, gb_image const *im, float x0, float y0, float x1, float y1, float alpha)
{
    if (!im || x1 <= x0 || y1 <= y0) return;
    if (im->svg) {
        // rasterized at the drawn size, then copied 1:1
        float rx0 = roundf(x0), ry0 = roundf(y0);
        int w = (int)roundf(x1 - x0), h = (int)roundf(y1 - y0);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        uint32_t const *px = image_raster((gb_image *)im, w, h);
        if (!px) return;
        gb_image r = {w, h, (uint32_t *)px, 1, 0, 0, 0, 0, 0, 1};
        pt_image(c, &r, rx0, ry0, rx0 + (float)w, ry0 + (float)h, alpha);
        return;
    }
    if (!im->px) return;
    int ax, bx, ay, by;
    if (!span(x0, x1, c->cx0, c->cx1, &ax, &bx) || !span(y0, y1, c->cy0, c->cy1, &ay, &by)) return;
    float kx = im->w / (x1 - x0), ky = im->h / (y1 - y0);
    int al = (int)(clampf(alpha, 0, 1) * 256 + .5f);
    int nearest = fabsf(kx - 1) < 1e-3f && fabsf(ky - 1) < 1e-3f;
    for (int y = ay; y < by; y++) {
        uint32_t *row = c->px + (ptrdiff_t)y * c->stride;
        float sy = ((float)y + .5f - y0) * ky - .5f;
        float cvy = cover1(y, y0, y1);
        int iy = (int)floorf(sy);
        float fy = sy - (float)iy;
        int y_0 = iy < 0 ? 0 : iy >= im->h ? im->h - 1 : iy, y_1 = iy + 1 >= im->h ? im->h - 1 : iy + 1 < 0 ? 0 : iy + 1;
        for (int x = ax; x < bx; x++) {
            float sx = ((float)x + .5f - x0) * kx - .5f;
            uint32_t p;
            if (nearest) {
                int ix = (int)(sx + .5f), jy = (int)(sy + .5f);
                ix = ix < 0 ? 0 : ix >= im->w ? im->w - 1 : ix;
                jy = jy < 0 ? 0 : jy >= im->h ? im->h - 1 : jy;
                p = im->px[(ptrdiff_t)jy * im->w + ix];
            } else {
                int ix = (int)floorf(sx);
                float fx = sx - (float)ix;
                int x_0 = ix < 0 ? 0 : ix >= im->w ? im->w - 1 : ix, x_1 = ix + 1 >= im->w ? im->w - 1 : ix + 1 < 0 ? 0 : ix + 1;
                uint32_t a = im->px[(ptrdiff_t)y_0 * im->w + x_0], b = im->px[(ptrdiff_t)y_0 * im->w + x_1];
                uint32_t cc = im->px[(ptrdiff_t)y_1 * im->w + x_0], dd = im->px[(ptrdiff_t)y_1 * im->w + x_1];
                p = 0;
                for (int sh = 0; sh < 32; sh += 8) {
                    float v = ((a >> sh & 255) * (1 - fx) + (b >> sh & 255) * fx) * (1 - fy) +
                              ((cc >> sh & 255) * (1 - fx) + (dd >> sh & 255) * fx) * fy;
                    p |= (uint32_t)(v + .5f) << sh;
                }
            }
            float cv = cvy * cover1(x, x0, x1);
            blend_pm(row + x, p, (int)(al * cv));
        }
    }
}

// ------------------------------------------------------------ text

float pt_text(gb_canvas *c, int32_t font, float size, float scale, float x, float y,
              char const *s, ptrdiff_t n, uint32_t argb)
{
    gb_glyph g[256], *gl = g;
    float w;
    int32_t ng = font_shape(font, size, scale, s, n, g, 256, &w);
    if (ng > 256) {
        gl = malloc((size_t)ng * sizeof *gl);
        font_shape(font, size, scale, s, n, gl, ng, &w);
    }
    float px = size * scale;
    font_lock();
    for (int32_t i = 0; i < ng; i++) {
        float gx = x + gl[i].x * scale, gy = y + gl[i].y * scale;
        float fx = floorf(gx);
        gb_glyphimg const *im = font_glyph(gl[i].face, gl[i].gid, px, gx - fx);
        if (!im || !im->px) continue;
        int ox = (int)fx + im->left, oy = (int)roundf(gy) - im->top;
        int x0 = ox < c->cx0 ? c->cx0 : ox, x1 = ox + im->w > c->cx1 ? c->cx1 : ox + im->w;
        int y0 = oy < c->cy0 ? c->cy0 : oy, y1 = oy + im->h > c->cy1 ? c->cy1 : oy + im->h;
        for (int yy = y0; yy < y1; yy++) {
            uint32_t *row = c->px + (ptrdiff_t)yy * c->stride;
            if (im->color) {
                uint8_t const *src = im->px + ((ptrdiff_t)(yy - oy) * im->w) * 4;
                for (int xx = x0; xx < x1; xx++) {
                    uint8_t const *q = src + (xx - ox) * 4;   // B G R A, premultiplied
                    uint32_t p = (uint32_t)q[3] << 24 | (uint32_t)q[2] << 16 | (uint32_t)q[1] << 8 | q[0];
                    blend_pm(row + xx, p, (int)(argb >> 24) + 1);
                }
            } else {
                uint8_t const *src = im->px + (ptrdiff_t)(yy - oy) * im->w;
                for (int xx = x0; xx < x1; xx++) {
                    int m = src[xx - ox];
                    if (m) blend(row + xx, argb, m + (m >> 7));
                }
            }
        }
    }
    font_unlock();
    if (gl != g) free(gl);
    return w * scale;
}

// Blur a one-channel mask in place: three box blurs approximating a
// Gaussian of deviation sigma, horizontal then vertical.
static void blur_mask(uint8_t *m, int w, int h, float sigma)
{
    int r = (int)floorf(sqrtf(4 * sigma * sigma + 1) / 2 + .5f);
    if (r < 1) return;
    int n = w > h ? w : h;
    uint8_t *tmp = malloc((size_t)n);
    for (int pass = 0; pass < 6; pass++) {
        int horiz = pass % 2 == 0, len = horiz ? w : h, lines = horiz ? h : w, step = horiz ? 1 : w;
        for (int l = 0; l < lines; l++) {
            uint8_t *p = horiz ? m + (ptrdiff_t)l * w : m + l;
            int acc = 0;
            for (int i = -r; i <= r; i++) acc += i >= 0 && i < len ? p[(ptrdiff_t)i * step] : 0;
            for (int i = 0; i < len; i++) {
                tmp[i] = (uint8_t)(acc / (2 * r + 1));
                int out = i - r, in = i + r + 1;
                if (out >= 0) acc -= p[(ptrdiff_t)out * step];
                if (in < len) acc += p[(ptrdiff_t)in * step];
            }
            for (int i = 0; i < len; i++) p[(ptrdiff_t)i * step] = tmp[i];
        }
    }
    free(tmp);
}

// ------------------------------------------------------------ PNG

int pt_png(gb_canvas const *c, char const *path)
{
    uint8_t *rgb = malloc((size_t)c->w * c->h * 3);
    if (!rgb) return 0;
    for (int y = 0; y < c->h; y++)
        for (int x = 0; x < c->w; x++) {
            uint32_t p = c->px[(ptrdiff_t)y * c->stride + x];
            uint8_t *o = rgb + ((ptrdiff_t)y * c->w + x) * 3;
            o[0] = (uint8_t)(p >> 16); o[1] = (uint8_t)(p >> 8); o[2] = (uint8_t)p;
        }
    int ok = stbi_write_png(path, c->w, c->h, 3, rgb, c->w * 3);
    free(rgb);
    return ok;
}

// ------------------------------------------------------------ page painter

typedef struct {
    gb_page *p;
    gal_doc *d;
    gb_canvas *c;
    gb_view const *v;
    float scale;
    int vx0, vy0, vx1, vy1;   // the viewport on the canvas
    float tm[6];              // the page transform the canvas is in (identity: none)
    int32_t tbox;             // the transformed box being painted into a layer, or -1
} P;

// Device position of page point 0,0 for a box: the viewport origin, less
// the page scroll (unless fixed), plus scrolled containers' offsets.
static float ox_of(P *P_, int32_t b) { return (float)P_->v->ox + (P_->p->boff[b][0] - (P_->p->fixed[b] ? 0 : P_->v->sx)) * P_->scale; }
static float oy_of(P *P_, int32_t b) { return (float)P_->v->oy + (P_->p->boff[b][1] - (P_->p->fixed[b] ? 0 : P_->v->sy)) * P_->scale; }
// The same without the box's own scroll offsets (for clips, which are
// already in moved coordinates).
static float cox_of(P *P_, int32_t b) { return (float)P_->v->ox - (P_->p->fixed[b] ? 0 : P_->v->sx) * P_->scale; }
static float coy_of(P *P_, int32_t b) { return (float)P_->v->oy - (P_->p->fixed[b] ? 0 : P_->v->sy) * P_->scale; }

// Set the canvas clip for a box (its overflow clip and the viewport).
static int clip_for(P *P_, int32_t b)
{
    gb_canvas *c = P_->c;
    c->cx0 = P_->vx0; c->cy0 = P_->vy0; c->cx1 = P_->vx1; c->cy1 = P_->vy1;
    float const *k = P_->p->clip[b];
    float ox = cox_of(P_, b), oy = coy_of(P_, b), s = P_->scale;
    if (k[0] > -1e29f) pt_clip(c, (int)floorf(ox + k[0] * s), c->cy0, c->cx1, c->cy1);
    if (k[1] > -1e29f) pt_clip(c, c->cx0, (int)floorf(oy + k[1] * s), c->cx1, c->cy1);
    if (k[2] < 1e29f) pt_clip(c, c->cx0, c->cy0, (int)ceilf(ox + k[2] * s), c->cy1);
    if (k[3] < 1e29f) pt_clip(c, c->cx0, c->cy0, c->cx1, (int)ceilf(oy + k[3] * s));
    return c->cx0 < c->cx1 && c->cy0 < c->cy1;
}

static int is_element_box(gal_box const *x)
{
    // generated boxes (::before, ::after) are anonymous but have their own style
    return x->kind != GAL_BOX_TEXT && x->kind != GAL_BOX_MARKER && (!(x->flags & GAL_BF_ANON) || x->pseudo) && x->style;
}

static void radii_of(gal_cstyle const *s, float w, float h, float scale, float r[4][2])
{
    for (int k = 0; k < 4; k++) {
        r[k][0] = maxf(0, gal_len_resolve(&s->border_radius[k][0], w, 0)) * scale;
        r[k][1] = maxf(0, gal_len_resolve(&s->border_radius[k][1], h, 0)) * scale;
    }
    // scale down overlapping radii (CSS Backgrounds 5.5)
    float W = w * scale, H = h * scale, f = 1;
    float sums[4] = {r[0][0] + r[1][0], r[1][1] + r[2][1], r[2][0] + r[3][0], r[3][1] + r[0][1]};
    float lens[4] = {W, H, W, H};
    for (int i = 0; i < 4; i++) if (sums[i] > lens[i] && sums[i] > 0) f = minf(f, lens[i] / sums[i]);
    if (f < 1) for (int k = 0; k < 4; k++) { r[k][0] *= f; r[k][1] *= f; }
}

// A gradient's color at t (stops resolved to [0,1] of the gradient line).
typedef struct { float t; float c[4]; } gstop;

static int resolve_stops(gal_image const *im, float len, gstop *out, int cap)
{
    int n = im->nstops < cap ? im->nstops : cap;
    if (n <= 0) return 0;
    for (int i = 0; i < n; i++) {
        gal_stop const *s = &im->stops[i];
        out[i].t = s->pos.kind == GAL_L_AUTO ? NAN : gal_len_resolve(&s->pos, len, 0) / (len > 0 ? len : 1);
        out[i].c[0] = s->color.r * s->color.a; out[i].c[1] = s->color.g * s->color.a;
        out[i].c[2] = s->color.b * s->color.a; out[i].c[3] = s->color.a;   // premultiplied
    }
    if (isnan(out[0].t)) out[0].t = 0;
    if (isnan(out[n - 1].t)) out[n - 1].t = n > 1 ? 1 : 0;
    float mx = out[0].t;
    for (int i = 1; i < n; i++) {   // positions never go backwards
        if (!isnan(out[i].t)) { if (out[i].t < mx) out[i].t = mx; mx = out[i].t; }
    }
    for (int i = 1; i < n; i++) {   // spread unspecified positions evenly
        if (!isnan(out[i].t)) continue;
        int j = i;
        while (isnan(out[j].t)) j++;
        for (int k = i; k < j; k++) out[k].t = out[i - 1].t + (out[j].t - out[i - 1].t) * (float)(k - i + 1) / (float)(j - i + 1);
        i = j;
    }
    return n;
}

static uint32_t grad_at(gstop const *s, int n, float t, int repeating, float opacity)
{
    if (repeating && n > 1) {
        float span_ = s[n - 1].t - s[0].t;
        if (span_ > 1e-6f) t = s[0].t + fmodf(fmodf(t - s[0].t, span_) + span_, span_);
    }
    float c[4];
    if (t <= s[0].t) memcpy(c, s[0].c, sizeof c);
    else if (t >= s[n - 1].t) memcpy(c, s[n - 1].c, sizeof c);
    else {
        int i = 1;
        while (i < n - 1 && t > s[i].t) i++;
        float a = s[i - 1].t, b = s[i].t, f = b > a ? (t - a) / (b - a) : 1;
        for (int k = 0; k < 4; k++) c[k] = s[i - 1].c[k] + (s[i].c[k] - s[i - 1].c[k]) * f;
    }
    float al = c[3] * opacity;
    if (al <= 0) return 0;
    if (alpha_mode) return pt_color((gal_color){1, 1, 1, al}, 1);
    gal_color g = {c[0] / c[3], c[1] / c[3], c[2] / c[3], al};
    return pt_color(g, 1);
}

// Paint a gradient filling tile [tx0,ty0,tx1,ty1) (device px) clipped to
// the canvas clip and a rounded painting area.
static void paint_gradient(gb_canvas *c, gal_image const *im, float tx0, float ty0, float tx1, float ty1,
                           float scale, float op, float ax0, float ay0, float ax1, float ay1, float const r[4][2])
{
    float W = tx1 - tx0, H = ty1 - ty0;
    if (W <= 0 || H <= 0) return;
    gstop st[64];
    float len = 0, dx = 0, dy = 0, cx = 0, cy = 0, rx = 1, ry = 1;
    if (im->kind == GAL_IMAGE_LINEAR) {
        float a = im->angle * 3.14159265f / 180;
        dx = sinf(a); dy = -cosf(a);
        len = fabsf(W * dx) + fabsf(H * dy);
    } else {
        cx = gal_len_resolve(&im->center[0], W / scale, W / scale / 2) * scale;
        cy = gal_len_resolve(&im->center[1], H / scale, H / scale / 2) * scale;
        if (im->kind == GAL_IMAGE_RADIAL) {
            float l = cx, rt = W - cx, t = cy, bt = H - cy;
            if (im->extent == GAL_RADIAL_EXPLICIT) {
                rx = gal_len_resolve(&im->size[0], W / scale, 0) * scale;
                ry = im->circle ? rx : gal_len_resolve(&im->size[1], H / scale, 0) * scale;
            } else {
                int far = im->extent == GAL_RADIAL_FARTHEST_SIDE || im->extent == GAL_RADIAL_FARTHEST_CORNER;
                float sx = far ? maxf(l, rt) : minf(l, rt), sy = far ? maxf(t, bt) : minf(t, bt);
                if (im->circle) {
                    if (im->extent == GAL_RADIAL_CLOSEST_SIDE || im->extent == GAL_RADIAL_FARTHEST_SIDE) rx = ry = far ? maxf(sx, sy) : minf(sx, sy);
                    else rx = ry = sqrtf(sx * sx + sy * sy);
                } else if (im->extent == GAL_RADIAL_CLOSEST_SIDE || im->extent == GAL_RADIAL_FARTHEST_SIDE) { rx = sx; ry = sy; }
                else { rx = sx * 1.41421356f; ry = sy * 1.41421356f; }
            }
            if (rx <= 0) rx = .001f;
            if (ry <= 0) ry = .001f;
            len = rx / scale;
        } else len = 360;
    }
    int n = resolve_stops(im, im->kind == GAL_IMAGE_CONIC ? 360 : im->kind == GAL_IMAGE_LINEAR ? len / scale : len, st, 64);
    if (!n) return;
    int bx0, bx1, by0, by1;
    if (!span(maxf(tx0, ax0), minf(tx1, ax1), c->cx0, c->cx1, &bx0, &bx1)) return;
    if (!span(maxf(ty0, ay0), minf(ty1, ay1), c->cy0, c->cy1, &by0, &by1)) return;
    int rounded = has_radius(r);
    for (int y = by0; y < by1; y++) {
        uint32_t *row = c->px + (ptrdiff_t)y * c->stride;
        float py = (float)y + .5f - ty0;
        for (int x = bx0; x < bx1; x++) {
            float px = (float)x + .5f - tx0, t;
            if (im->kind == GAL_IMAGE_LINEAR) t = ((px - W / 2) * dx + (py - H / 2) * dy) / (len > 0 ? len : 1) + .5f;
            else if (im->kind == GAL_IMAGE_RADIAL) { float ux = (px - cx) / rx, uy = (py - cy) / ry; t = sqrtf(ux * ux + uy * uy); }
            else {
                float a = atan2f(px - cx, -(py - cy)) * 180 / 3.14159265f - im->angle;
                t = fmodf(fmodf(a, 360) + 360, 360) / 360;
            }
            uint32_t col = grad_at(st, n, t, im->repeating, op);
            float cv = rounded ? rr_cover(x, y, ax0, ay0, ax1, ay1, r)
                               : cover1(x, ax0, ax1) * cover1(y, ay0, ay1) * cover1(x, tx0, tx1) * cover1(y, ty0, ty1);
            if (cv > 0) blend(row + x, col, (int)(cv * 256 + .5f));
        }
    }
}

static float erf_approx(float x)
{
    float s = x < 0 ? -1.f : 1.f;
    x = fabsf(x);
    float t = 1 / (1 + .3275911f * x);
    float y = 1 - (((((1.061405429f * t - 1.453152027f) * t) + 1.421413741f) * t - .284496736f) * t + .254829592f) * t * expf(-x * x);
    return s * y;
}

// A blurred rectangle's coverage at a point (separable Gaussian).
static float blur_cover(float px, float py, float x0, float y0, float x1, float y1, float sigma)
{
    if (sigma <= .01f) return (px >= x0 && px < x1 && py >= y0 && py < y1) ? 1.f : 0.f;
    float k = 1 / (sigma * 1.41421356f);
    float cx = .5f * (erf_approx((px - x0) * k) - erf_approx((px - x1) * k));
    float cy = .5f * (erf_approx((py - y0) * k) - erf_approx((py - y1) * k));
    return cx * cy;
}

static void paint_shadows(P *P_, gal_cstyle const *s, float X0, float Y0, float X1, float Y1, float const r[4][2], float op, int inset)
{
    gb_canvas *c = P_->c;
    float sc = P_->scale;
    for (int i = s->nbox_shadow - 1; i >= 0; i--) {
        gal_shadow const *sh = &s->box_shadow[i];
        if (!!sh->inset != inset) continue;
        uint32_t col = pt_color(sh->color, op);
        if (!(col >> 24)) continue;
        float sig = sh->blur * sc / 2, sp = sh->spread * sc;
        float x0 = X0 + sh->x * sc, y0 = Y0 + sh->y * sc, x1 = X1 + sh->x * sc, y1 = Y1 + sh->y * sc;
        if (!inset) {
            x0 -= sp; y0 -= sp; x1 += sp; y1 += sp;
            float m = 3 * sig;
            int ax, bx, ay, by;
            if (!span(x0 - m, x1 + m, c->cx0, c->cx1, &ax, &bx) || !span(y0 - m, y1 + m, c->cy0, c->cy1, &ay, &by)) continue;
            float rr[4][2];
            for (int k = 0; k < 4; k++) for (int a = 0; a < 2; a++) rr[k][a] = r[k][a] > 0 ? maxf(0, r[k][a] + sp) : 0;
            for (int y = ay; y < by; y++) {
                uint32_t *row = c->px + (ptrdiff_t)y * c->stride;
                for (int x = ax; x < bx; x++) {
                    float px = (float)x + .5f, py = (float)y + .5f;
                    // only outside the border box
                    float inside = has_radius(r) ? rr_cover(x, y, X0, Y0, X1, Y1, r) : cover1(x, X0, X1) * cover1(y, Y0, Y1);
                    if (inside >= 1) continue;
                    float cv = sig > .5f ? blur_cover(px, py, x0, y0, x1, y1, sig) : (has_radius(rr) ? rr_cover(x, y, x0, y0, x1, y1, rr) : cover1(x, x0, x1) * cover1(y, y0, y1));
                    cv *= 1 - inside;
                    if (cv > .002f) blend(row + x, col, (int)(cv * 256 + .5f));
                }
            }
        } else {
            // inside the padding box: everything not covered by the shifted, shrunk box
            float bx0 = X0, by0 = Y0, bx1 = X1, by1 = Y1;
            x0 += sp; y0 += sp; x1 -= sp; y1 -= sp;
            int ax, bx, ay, by;
            if (!span(bx0, bx1, c->cx0, c->cx1, &ax, &bx) || !span(by0, by1, c->cy0, c->cy1, &ay, &by)) continue;
            for (int y = ay; y < by; y++) {
                uint32_t *row = c->px + (ptrdiff_t)y * c->stride;
                for (int x = ax; x < bx; x++) {
                    float px = (float)x + .5f, py = (float)y + .5f;
                    float area = has_radius(r) ? rr_cover(x, y, bx0, by0, bx1, by1, r) : cover1(x, bx0, bx1) * cover1(y, by0, by1);
                    float cv = area * (1 - blur_cover(px, py, x0, y0, x1, y1, maxf(sig, .02f)));
                    if (cv > .002f) blend(row + x, col, (int)(cv * 256 + .5f));
                }
            }
        }
    }
}

// The edges of a box in device px: border box, then the box given by kind
// (GAL_BGBOX_), with matching radii.
static void box_area(float const bb[4], float const bw[4], float const pd[4], float scale, int kind,
                     float const r[4][2], float out[4], float ro[4][2])
{
    float in[4] = {0, 0, 0, 0};
    if (kind == GAL_BGBOX_PADDING_BOX || kind == GAL_BGBOX_CONTENT_BOX) for (int i = 0; i < 4; i++) in[i] = bw[i];
    if (kind == GAL_BGBOX_CONTENT_BOX) for (int i = 0; i < 4; i++) in[i] += pd[i] * scale;
    out[0] = bb[0] + in[3]; out[1] = bb[1] + in[0]; out[2] = bb[2] - in[1]; out[3] = bb[3] - in[2];
    inner_radii(r, in, ro);
}

static void paint_bg_layers(P *P_, int32_t b, gal_cstyle const *s, float const bb[4], float const bw[4],
                            float const pd[4], float const r[4][2], float op, int canvas)
{
    gb_canvas *c = P_->c;
    float sc = P_->scale;
    // the color, under every layer, in the last layer's clip box
    int nl = s->nbackground_image;
    int lastclip = s->nbackground_clip ? s->background_clip[(nl - 1) % s->nbackground_clip] : GAL_BGBOX_BORDER_BOX;
    float area[4], ar[4][2];
    if (!canvas) {
        box_area(bb, bw, pd, sc, lastclip == GAL_BGBOX_TEXT ? GAL_BGBOX_BORDER_BOX : lastclip, r, area, ar);
        pt_rrect(c, area[0], area[1], area[2], area[3], ar, pt_color(s->background_color, op));
    }
    for (int l = nl - 1; l >= 0; l--) {
        gal_image const *im = &s->background_image[l];
        if (im->kind == GAL_IMAGE_NONE) continue;
        int clipk = s->nbackground_clip ? s->background_clip[l % s->nbackground_clip] : GAL_BGBOX_BORDER_BOX;
        int origk = s->nbackground_origin ? s->background_origin[l % s->nbackground_origin] : GAL_BGBOX_PADDING_BOX;
        int fixedatt = s->nbackground_attachment && s->background_attachment[l % s->nbackground_attachment] == GAL_BGATTACH_FIXED;
        float org[4], orr[4][2];
        box_area(bb, bw, pd, sc, clipk == GAL_BGBOX_TEXT ? GAL_BGBOX_BORDER_BOX : clipk, r, area, ar);
        box_area(bb, bw, pd, sc, origk, r, org, orr);
        if (canvas) {   // the canvas: the whole viewport paints
            area[0] = (float)P_->vx0; area[1] = (float)P_->vy0; area[2] = (float)P_->vx1; area[3] = (float)P_->vy1;
            memset(ar, 0, sizeof ar);
        }
        if (fixedatt) { org[0] = (float)P_->vx0; org[1] = (float)P_->vy0; org[2] = (float)P_->vx1; org[3] = (float)P_->vy1; }
        float OW = (org[2] - org[0]) / sc, OH = (org[3] - org[1]) / sc;   // CSS px
        gb_image *img = 0;
        float iw = OW, ih = OH;   // intrinsic size (gradients: none)
        if (im->kind == GAL_IMAGE_URL) {
            char *u = gb_strndup(im->url.data, im->url.len);
            img = page_image(P_->p, u);
            free(u);
            if (!img || (!img->px && !img->svg)) continue;
            iw = (float)img->w; ih = (float)img->h;
        }
        // tile size
        gal_bgsize const *bs = s->nbackground_size ? &s->background_size[l % s->nbackground_size] : 0;
        float tw = iw, th = ih;
        if (bs && bs->kind == GAL_BGSIZE_COVER && img) { float k = maxf(OW / iw, OH / ih); tw = iw * k; th = ih * k; }
        else if (bs && bs->kind == GAL_BGSIZE_CONTAIN && img) { float k = minf(OW / iw, OH / ih); tw = iw * k; th = ih * k; }
        else if (bs && (bs->kind == GAL_BGSIZE_COVER || bs->kind == GAL_BGSIZE_CONTAIN)) { tw = OW; th = OH; }   // no intrinsic size
        else if (bs) {
            int wa = bs->w.kind == GAL_L_AUTO, ha = bs->h.kind == GAL_L_AUTO;
            float w = wa ? 0 : gal_len_resolve(&bs->w, OW, OW), h = ha ? 0 : gal_len_resolve(&bs->h, OH, OH);
            if (!wa && !ha) { tw = w; th = h; }
            else if (!wa) { tw = w; th = img ? w * ih / iw : OH; }
            else if (!ha) { th = h; tw = img ? h * iw / ih : OW; }
        }
        if (tw <= 0 || th <= 0) continue;
        uint8_t const *rep = s->nbackground_repeat ? &s->background_repeat[2 * (l % s->nbackground_repeat)] : 0;
        int rx = rep ? rep[0] : GAL_BGREPEAT_REPEAT, ry = rep ? rep[1] : GAL_BGREPEAT_REPEAT;
        if (rx == GAL_BGREPEAT_ROUND) { float n = maxf(1, roundf(OW / tw)); float k = OW / n / tw; tw *= k; if (ry != GAL_BGREPEAT_ROUND && img) th *= k; }
        if (ry == GAL_BGREPEAT_ROUND) { float n = maxf(1, roundf(OH / th)); th = OH / n; }
        gal_len const *pos = s->nbackground_position ? &s->background_position[2 * (l % s->nbackground_position)] : 0;
        float px = pos ? gal_len_resolve(&pos[0], OW - tw, 0) : 0, py = pos ? gal_len_resolve(&pos[1], OH - th, 0) : 0;
        float X = org[0] + px * sc, Y = org[1] + py * sc, TW = tw * sc, TH = th * sc;
        float sx = TW, sy = TH;   // step between tiles
        if (rx == GAL_BGREPEAT_SPACE && OW >= 2 * tw) { int n = (int)(OW / tw); sx = n > 1 ? ((OW - n * tw) / (n - 1) + tw) * sc : TW; X = org[0]; }
        if (ry == GAL_BGREPEAT_SPACE && OH >= 2 * th) { int n = (int)(OH / th); sy = n > 1 ? ((OH - n * th) / (n - 1) + th) * sc : TH; Y = org[1]; }
        int repx = rx != GAL_BGREPEAT_NO_REPEAT, repy = ry != GAL_BGREPEAT_NO_REPEAT;
        float x0 = X, y0 = Y;
        if (repx) while (x0 > area[0]) x0 -= sx;
        if (repy) while (y0 > area[1]) y0 -= sy;
        gb_canvas save = *c;
        pt_clip(c, (int)floorf(area[0]), (int)floorf(area[1]), (int)ceilf(area[2]), (int)ceilf(area[3]));
        int tiles = 0;
        for (float ty = y0; ty < area[3] && tiles < 20000; ty += sy) {
            for (float tx = x0; tx < area[2] && tiles < 20000; tx += sx) {
                tiles++;
                if (img) {
                    if (has_radius(ar)) {
                        // rounded clip: paint the tile, then nothing more exact (rare)
                        pt_image(c, img, tx, ty, tx + TW, ty + TH, op);
                    } else pt_image(c, img, tx, ty, tx + TW, ty + TH, op);
                } else paint_gradient(c, im, tx, ty, tx + TW, ty + TH, sc, op, area[0], area[1], area[2], area[3], ar);
                if (!repx) break;
            }
            if (!repy) break;
        }
        c->cx0 = save.cx0; c->cy0 = save.cy0; c->cx1 = save.cx1; c->cy1 = save.cy1;
        (void)b;
    }
}

// Background, shadows and borders of a box's border box (device rect bb).
static void paint_decor(P *P_, int32_t b, gal_cstyle const *s, float const bb[4], float const bwcss[4],
                        int skipleft, int skipright, float op)
{
    if (s->visibility != GAL_VISIBILITY_VISIBLE) return;
    float sc = P_->scale;
    float bw[4], pd[4];
    gal_box const *x = &P_->d->boxes[b];
    for (int i = 0; i < 4; i++) { bw[i] = bwcss[i] * sc; pd[i] = x->padding[i]; }
    if (skipleft) { bw[3] = 0; pd[3] = 0; }
    if (skipright) { bw[1] = 0; pd[1] = 0; }
    float r[4][2];
    radii_of(s, (bb[2] - bb[0]) / sc, (bb[3] - bb[1]) / sc, sc, r);
    if (skipleft) { r[0][0] = r[0][1] = r[3][0] = r[3][1] = 0; }
    if (skipright) { r[1][0] = r[1][1] = r[2][0] = r[2][1] = 0; }
    if (s->nbox_shadow) paint_shadows(P_, s, bb[0], bb[1], bb[2], bb[3], r, op, 0);
    paint_bg_layers(P_, b, s, bb, bw, pd, r, op, b == P_->p->canvasbox);
    if (s->nbox_shadow) {
        float pb[4] = {bb[0] + bw[3], bb[1] + bw[0], bb[2] - bw[1], bb[3] - bw[2]}, pr[4][2];
        inner_radii(r, bw, pr);
        paint_shadows(P_, s, pb[0], pb[1], pb[2], pb[3], pr, op, 1);
    }
    if (bw[0] > 0 || bw[1] > 0 || bw[2] > 0 || bw[3] > 0) {
        uint32_t col[4];
        uint8_t sty[4];
        for (int i = 0; i < 4; i++) { col[i] = pt_color(s->border_color[i], op); sty[i] = s->border_style[i]; }
        pt_border(P_->c, bb[0], bb[1], bb[2], bb[3], bw, r, col, sty);
    }
    // an overflow clip with rounded corners clips its content to the
    // padding box's curve: fixed up when the stacking context is done
    if (has_radius(r) && (x->flags & GAL_BF_SCROLL) && (s->overflow_x != GAL_OVERFLOW_VISIBLE || s->overflow_y != GAL_OVERFLOW_VISIBLE) &&
        !skipleft && !skipright) {
        float pb[4] = {bb[0] + bw[3], bb[1] + bw[0], bb[2] - bw[1], bb[3] - bw[2]}, pr[4][2];
        inner_radii(r, bw, pr);
        if (has_radius(pr) && pb[2] > pb[0] && pb[3] > pb[1]) {
            if (R_npend == R_cappend) {
                R_cappend = R_cappend ? 2 * R_cappend : 16;
                R_pend = realloc(R_pend, (size_t)R_cappend * sizeof *R_pend);
            }
            rclip_begin(P_->c, pb, pr, &R_pend[R_npend++]);
        }
    }
}

static void paint_outline(P *P_, gal_cstyle const *s, float const bb[4], float op)
{
    if (s->outline_style == GAL_BORDERSTYLE_NONE || s->outline_style == GAL_BORDERSTYLE_HIDDEN || s->outline_width <= 0) return;
    if (s->visibility != GAL_VISIBILITY_VISIBLE) return;
    float sc = P_->scale, w = s->outline_width * sc, o = s->outline_offset * sc;
    float bw[4] = {w, w, w, w}, r[4][2] = {{0}};
    uint32_t col = pt_color(s->outline_color, op);
    uint32_t cols[4] = {col, col, col, col};
    uint8_t st = s->outline_style == GAL_BORDERSTYLE_AUTO ? GAL_BORDERSTYLE_SOLID : s->outline_style;
    uint8_t sty[4] = {st, st, st, st};
    pt_border(P_->c, bb[0] - o - w, bb[1] - o - w, bb[2] + o + w, bb[3] + o + w, bw, r, cols, sty);
}

static void box_rect(P *P_, int32_t b, float x, float y, float w, float h, float out[4])
{
    float ox = ox_of(P_, b), oy = oy_of(P_, b), s = P_->scale;
    out[0] = ox + x * s; out[1] = oy + y * s; out[2] = ox + (x + w) * s; out[3] = oy + (y + h) * s;
}

// A form control whose borders are still the UA's (2px inset or outset).
static int native_control(gal_doc *d, gal_box const *x)
{
    gal_node const *n = &d->nodes[x->node];
    if (n->type != GAL_ELEMENT || n->ns != GAL_NS_HTML || x->pseudo) return 0;
    if (n->name != GAL_A_input && n->name != GAL_A_select && n->name != GAL_A_textarea && n->name != GAL_A_button) return 0;
    gal_cstyle const *s = x->style;
    for (int i = 0; i < 4; i++) {
        int st = s->border_style[i];
        if (st != GAL_BORDERSTYLE_INSET && st != GAL_BORDERSTYLE_OUTSET && !(n->name != GAL_A_input && n->name != GAL_A_button && st == GAL_BORDERSTYLE_SOLID && s->border_width[i] <= 1))
            return 0;
        if (s->border_width[i] > 2) return 0;
    }
    for (int k = 0; k < 4; k++) if (gal_len_resolve(&s->border_radius[k][0], x->w, 0) > 0) return 0;
    return 1;
}

static void paint_box_decor(P *P_, int32_t b, float op)
{
    gal_box const *x = &P_->d->boxes[b];
    if (!is_element_box(x)) return;
    if (!clip_for(P_, b)) return;
    float bb[4];
    box_rect(P_, b, x->x, x->y, x->w, x->h, bb);
    gal_cstyle const *s = x->style;
    if (native_control(P_->d, x)) {
        // a form control still in its UA borders: drawn as Chromium's
        // native controls look (1px grey, rounded), on its own background
        float sc = P_->scale, r[4][2];
        for (int k = 0; k < 4; k++) r[k][0] = r[k][1] = 2 * sc;
        gal_node const *n = &P_->d->nodes[x->node];
        gal_str ty = gal_attr_get(P_->d, x->node, GAL_A_type);
        if (n->name == GAL_A_input && ty.data && ((ty.len == 8 && !strncasecmp(ty.data, "checkbox", 8)) || (ty.len == 5 && !strncasecmp(ty.data, "radio", 5))))
            return;   // drawn whole by paint_replaced
        if (s->visibility != GAL_VISIBILITY_VISIBLE) return;
        uint32_t edge = pt_color((gal_color){.463f, .463f, .463f, 1}, op);
        pt_rrect(P_->c, bb[0], bb[1], bb[2], bb[3], r, edge);
        float ri[4][2];
        for (int k = 0; k < 4; k++) ri[k][0] = ri[k][1] = 1 * sc;
        gal_color bgc = s->background_color;
        if (bgc.a <= 0) bgc = (gal_color){1, 1, 1, 1};
        pt_rrect(P_->c, bb[0] + sc, bb[1] + sc, bb[2] - sc, bb[3] - sc, ri, pt_color(bgc, op));
        return;
    }
    if (!s->nbox_shadow) {   // off screen
        gb_canvas const *c = P_->c;
        if (bb[1] > (float)c->cy1 || bb[3] < (float)c->cy0 || bb[0] > (float)c->cx1 || bb[2] < (float)c->cx0) return;
    }
    if (s->border_collapse == GAL_BORDERCOLLAPSE_COLLAPSE &&
        (s->display == GAL_DISPLAY_TABLE_CELL || s->display == GAL_DISPLAY_TABLE || s->display == GAL_DISPLAY_INLINE_TABLE)) {
        // collapsed borders: Galley gives each cell half of every border;
        // the cell paints the whole border centred on its edge, and the
        // table paints none (its cells cover its edges)
        float none[4] = {0, 0, 0, 0};
        paint_decor(P_, b, s, bb, none, 0, 0, op);
        if (s->visibility != GAL_VISIBILITY_VISIBLE) return;
        float sc = P_->scale, bw[4], ob[4] = {bb[0] - x->border[3] * sc, bb[1] - x->border[0] * sc,
                                               bb[2] + x->border[1] * sc, bb[3] + x->border[2] * sc};
        uint32_t col[4];
        uint8_t sty[4];
        float r[4][2] = {{0}};
        // Galley resolves only each edge's width (and gives the box half
        // of it in its style): a side is drawn only by a box whose own
        // border there has a style, so a cell's none border-top does not
        // repaint its neighbour's gray border-bottom in its own color
        int any = 0;
        for (int i = 0; i < 4; i++) {
            int won = s->border_style[i] != GAL_BORDERSTYLE_NONE && s->border_style[i] != GAL_BORDERSTYLE_HIDDEN;
            bw[i] = won ? 2 * x->border[i] * sc : 0;
            col[i] = pt_color(s->border_color[i], op);
            sty[i] = won ? s->border_style[i] : GAL_BORDERSTYLE_NONE;
            any |= won && bw[i] > 0;
        }
        if (!any) return;
        pt_border(P_->c, ob[0], ob[1], ob[2], ob[3], bw, r, col, sty);
        return;
    }
    paint_decor(P_, b, s, bb, x->border, 0, 0, op);
}

// Inline box fragments: each line's piece gets the background; borders
// and padding on the left only on the first, the right on the last.
static void paint_frags(P *P_, int32_t b, float op)
{
    gal_box const *x = &P_->d->boxes[b];
    if (!is_element_box(x) || !clip_for(P_, b)) return;
    for (int32_t i = 0; i < x->nfrags; i++) {
        gal_frag const *f = &P_->d->frags[x->frag + i];
        float bb[4];
        box_rect(P_, b, f->x, f->y, f->w, f->h, bb);
        paint_decor(P_, b, x->style, bb, x->border, i > 0, i < x->nfrags - 1, op);
    }
}

static void deco_line(gb_canvas *c, int style, float x0, float x1, float y, float t, uint32_t col)
{
    switch (style) {
    case GAL_DECOSTYLE_DOUBLE:
        pt_rect(c, x0, y, x1, y + t, col);
        pt_rect(c, x0, y + 2 * t, x1, y + 3 * t, col);
        break;
    case GAL_DECOSTYLE_DOTTED:
        for (float x = x0; x < x1; x += 2 * t) pt_rect(c, x, y, minf(x + t, x1), y + t, col);
        break;
    case GAL_DECOSTYLE_DASHED:
        for (float x = x0; x < x1; x += 6 * t) pt_rect(c, x, y, minf(x + 3 * t, x1), y + t, col);
        break;
    case GAL_DECOSTYLE_WAVY: {
        float amp = maxf(t, 1.5f), per = amp * 4;
        for (float x = x0; x < x1; x += 1) {
            float yy = y + amp * sinf((x - x0) / per * 6.2831853f);
            pt_rect(c, x, yy, minf(x + 1, x1), yy + t, col);
        }
        break;
    }
    default: pt_rect(c, x0, y, x1, y + t, col);
    }
}

static int32_t cp_index(char const *s, int32_t off)
{
    int32_t n = 0;
    for (int32_t i = 0; i < off; i++) n += ((uint8_t)s[i] & 0xc0) != 0x80;
    return n;
}

// One run of text: the words and spaces shaped as Galley measured them,
// with letter- and word-spacing and justification, then decorations.
static void paint_run(P *P_, int32_t r, float op)
{
    gal_doc *d = P_->d;
    gal_run const *u = &d->runs[r];
    if (u->box < 0 || !u->text.len) return;
    gal_box const *x = &d->boxes[u->box];
    gal_cstyle const *s = x->style;
    if (!s || s->visibility != GAL_VISIBILITY_VISIBLE) return;
    if (!clip_for(P_, u->box)) return;
    {   // off screen: nothing to shape or draw (shadows and markers reach a little further)
        float m = (u->size * 2 + (s->ntext_shadow ? 60 : 0)) * P_->scale;
        float X0 = ox_of(P_, u->box) + u->x * P_->scale, Y0 = oy_of(P_, u->box) + u->y * P_->scale;
        if (Y0 - m > (float)P_->c->cy1 || Y0 + u->h * P_->scale + m < (float)P_->c->cy0 ||
            X0 - m - u->size * 4 * P_->scale > (float)P_->c->cx1 || X0 + u->w * P_->scale + m < (float)P_->c->cx0) return;
    }
    int ink = 0;   // tabs (Galley gives them their own runs) draw nothing
    for (ptrdiff_t i = 0; i < u->text.len && !ink; i++) ink = (uint8_t)u->text.data[i] >= 0x20;
    if (!ink) return;
    gb_canvas *c = P_->c;
    float sc = P_->scale, ox = ox_of(P_, u->box), oy = oy_of(P_, u->box);
    char const *t = u->text.data;
    ptrdiff_t n = u->text.len;
    // justification: the run is wider than its pieces measure
    float total = 0;
    int spaces = 0, cps = 0;
    for (ptrdiff_t i = 0; i < n; i++) { spaces += t[i] == ' '; cps += ((uint8_t)t[i] & 0xc0) != 0x80; }
    float ls = s->letter_spacing, ws = s->word_spacing;
    for (ptrdiff_t i = 0; i < n;) {
        ptrdiff_t j = i;
        int sp = t[i] == ' ';
        while (j < n && (t[j] == ' ') == sp) j++;
        total += font_width(u->font, u->size, sc, t + i, j - i);
        i = j;
    }
    total += ls * (float)cps + ws * (float)spaces;
    float extra = 0;
    if (spaces && u->w - total > .25f && (s->text_align == GAL_TEXTALIGN_JUSTIFY)) extra = (u->w - total) / (float)spaces;
    float startx = u->x;
    if (x->kind == GAL_BOX_MARKER && s->list_style_position == GAL_LISTPOS_OUTSIDE && u->w < total - .5f)
        startx = u->x - total;   // an outside marker sits before the line
    uint32_t col = pt_color(s->color, op);
    float base = oy + u->baseline * sc;
    if (x->kind == GAL_BOX_MARKER && !s->list_style_type_isstr) {
        // disc, circle and square are shapes, as Chromium paints them
        gal_str lt = s->list_style_type;
        int disc = lt.len == 4 && !memcmp(lt.data, "disc", 4), circle = lt.len == 6 && !memcmp(lt.data, "circle", 6);
        int square = lt.len == 6 && !memcmp(lt.data, "square", 6);
        if (disc || circle || square) {
            gal_metrics m;
            font_metrics(0, u->font, u->size, &m);
            float dia = roundf(u->size * sc * .3f + .2f), x0;
            if (s->list_style_position == GAL_LISTPOS_OUTSIDE)
                // Chromium: the disc, a space and 7px stand before the content
                // (Galley's run ends where the content starts)
                x0 = roundf(ox + (u->x + u->w) * sc - dia - font_width(u->font, u->size, sc, " ", 1) - 7 * sc);
            else x0 = roundf(ox + startx * sc);
            float y0 = roundf(base - m.xheight * sc / 2 - dia / 2 - .3f * sc);
            float r[4][2];
            for (int k = 0; k < 4; k++) r[k][0] = r[k][1] = square ? 0 : dia / 2;
            if (circle) {
                float w = maxf(1, sc), bw[4] = {w, w, w, w};
                uint32_t cols[4] = {col, col, col, col};
                uint8_t sty[4] = {GAL_BORDERSTYLE_SOLID, GAL_BORDERSTYLE_SOLID, GAL_BORDERSTYLE_SOLID, GAL_BORDERSTYLE_SOLID};
                pt_border(c, x0, y0, x0 + dia, y0 + dia, bw, r, cols, sty);
            } else pt_rrect(c, x0, y0, x0 + dia, y0 + dia, r, col);
            return;
        }
    }
    // shadows first, then the text
    for (int pass = s->ntext_shadow; pass >= 0; pass--) {
        uint32_t pc = col;
        float dx = 0, dy = 0, sigma = 0;
        if (pass > 0) {
            gal_shadow const *sh = &s->text_shadow[pass - 1];
            pc = pt_color(sh->color, op);
            dx = sh->x * sc; dy = sh->y * sc; sigma = sh->blur * sc / 2;
        }
        gb_canvas *dst = c, mask = {0};
        float mx = 0, my = 0;
        if (sigma > .3f) {
            // draw the run white on black into a mask, blur it, then blend
            float m3 = ceilf(3 * sigma);
            float bx0 = ox + startx * sc + dx - m3, bx1 = ox + (startx + u->w) * sc + dx + m3 + u->size * sc;
            float by0 = base + dy - u->size * sc * 1.3f - m3, by1 = base + dy + u->size * sc * .5f + m3;
            bx0 = maxf(bx0, (float)c->cx0 - m3); by0 = maxf(by0, (float)c->cy0 - m3);
            bx1 = minf(bx1, (float)c->cx1 + m3); by1 = minf(by1, (float)c->cy1 + m3);
            if (bx1 <= bx0 || by1 <= by0 || (bx1 - bx0) * (by1 - by0) > 4e6f) continue;
            mx = floorf(bx0); my = floorf(by0);
            mask.w = (int)ceilf(bx1 - mx); mask.h = (int)ceilf(by1 - my); mask.stride = mask.w;
            mask.px = calloc((size_t)mask.w * mask.h, 4);
            if (!mask.px) continue;
            pt_noclip(&mask);
            dst = &mask;
            dx -= mx; dy -= my;
        }
        float pen = ox + startx * sc, by = base + dy;   // dx, dy hold the mask's offset too
        uint32_t tc = dst == c ? pc : 0xffffffffu;
        for (ptrdiff_t i = 0; i < n;) {
            ptrdiff_t j = i;
            int sp = t[i] == ' ';
            while (j < n && (t[j] == ' ') == sp) j++;
            if (sp) {
                float w = font_width(u->font, u->size, sc, t + i, j - i);
                pen += (w + (ls + ws + extra) * (float)(j - i)) * sc;
            } else if (ls == 0) {
                pen += pt_text(dst, u->font, u->size, sc, pen + dx, by, t + i, j - i, tc);
            } else {
                // letter-spacing: each cluster drawn on its own
                for (ptrdiff_t k = i; k < j;) {
                    ptrdiff_t e = k + 1;
                    while (e < j && ((uint8_t)t[e] & 0xc0) == 0x80) e++;
                    pen += pt_text(dst, u->font, u->size, sc, pen + dx, by, t + k, e - k, tc) + ls * sc;
                    k = e;
                }
            }
            i = j;
        }
        if (dst != c) {
            uint8_t *m = malloc((size_t)mask.w * mask.h);
            for (ptrdiff_t q = 0; q < (ptrdiff_t)mask.w * mask.h; q++) m[q] = (uint8_t)(mask.px[q] >> 16);
            blur_mask(m, mask.w, mask.h, sigma);
            int X0 = (int)mx, Y0 = (int)my;
            for (int yy = 0; yy < mask.h; yy++) {
                int Y = Y0 + yy;
                if (Y < c->cy0 || Y >= c->cy1) continue;
                for (int xx = 0; xx < mask.w; xx++) {
                    int X = X0 + xx, v = m[(ptrdiff_t)yy * mask.w + xx];
                    if (v && X >= c->cx0 && X < c->cx1) blend(c->px + (ptrdiff_t)Y * c->stride + X, pc, v + (v >> 7));
                }
            }
            free(m);
            free(mask.px);
        }
        if (u->hyphen && pass == 0) pt_text(c, u->font, u->size, sc, pen, base, "-", 1, pc);
        if (u->ellipsis && pass == 0)   // line-clamp: the run was cut to make room
            pt_text(c, u->font, u->size, sc, ox + (u->x + u->w) * sc, base, "\xe2\x80\xa6", 3, pc);
    }
    (void)cp_index;
    // decorations
    if (s->ndecorations) {
        gal_metrics m;
        font_metrics(0, u->font, u->size, &m);
        for (int k = 0; k < s->ndecorations; k++) {
            gal_decoration const *dc = &s->decorations[k];
            uint32_t dcol = pt_color(dc->color, op);
            float th = dc->thickness > 0 ? dc->thickness * sc : maxf(1, roundf(u->size * sc / 16));
            // white space hanging at the end of a line is not decorated
            float dw = u->w;
            int lastonline = r + 1 >= d->nruns || d->runs[r + 1].line != u->line;
            if (lastonline) {
                ptrdiff_t e = n;
                while (e > 0 && t[e - 1] == ' ') e--;
                if (e < n) dw -= font_width(u->font, u->size, sc, t + e, n - e) + (ls + ws) * (float)(n - e);
                if (dw < 0) dw = 0;
            }
            float x0 = ox + startx * sc, x1 = ox + (startx + dw) * sc;
            if (dc->line & GAL_DECO_UNDERLINE) deco_line(c, dc->style, x0, x1, roundf(base + maxf(m.underline * sc, th)), th, dcol);
            if (dc->line & GAL_DECO_OVERLINE) deco_line(c, dc->style, x0, x1, roundf(base - m.ascent * sc), th, dcol);
            if (dc->line & GAL_DECO_LINE_THROUGH) deco_line(c, dc->style, x0, x1, roundf(base - m.xheight * sc / 2 - th / 2), th, dcol);
        }
    }
}

// Replaced elements: images (object-fit), and form controls drawn simply.
static void paint_replaced(P *P_, int32_t b, float op)
{
    gal_doc *d = P_->d;
    gal_box const *x = &d->boxes[b];
    gal_cstyle const *s = x->style;
    if (!s || s->visibility != GAL_VISIBILITY_VISIBLE || !clip_for(P_, b)) return;
    float sc = P_->scale;
    float cb[4];   // content box
    box_rect(P_, b, x->x + x->border[3] + x->padding[3], x->y + x->border[0] + x->padding[0],
             x->w - x->border[1] - x->border[3] - x->padding[1] - x->padding[3],
             x->h - x->border[0] - x->border[2] - x->padding[0] - x->padding[2], cb);
    gal_node const *n = &d->nodes[x->node];
    gb_canvas *c = P_->c;
    int isvg = n->ns == GAL_NS_SVG && n->name == GAL_A_svg;
    if (isvg || n->name == GAL_A_img || n->name == GAL_A_video || (n->name == GAL_A_input && gal_attr_get(d, x->node, GAL_A_src).data)) {
        gb_image *im;
        if (isvg) im = page_inline_svg(P_->p, x->node, (cb[2] - cb[0]) / sc, (cb[3] - cb[1]) / sc);
        else {
            gal_str src = {0, 0};
            float density = 1;
            if (!gal_image_source(d, x->node, &P_->p->media, &src, &density) || !src.data) return;
            char *u = gb_strndup(src.data, src.len);
            im = page_image(P_->p, u);
            free(u);
        }
        if (!im || (!im->px && !im->svg)) return;
        float W = cb[2] - cb[0], H = cb[3] - cb[1], iw = (float)im->w * sc, ih = (float)im->h * sc;
        float dw = W, dh = H;
        switch (s->object_fit) {
        case GAL_OBJECTFIT_CONTAIN: { float k = minf(W / iw, H / ih); dw = iw * k; dh = ih * k; break; }
        case GAL_OBJECTFIT_COVER: { float k = maxf(W / iw, H / ih); dw = iw * k; dh = ih * k; break; }
        case GAL_OBJECTFIT_NONE: dw = iw; dh = ih; break;
        case GAL_OBJECTFIT_SCALE_DOWN: { float k = minf(1, minf(W / iw, H / ih)); dw = iw * k; dh = ih * k; break; }
        default: break;
        }
        // object-position: a share of the free space (CSS px, so scaled)
        float X = cb[0] + gal_len_resolve(&s->object_position[0], (W - dw) / sc, (W - dw) / sc / 2) * sc;
        float Y = cb[1] + gal_len_resolve(&s->object_position[1], (H - dh) / sc, (H - dh) / sc / 2) * sc;
        gb_canvas save = *c;
        pt_clip(c, (int)floorf(cb[0]), (int)floorf(cb[1]), (int)ceilf(cb[2]), (int)ceilf(cb[3]));
        // rounded corners clip the image to the content box's curve
        float r[4][2], cr[4][2], inset[4];
        radii_of(s, x->w, x->h, sc, r);
        for (int i = 0; i < 4; i++) inset[i] = (x->border[i] + x->padding[i]) * sc;
        inner_radii(r, inset, cr);
        rclip rc;
        int round = has_radius(cr);
        if (round) rclip_begin(c, cb, cr, &rc);
        pt_image(c, im, X, Y, X + dw, Y + dh, op);
        if (round) rclip_end(c, &rc);
        c->cx0 = save.cx0; c->cy0 = save.cy0; c->cx1 = save.cx1; c->cy1 = save.cy1;
        return;
    }
    if (n->name == GAL_A_input || n->name == GAL_A_select || n->name == GAL_A_textarea) {
        gal_str ty = gal_attr_get(d, x->node, GAL_A_type);
        int check = ty.data && (ty.len == 8 && !strncasecmp(ty.data, "checkbox", 8));
        int radio = ty.data && (ty.len == 5 && !strncasecmp(ty.data, "radio", 5));
        if (ty.data && ty.len == 6 && !strncasecmp(ty.data, "hidden", 6)) return;
        if (check || radio) {
            float r[4][2], k = radio ? (cb[2] - cb[0]) / 2 : 2 * sc;
            for (int i = 0; i < 4; i++) r[i][0] = r[i][1] = k;
            int on = gal_attr_get(d, x->node, GAL_A_checked).data != 0;
            pt_rrect(c, cb[0], cb[1], cb[2], cb[3], r, on ? 0xff1a73e8u : 0xff767676u);
            float in = sc;
            float ri[4][2];
            for (int i = 0; i < 4; i++) ri[i][0] = ri[i][1] = maxf(0, k - in);
            pt_rrect(c, cb[0] + in, cb[1] + in, cb[2] - in, cb[3] - in, ri, on ? 0xff1a73e8u : 0xffffffffu);
            if (on && radio) {
                float q = (cb[2] - cb[0]) * .3f;
                for (int i = 0; i < 4; i++) ri[i][0] = ri[i][1] = (cb[2] - cb[0]) / 2 - q;
                pt_rrect(c, cb[0] + q, cb[1] + q, cb[2] - q, cb[3] - q, ri, 0xffffffffu);
            } else if (on) pt_text(c, s->font, s->font_size * .9f, sc, cb[0] + sc, cb[3] - 2 * sc, "\xe2\x9c\x93", 3, 0xffffffffu);
            return;
        }
        // text-like controls: the value or the placeholder; buttons: the value centered
        gal_str v = gal_attr_get(d, x->node, GAL_A_value);
        int button = ty.data && ((ty.len == 6 && !strncasecmp(ty.data, "submit", 6)) || (ty.len == 6 && !strncasecmp(ty.data, "button", 6)) ||
                                 (ty.len == 5 && !strncasecmp(ty.data, "reset", 5)));
        uint32_t tc = pt_color(s->color, op);
        if (!v.data && button) v = (ty.len == 5) ? (gal_str)GAL_S("Reset") : (gal_str)GAL_S("Submit");
        if (!v.data && n->name == GAL_A_select) {
            // the selected option's text, else the first's
            int32_t pick = 0;
            for (int32_t q = x->node + 1; q < d->nnodes && d->nodes[q].parent >= x->node; q++) {
                int32_t a = q;
                int inside = 0;
                while (a > 0) { if (a == x->node) { inside = 1; break; } a = d->nodes[a].parent; }
                if (!inside) break;
                if (d->nodes[q].type == GAL_ELEMENT && d->nodes[q].name == GAL_A_option) {
                    if (!pick) pick = q;
                    if (gal_attr_get(d, q, GAL_A_selected).data) { pick = q; break; }
                }
            }
            if (pick && d->nodes[pick].first && d->nodes[d->nodes[pick].first].type == GAL_TEXT) v = d->nodes[d->nodes[pick].first].text;
        }
        if (!v.data && n->name == GAL_A_textarea && n->first && d->nodes[n->first].type == GAL_TEXT) v = d->nodes[n->first].text;
        if (!v.data || !v.len) { v = gal_attr_get(d, x->node, GAL_A_placeholder); tc = pt_color((gal_color){.46f, .46f, .46f, 1}, op); }
        if (!v.data || !v.len) return;
        gal_metrics m;
        font_metrics(0, s->font, s->font_size, &m);
        float tw = font_width(s->font, s->font_size, sc, v.data, v.len) * sc;
        float base = (cb[1] + cb[3]) / 2 + (m.ascent - m.descent) * sc / 2;
        if (n->name == GAL_A_textarea) base = cb[1] + m.ascent * sc;
        float tx = button ? (cb[0] + cb[2]) / 2 - tw / 2 : cb[0];
        gb_canvas save = *c;
        pt_clip(c, (int)floorf(cb[0]), (int)floorf(cb[1]), (int)ceilf(cb[2]), (int)ceilf(cb[3]));
        ptrdiff_t len = v.len;
        for (ptrdiff_t i = 0; i < len; i++) if (v.data[i] == '\n') { len = i; break; }
        pt_text(c, s->font, s->font_size, sc, tx, roundf(base), v.data, len, tc);
        if (n->name == GAL_A_select) {   // a chevron, as Chromium draws it
            c->cx1 = save.cx1;
            float cx = cb[2] - 7 * sc, cy = (cb[1] + cb[3]) / 2, w = 3.5f * sc, t = 1.3f * sc;
            float pv[] = {cx - w, cy - w / 2, cx - w + t, cy - w / 2 - t * .7f, cx, cy + w / 2 - t * 1.4f, cx + w - t, cy - w / 2 - t * .7f,
                          cx + w, cy - w / 2, cx, cy + w / 2};
            pt_poly(c, pv, 6, tc);
        }
        c->cx0 = save.cx0; c->cy0 = save.cy0; c->cx1 = save.cx1; c->cy1 = save.cy1;
    }
}

// ------------------------------------------------------------ painting order

typedef struct { int32_t box; int32_t z; int kind; } item;   // kind: see collect
enum { IT_BLOCK, IT_FLOAT, IT_INLINE, IT_TEXT, IT_REPLACED, IT_ATOMIC, IT_POS };
typedef struct { item *v; int n, cap; } items;

static void add(items *l, int32_t box, int32_t z, int kind)
{
    if (l->n == l->cap) { l->cap = l->cap ? 2 * l->cap : 64; l->v = realloc(l->v, (size_t)l->cap * sizeof *l->v); }
    l->v[l->n++] = (item){box, z, kind};
}


static int makes_context(P *P_, gal_box const *x)
{
    if (!is_element_box(x)) return 0;
    gal_cstyle const *s = x->style;
    if (s->position != GAL_POSITION_STATIC) return 1;
    if (s->nfilter || s->nbackdrop_filter || s->mix_blend_mode != GAL_BLEND_NORMAL ||
        s->isolation == GAL_ISOLATION_ISOLATE) return 1;
    if (s->opacity < 1) return 1;
    if (s->ntransform || s->translate[0].kind != GAL_L_NONE || s->rotate[4] != 0 || s->scale[3] != 0) return 1;
    if (s->clip_path) return 1;
    if (s->nmask_image > 1 || (s->nmask_image == 1 && s->mask_image[0].kind != GAL_IMAGE_NONE)) return 1;
    if (!s->z_auto && x->parent >= 0) {
        int pk = P_->d->boxes[x->parent].kind;
        if (pk == GAL_BOX_FLEX || pk == GAL_BOX_GRID) return 1;
    }
    return 0;
}

// A real stacking context, as opposed to the boxes painted atomically
// as if they were one (positioned boxes with z-index auto, floats, inline
// blocks): the z-indexed boxes inside those belong to the real context
// around them.
static int real_context(P *P_, gal_box const *x)
{
    if (!is_element_box(x)) return 0;
    gal_cstyle const *s = x->style;
    if (s->position == GAL_POSITION_FIXED || s->position == GAL_POSITION_STICKY) return 1;
    if (!s->z_auto && s->position != GAL_POSITION_STATIC) return 1;
    if (s->nfilter || s->nbackdrop_filter || s->mix_blend_mode != GAL_BLEND_NORMAL ||
        s->isolation == GAL_ISOLATION_ISOLATE) return 1;
    if (s->opacity < 1 || s->clip_path) return 1;
    if (s->ntransform || s->translate[0].kind != GAL_L_NONE || s->rotate[4] != 0 || s->scale[3] != 0) return 1;
    if (s->nmask_image > 1 || (s->nmask_image == 1 && s->mask_image[0].kind != GAL_IMAGE_NONE)) return 1;
    if (!s->z_auto && x->parent >= 0) {
        int pk = P_->d->boxes[x->parent].kind;
        if (pk == GAL_BOX_FLEX || pk == GAL_BOX_GRID) return 1;
    }
    return 0;
}

static int zof(gal_box const *x) { return x->style && !x->style->z_auto ? x->style->z_index : 0; }

// The real contexts with a z-index other than 0 inside an atomically
// painted box: they go to the enclosing real context's list.
static void hoist(P *P_, int32_t b, items *pos, int depth)
{
    gal_doc *d = P_->d;
    if (depth > GAL_MAX_DEPTH) return;
    for (int32_t c = d->boxes[b].first; c >= 0; c = d->boxes[c].next) {
        gal_box const *x = &d->boxes[c];
        if (real_context(P_, x)) { if (zof(x)) add(pos, c, zof(x), IT_POS); continue; }
        hoist(P_, c, pos, depth + 1);
    }
}

// pseudo: b is painted atomically (not a real context), so z-indexed
// real contexts inside it are left to the real context around it.
static void collect(P *P_, int32_t b, items *flow, items *floats, items *inl, items *pos, int pseudo)
{
    gal_doc *d = P_->d;
    for (int32_t c = d->boxes[b].first; c >= 0; c = d->boxes[c].next) {
        gal_box const *x = &d->boxes[c];
        if (makes_context(P_, x)) {
            int real = real_context(P_, x);
            if (real && pseudo && zof(x)) continue;
            add(pos, c, zof(x), IT_POS);
            if (!real && !pseudo) hoist(P_, c, pos, 0);
            continue;
        }
        if (x->flags & GAL_BF_FLOAT) { add(floats, c, 0, IT_FLOAT); if (!pseudo) hoist(P_, c, pos, 0); continue; }
        switch (x->kind) {
        case GAL_BOX_TEXT: case GAL_BOX_MARKER: add(inl, c, 0, IT_TEXT); break;
        case GAL_BOX_BR: break;
        case GAL_BOX_INLINE: add(inl, c, 0, IT_INLINE); collect(P_, c, flow, floats, inl, pos, pseudo); break;
        case GAL_BOX_REPLACED: add(x->flags & GAL_BF_INLINE ? inl : flow, c, 0, IT_REPLACED); break;
        default:
            if (x->flags & GAL_BF_INLINE) { add(inl, c, 0, IT_ATOMIC); if (!pseudo) hoist(P_, c, pos, 0); break; }
            add(flow, c, 0, IT_BLOCK);
            collect(P_, c, flow, floats, inl, pos, pseudo);
        }
    }
}

static void paint_context(P *P_, int32_t b, float op, int depth);

static void paint_item(P *P_, item const *it, float op, int depth)
{
    gal_doc *d = P_->d;
    switch (it->kind) {
    case IT_BLOCK: paint_box_decor(P_, it->box, op); break;
    case IT_INLINE: paint_frags(P_, it->box, op); break;
    case IT_TEXT: {
        gal_box const *x = &d->boxes[it->box];
        for (int32_t r = 0; r < x->nruns; r++) paint_run(P_, x->run + r, op);
        break;
    }
    case IT_REPLACED: paint_box_decor(P_, it->box, op); paint_replaced(P_, it->box, op); break;
    default: paint_context(P_, it->box, op, depth + 1); break;
    }
}

static int zcmp(void const *a, void const *b)
{
    item const *x = a, *y = b;
    return x->z != y->z ? (x->z < y->z ? -1 : 1) : (x->box < y->box ? -1 : x->box > y->box);
}

static void paint_outlines(P *P_, items const *l, float op)
{
    for (int i = 0; i < l->n; i++) {
        gal_box const *x = &P_->d->boxes[l->v[i].box];
        if (!is_element_box(x) || !clip_for(P_, l->v[i].box)) continue;
        if (x->style->outline_width <= 0 || x->style->outline_style == GAL_BORDERSTYLE_NONE) continue;
        float bb[4];
        if (x->kind == GAL_BOX_INLINE) {
            for (int32_t k = 0; k < x->nfrags; k++) {
                gal_frag const *f = &P_->d->frags[x->frag + k];
                box_rect(P_, l->v[i].box, f->x, f->y, f->w, f->h, bb);
                paint_outline(P_, x->style, bb, op);
            }
        } else {
            box_rect(P_, l->v[i].box, x->x, x->y, x->w, x->h, bb);
            paint_outline(P_, x->style, bb, op);
        }
    }
}

// Paint box b as a stacking context (or an atomic pseudo-context).
static void paint_context_(P *P_, int32_t b, float op, int depth);

// A box with mask layers: save what is under it, paint it and its
// descendants, then mix the painting with the saved backdrop by the mask's
// alpha (src-over is linear, so this equals compositing a masked group).
// 2D affine matrices {a, b, c, d, e, f}: x' = a x + c y + e, y' = b x + d y + f.
static void m_mul(float const l[6], float const r[6], float o[6])   // o = l after r
{
    float t[6] = { l[0] * r[0] + l[2] * r[1], l[1] * r[0] + l[3] * r[1],
                   l[0] * r[2] + l[2] * r[3], l[1] * r[2] + l[3] * r[3],
                   l[0] * r[4] + l[2] * r[5] + l[4], l[1] * r[4] + l[3] * r[5] + l[5] };
    memcpy(o, t, sizeof t);
}

static int m_inv(float const m[6], float o[6])
{
    float det = m[0] * m[3] - m[1] * m[2];
    if (fabsf(det) < 1e-9f) return 0;
    float id = 1 / det;
    float t[6] = { m[3] * id, -m[1] * id, -m[2] * id, m[0] * id,
                   (m[2] * m[5] - m[3] * m[4]) * id, (m[1] * m[4] - m[0] * m[5]) * id };
    memcpy(o, t, sizeof t);
    return 1;
}

static void paint_context_masked(P *P_, int32_t b, float op, int depth);

// A transformed stacking context: paint it untransformed into a layer
// (twice, over black and over white, which gives color and alpha with an
// opaque rasterizer), then draw the layer through the matrix, bilinear.

// ---- filters and blend modes (Filter Effects 1, Compositing 1) ----
// Buffers are premultiplied RGBA floats, 0..255 for color, 0..1 alpha.

static int filters_usable(gal_filterfn const *f, int n)
{
    for (int i = 0; i < n; i++) if (f[i].kind != GAL_FILTER_URL) return 1;
    return 0;
}

static float filters_margin(gal_filterfn const *f, int n)
{
    float m = 0;
    for (int i = 0; i < n; i++) {
        if (f[i].kind == GAL_FILTER_BLUR) m += 3 * f[i].v;
        if (f[i].kind == GAL_FILTER_DROP_SHADOW) m += 3 * f[i].shadow.blur + fabsf(f[i].shadow.x) + fabsf(f[i].shadow.y);
    }
    return m;
}

// one box blur pass of radius r along rows (dx 1) or columns, channel-wise
static void box_pass(float *F, float *tmp, int w, int h, int r, int horiz, int clampedge)
{
    int n = horiz ? w : h, lines = horiz ? h : w;
    ptrdiff_t step = horiz ? 4 : (ptrdiff_t)w * 4;
    float inv = 1.0f / (float)(2 * r + 1);
    for (int l = 0; l < lines; l++) {
        float *base = F + (horiz ? (ptrdiff_t)l * w * 4 : (ptrdiff_t)l * 4);
        for (int i = 0; i < n; i++) memcpy(tmp + 4 * i, base + i * step, 16);
        for (int ch = 0; ch < 4; ch++) {
            float acc = 0;
            for (int k = -r; k <= r; k++) {
                int q = k < 0 ? (clampedge ? 0 : -1) : k >= n ? (clampedge ? n - 1 : -1) : k;
                if (q >= 0) acc += tmp[4 * q + ch];
            }
            for (int i = 0; i < n; i++) {
                base[i * step + ch] = acc * inv;
                int out = i - r, in = i + r + 1;
                if (out < 0) { if (clampedge) acc -= tmp[ch]; }
                else acc -= tmp[4 * out + ch];
                if (in >= n) { if (clampedge) acc += tmp[4 * (n - 1) + ch]; }
                else acc += tmp[4 * in + ch];
            }
        }
    }
}

// a Gaussian of deviation sigma (px), as three box blurs
static void blur_buf(float *F, int w, int h, float sigma, int clampedge)
{
    if (sigma < 0.3f || w <= 0 || h <= 0) return;
    float *tmp = malloc((size_t)(w > h ? w : h) * 16);
    if (!tmp) return;
    float wi = sqrtf(12 * sigma * sigma / 3 + 1);
    int wl = (int)floorf(wi);
    if (!(wl & 1)) wl--;
    int wu = wl + 2;
    int mi = (int)roundf((12 * sigma * sigma - 3.0f * wl * wl - 12.0f * wl - 9) / (-4.0f * wl - 4));
    for (int k = 0; k < 3; k++) {
        int r = ((k < mi ? wl : wu) - 1) / 2;
        if (r < 1) continue;
        box_pass(F, tmp, w, h, r, 1, clampedge);
        box_pass(F, tmp, w, h, r, 0, clampedge);
    }
    free(tmp);
}

static void color_matrix(float *F, ptrdiff_t n, float const m[9])
{
    for (ptrdiff_t i = 0; i < n; i++) {
        float *p = F + 4 * i, r = p[0], g = p[1], b = p[2];
        p[0] = m[0] * r + m[1] * g + m[2] * b;
        p[1] = m[3] * r + m[4] * g + m[5] * b;
        p[2] = m[6] * r + m[7] * g + m[8] * b;
        float a = p[3] * 255;
        for (int c = 0; c < 3; c++) p[c] = clampf(p[c], 0, a);
    }
}

// apply a filter list to F (w x h), lengths scaled by sc
static void filters_apply(float *F, int w, int h, gal_filterfn const *f, int nf, float sc, int clampedge)
{
    ptrdiff_t n = (ptrdiff_t)w * h;
    for (int i = 0; i < nf; i++) {
        float v = f[i].v;
        switch (f[i].kind) {
        case GAL_FILTER_BLUR: blur_buf(F, w, h, v * sc, clampedge); break;
        case GAL_FILTER_OPACITY: for (ptrdiff_t k = 0; k < 4 * n; k++) F[k] *= v; break;
        case GAL_FILTER_BRIGHTNESS: case GAL_FILTER_CONTRAST: case GAL_FILTER_INVERT:
            for (ptrdiff_t k = 0; k < n; k++) {
                float *p = F + 4 * k, a = p[3] * 255;
                if (a <= 0) continue;
                for (int c = 0; c < 3; c++) {
                    float u = p[c] / a;   // unpremultiplied, 0..1
                    if (f[i].kind == GAL_FILTER_BRIGHTNESS) u *= v;
                    else if (f[i].kind == GAL_FILTER_CONTRAST) u = (u - .5f) * v + .5f;
                    else u = v * (1 - u) + (1 - v) * u;
                    p[c] = clampf(u, 0, 1) * a;
                }
            }
            break;
        case GAL_FILTER_GRAYSCALE: {
            float a = 1 - v, m[9] = {.2126f + .7874f * a, .7152f - .7152f * a, .0722f - .0722f * a,
                                     .2126f - .2126f * a, .7152f + .2848f * a, .0722f - .0722f * a,
                                     .2126f - .2126f * a, .7152f - .7152f * a, .0722f + .9278f * a};
            color_matrix(F, n, m);
            break;
        }
        case GAL_FILTER_SEPIA: {
            float a = 1 - v, m[9] = {.393f + .607f * a, .769f - .769f * a, .189f - .189f * a,
                                     .349f - .349f * a, .686f + .314f * a, .168f - .168f * a,
                                     .272f - .272f * a, .534f - .534f * a, .131f + .869f * a};
            color_matrix(F, n, m);
            break;
        }
        case GAL_FILTER_SATURATE: {
            float m[9] = {.213f + .787f * v, .715f - .715f * v, .072f - .072f * v,
                          .213f - .213f * v, .715f + .285f * v, .072f - .072f * v,
                          .213f - .213f * v, .715f - .715f * v, .072f + .928f * v};
            color_matrix(F, n, m);
            break;
        }
        case GAL_FILTER_HUE_ROTATE: {
            float r = v * 3.14159265f / 180, cs = cosf(r), sn = sinf(r);
            float m[9] = {.213f + cs * .787f - sn * .213f, .715f - cs * .715f - sn * .715f, .072f - cs * .072f + sn * .928f,
                          .213f - cs * .213f + sn * .143f, .715f + cs * .285f + sn * .140f, .072f - cs * .072f - sn * .283f,
                          .213f - cs * .213f - sn * .787f, .715f - cs * .715f + sn * .715f, .072f + cs * .928f + sn * .072f};
            color_matrix(F, n, m);
            break;
        }
        case GAL_FILTER_DROP_SHADOW: {
            gal_shadow const *sh = &f[i].shadow;
            float *S = malloc((size_t)n * 16);
            if (!S) break;
            int dx = (int)roundf(sh->x * sc), dy = (int)roundf(sh->y * sc);
            float ca = clampf(sh->color.a, 0, 1);
            float cr = clampf(sh->color.r, 0, 1) * 255, cg = clampf(sh->color.g, 0, 1) * 255, cbl = clampf(sh->color.b, 0, 1) * 255;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    int sx = x - dx, sy = y - dy;
                    float a = sx >= 0 && sy >= 0 && sx < w && sy < h ? F[4 * ((ptrdiff_t)sy * w + sx) + 3] * ca : 0;
                    float *q = S + 4 * ((ptrdiff_t)y * w + x);
                    q[0] = cr * a; q[1] = cg * a; q[2] = cbl * a; q[3] = a;
                }
            blur_buf(S, w, h, sh->blur * sc / 2, 0);
            for (ptrdiff_t k = 0; k < n; k++) {
                float *p = F + 4 * k, *q = S + 4 * k, ia = 1 - p[3];
                for (int c = 0; c < 4; c++) p[c] += q[c] * ia;
            }
            free(S);
            break;
        }
        default: break;
        }
    }
}

static float lum_(float const c[3]) { return .3f * c[0] + .59f * c[1] + .11f * c[2]; }
static void clipcolor_(float c[3])
{
    float l = lum_(c), n = minf(c[0], minf(c[1], c[2])), x = maxf(c[0], maxf(c[1], c[2]));
    for (int i = 0; i < 3; i++) {
        if (n < 0) c[i] = l + (c[i] - l) * l / (l - n);
        if (x > 1) c[i] = l + (c[i] - l) * (1 - l) / (x - l);
    }
}
static void setlum_(float c[3], float l) { float d = l - lum_(c); for (int i = 0; i < 3; i++) c[i] += d; clipcolor_(c); }
static float sat_(float const c[3]) { return maxf(c[0], maxf(c[1], c[2])) - minf(c[0], minf(c[1], c[2])); }
static void setsat_(float c[3], float s)
{
    int mx = 0, mn = 0;
    for (int i = 1; i < 3; i++) { if (c[i] > c[mx]) mx = i; if (c[i] < c[mn]) mn = i; }
    if (mx == mn) { c[0] = c[1] = c[2] = 0; return; }
    int md = 3 - mx - mn;
    c[md] = (c[md] - c[mn]) * s / (c[mx] - c[mn]);
    c[mx] = s;
    c[mn] = 0;
}

// B(cb, cs) for one channel, 0..1
static float blend1_(int mode, float b, float s)
{
    switch (mode) {
    case GAL_BLEND_MULTIPLY: return b * s;
    case GAL_BLEND_SCREEN: return b + s - b * s;
    case GAL_BLEND_OVERLAY: return blend1_(GAL_BLEND_HARD_LIGHT, s, b);
    case GAL_BLEND_DARKEN: return minf(b, s);
    case GAL_BLEND_LIGHTEN: return maxf(b, s);
    case GAL_BLEND_COLOR_DODGE: return b <= 0 ? 0 : s >= 1 ? 1 : minf(1, b / (1 - s));
    case GAL_BLEND_COLOR_BURN: return b >= 1 ? 1 : s <= 0 ? 0 : 1 - minf(1, (1 - b) / s);
    case GAL_BLEND_HARD_LIGHT: return s <= .5f ? b * 2 * s : blend1_(GAL_BLEND_SCREEN, b, 2 * s - 1);
    case GAL_BLEND_SOFT_LIGHT: {
        if (s <= .5f) return b - (1 - 2 * s) * b * (1 - b);
        float d = b <= .25f ? ((16 * b - 12) * b + 4) * b : sqrtf(b);
        return b + (2 * s - 1) * (d - b);
    }
    case GAL_BLEND_DIFFERENCE: return fabsf(b - s);
    case GAL_BLEND_EXCLUSION: return b + s - 2 * b * s;
    case GAL_BLEND_PLUS_LIGHTER: return minf(1, b + s);
    default: return s;
    }
}

// the blended color of source cs over opaque backdrop cb (both 0..1)
static void blend_px(int mode, float const cb[3], float const cs[3], float out[3])
{
    float t[3];
    switch (mode) {
    case GAL_BLEND_HUE: memcpy(t, cs, sizeof t); setsat_(t, sat_(cb)); setlum_(t, lum_(cb)); break;
    case GAL_BLEND_SATURATION: memcpy(t, cb, sizeof t); setsat_(t, sat_(cs)); setlum_(t, lum_(cb)); break;
    case GAL_BLEND_COLOR: memcpy(t, cs, sizeof t); setlum_(t, lum_(cb)); break;
    case GAL_BLEND_LUMINOSITY: memcpy(t, cb, sizeof t); setlum_(t, lum_(cs)); break;
    default: for (int i = 0; i < 3; i++) t[i] = blend1_(mode, cb[i], cs[i]);
    }
    memcpy(out, t, sizeof t);
}

// backdrop-filter: filter what is already painted under the border box
static void paint_backdrop(P *P_, int32_t b)
{
    gal_box const *x = &P_->d->boxes[b];
    gal_cstyle const *s = x->style;
    gb_canvas *c = P_->c;
    float bb[4], sc = P_->scale;
    box_rect(P_, b, x->x, x->y, x->w, x->h, bb);
    float m = filters_margin(s->backdrop_filter, s->nbackdrop_filter) * sc;
    int x0 = (int)floorf(maxf(bb[0] - m, (float)c->cx0)), y0 = (int)floorf(maxf(bb[1] - m, (float)c->cy0));
    int x1 = (int)ceilf(minf(bb[2] + m, (float)c->cx1)), y1 = (int)ceilf(minf(bb[3] + m, (float)c->cy1));
    if (x1 <= x0 || y1 <= y0 || (ptrdiff_t)(x1 - x0) * (y1 - y0) > 16 << 20) return;
    int w = x1 - x0, h = y1 - y0;
    float *F = malloc((size_t)w * h * 16);
    if (!F) return;
    for (int y = 0; y < h; y++)
        for (int i = 0; i < w; i++) {
            uint32_t p = c->px[(ptrdiff_t)(y0 + y) * c->stride + x0 + i];
            float *q = F + 4 * ((ptrdiff_t)y * w + i);
            q[0] = (float)(p >> 16 & 255); q[1] = (float)(p >> 8 & 255); q[2] = (float)(p & 255); q[3] = 1;
        }
    filters_apply(F, w, h, s->backdrop_filter, s->nbackdrop_filter, sc, 1);
    float r[4][2];
    radii_of(s, x->w, x->h, sc, r);
    int ix0 = (int)floorf(maxf(bb[0], (float)c->cx0)), iy0 = (int)floorf(maxf(bb[1], (float)c->cy0));
    int ix1 = (int)ceilf(minf(bb[2], (float)c->cx1)), iy1 = (int)ceilf(minf(bb[3], (float)c->cy1));
    for (int Y = iy0; Y < iy1; Y++)
        for (int X = ix0; X < ix1; X++) {
            float cov = rr_cover(X, Y, bb[0], bb[1], bb[2], bb[3], r);
            if (cov <= 0) continue;
            uint32_t *d = &c->px[(ptrdiff_t)Y * c->stride + X], o = 0xff000000u;
            float const *q = F + 4 * ((ptrdiff_t)(Y - y0) * w + (X - x0));
            float ia = 1 - q[3];   // an opacity() filter leaves the backdrop partly
            for (int sh = 16, ch = 0; ch < 3; ch++, sh -= 8) {
                float old = (float)(*d >> sh & 255), nv = q[ch] + old * ia;
                o |= (uint32_t)clampf(old + (nv - old) * cov + .5f, 0, 255) << sh;
            }
            *d = o;
        }
    free(F);
}

static void paint_context(P *P_, int32_t b, float op, int depth)
{
    float tm[6];
    gal_box const *x = &P_->d->boxes[b];
    if (b == P_->tbox || !is_element_box(x)) { paint_context_masked(P_, b, op, depth); return; }
    int tr = gal_box_transform(P_->d, b, tm) == 1;
    float gop = x->style->opacity;   // group opacity: applied to the layer as a whole
    gal_clipshape cs;
    float cpts[2 * 256];
    int ck = x->style->clip_path ? gal_box_clip(P_->d, b, &cs, cpts, 256) : 0;
    gal_cstyle const *xs = x->style;
    int filt = filters_usable(xs->filter, xs->nfilter);
    int blend = xs->mix_blend_mode != GAL_BLEND_NORMAL;
    if (!tr && filters_usable(xs->backdrop_filter, xs->nbackdrop_filter) && clip_for(P_, b)) paint_backdrop(P_, b);
    if (!tr && !ck && !filt && !blend && !(gop < 1 && gop > 0.003f)) { paint_context_masked(P_, b, op, depth); return; }
    if (!tr) memcpy(tm, P_->tm, sizeof tm);
    gb_canvas *c = P_->c;
    // the matrix relative to the canvas, in device px: S (inv(P.tm) tm) S^-1
    float rel[6], inv[6], dev[6], devinv[6];
    if (!m_inv(P_->tm, inv)) return;
    m_mul(inv, tm, rel);
    float sc = P_->scale, ox = ox_of(P_, b), oy = oy_of(P_, b);
    // device = page * sc + o: dev = S rel S^-1
    float S[6] = {sc, 0, 0, sc, ox, oy}, Si[6] = {1 / sc, 0, 0, 1 / sc, -ox / sc, -oy / sc};
    m_mul(rel, Si, dev);
    m_mul(S, dev, dev);
    if (!m_inv(dev, devinv)) return;
    // what is visible: the canvas clip of the viewport
    int cx0 = P_->vx0, cy0 = P_->vy0, cx1 = P_->vx1, cy1 = P_->vy1;
    if (!clip_for(P_, b)) return;
    // the transformed box's own clip (its ancestors' overflow) holds in
    // the transformed space too, roughly: use it to bound the output
    cx0 = c->cx0 > cx0 ? c->cx0 : cx0; cy0 = c->cy0 > cy0 ? c->cy0 : cy0;
    cx1 = c->cx1 < cx1 ? c->cx1 : cx1; cy1 = c->cy1 < cy1 ? c->cy1 : cy1;
    if (cx1 <= cx0 || cy1 <= cy0) return;
    // the layer: the visible area mapped back, bounded
    float lx0 = 1e30f, ly0 = 1e30f, lx1 = -1e30f, ly1 = -1e30f;
    for (int k = 0; k < 4; k++) {
        float X = (float)(k & 1 ? cx1 : cx0), Y = (float)(k & 2 ? cy1 : cy0);
        float u = devinv[0] * X + devinv[2] * Y + devinv[4], v = devinv[1] * X + devinv[3] * Y + devinv[5];
        lx0 = minf(lx0, u); ly0 = minf(ly0, v); lx1 = maxf(lx1, u); ly1 = maxf(ly1, v);
    }
    // and the box's ink, roughly: its overflow area and room for shadows
    {
        float m = 48 + (filt ? filters_margin(xs->filter, xs->nfilter) : 0);
        for (int i = 0; i < x->style->nbox_shadow; i++) {
            gal_shadow const *sh = &x->style->box_shadow[i];
            if (sh->inset) continue;
            m = maxf(m, fabsf(sh->x) + fabsf(sh->y) + sh->spread + 2 * sh->blur + 2);
        }
        float ex0 = minf(x->x, x->ox) - m, ey0 = minf(x->y, x->oy) - m;
        float ex1 = maxf(x->x + x->w, x->ox + x->ow) + m, ey1 = maxf(x->y + x->h, x->oy + x->oh) + m;
        if (ck == GAL_CLIP_INSET || ck == GAL_CLIP_BOX) {
            ex0 = maxf(ex0, cs.x); ey0 = maxf(ey0, cs.y); ex1 = minf(ex1, cs.x + cs.w); ey1 = minf(ey1, cs.y + cs.h);
        } else if (ck == GAL_CLIP_CIRCLE || ck == GAL_CLIP_ELLIPSE) {
            ex0 = maxf(ex0, cs.cx - cs.rx); ey0 = maxf(ey0, cs.cy - cs.ry); ex1 = minf(ex1, cs.cx + cs.rx); ey1 = minf(ey1, cs.cy + cs.ry);
        }
        lx0 = maxf(lx0, ex0 * sc + ox); ly0 = maxf(ly0, ey0 * sc + oy);
        lx1 = minf(lx1, ex1 * sc + ox); ly1 = minf(ly1, ey1 * sc + oy);
        if (lx1 <= lx0 || ly1 <= ly0) return;
    }
    int L0 = (int)floorf(lx0) - 1, T0 = (int)floorf(ly0) - 1, L1 = (int)ceilf(lx1) + 1, T1 = (int)ceilf(ly1) + 1;
    if (L1 - L0 > 4096) { int m = (L0 + L1) / 2; L0 = m - 2048; L1 = m + 2048; }
    if (T1 - T0 > 4096) { int m = (T0 + T1) / 2; T0 = m - 2048; T1 = m + 2048; }
    int w = L1 - L0, h = T1 - T0;
    if (w <= 0 || h <= 0) return;
    uint32_t *K = malloc((size_t)w * h * 4), *W = malloc((size_t)w * h * 4);
    if (!K || !W) { free(K); free(W); return; }
    for (ptrdiff_t i = 0; i < (ptrdiff_t)w * h; i++) { K[i] = 0xff000000u; W[i] = 0xffffffffu; }
    for (int pass = 0; pass < 2; pass++) {
        uint32_t *buf = pass ? W : K;
        gb_canvas lc = {buf - ((ptrdiff_t)T0 * w + L0), L1, T1, w, L0, T0, L1, T1};
        P lp = *P_;
        lp.c = &lc;
        lp.vx0 = L0; lp.vy0 = T0; lp.vx1 = L1; lp.vy1 = T1;
        memcpy(lp.tm, tm, sizeof lp.tm);
        lp.tbox = b;
        paint_context(&lp, b, gop < 1 ? op / gop : op, depth);   // opaque inside: the group fades as one
    }
    // the layer as premultiplied RGBA: alpha from the two passes, color the
    // pass over black
    float *F = malloc((size_t)w * h * 16);
    if (!F) { free(K); free(W); return; }
    for (ptrdiff_t i = 0; i < (ptrdiff_t)w * h; i++) {
        uint32_t k = K[i], wh = W[i];
        float a = 1 - ((float)(wh & 255) - (float)(k & 255)) / 255;
        float a2 = 1 - ((float)(wh >> 8 & 255) - (float)(k >> 8 & 255)) / 255;
        float a3 = 1 - ((float)(wh >> 16 & 255) - (float)(k >> 16 & 255)) / 255;
        float *q = F + 4 * i;
        q[0] = (float)(k >> 16 & 255); q[1] = (float)(k >> 8 & 255); q[2] = (float)(k & 255);
        q[3] = clampf((a + a2 + a3) / 3, 0, 1);
    }
    free(K); free(W);
    if (filt) filters_apply(F, w, h, xs->filter, xs->nfilter, sc, 0);
    // clip-path: a coverage mask over the layer (in its untransformed space)
    uint8_t *mask = 0;
    if (ck) {
        mask = calloc((size_t)w * h, 1);
        if (mask) {
            if (ck == GAL_CLIP_POLYGON) {
                int np = cs.npts < 256 ? cs.npts : 256;
                for (int y = 0; y < h; y++)
                    for (int xx = 0; xx < w; xx++) {
                        int in = 0;
                        for (int sy = 0; sy < 4; sy++)
                            for (int sx = 0; sx < 4; sx++) {
                                float px = ((float)(xx + L0) + (sx + .5f) / 4 - ox) / sc, py = ((float)(y + T0) + (sy + .5f) / 4 - oy) / sc;
                                int wn = 0, cross = 0;
                                for (int i = 0, j = np - 1; i < np; j = i++) {
                                    float xi = cpts[2 * i], yi = cpts[2 * i + 1], xj = cpts[2 * j], yj = cpts[2 * j + 1];
                                    if ((yi > py) != (yj > py)) {
                                        float xc = xj + (py - yj) * (xi - xj) / (yi - yj);
                                        if (px < xc) { cross++; wn += yi > yj ? 1 : -1; }
                                    }
                                }
                                in += cs.evenodd ? (cross & 1) : wn != 0;
                            }
                        mask[(ptrdiff_t)y * w + xx] = (uint8_t)(in * 255 / 16);
                    }
            } else {
                float rx0, ry0, rx1, ry1, rr[4][2];
                if (ck == GAL_CLIP_CIRCLE || ck == GAL_CLIP_ELLIPSE) {
                    rx0 = cs.cx - cs.rx; ry0 = cs.cy - cs.ry; rx1 = cs.cx + cs.rx; ry1 = cs.cy + cs.ry;
                    for (int i = 0; i < 4; i++) { rr[i][0] = cs.rx * sc; rr[i][1] = cs.ry * sc; }
                } else {
                    rx0 = cs.x; ry0 = cs.y; rx1 = cs.x + cs.w; ry1 = cs.y + cs.h;
                    for (int i = 0; i < 4; i++) { rr[i][0] = cs.radii[i][0] * sc; rr[i][1] = cs.radii[i][1] * sc; }
                }
                float X0 = rx0 * sc + ox, Y0 = ry0 * sc + oy, X1 = rx1 * sc + ox, Y1 = ry1 * sc + oy;
                for (int y = 0; y < h; y++)
                    for (int xx = 0; xx < w; xx++)
                        mask[(ptrdiff_t)y * w + xx] = (uint8_t)(rr_cover(xx + L0, y + T0, X0, Y0, X1, Y1, rr) * 255 + .5f);
            }
        }
    }
    // draw: each canvas pixel in the layer's image, sampled back
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
    for (int k = 0; k < 4; k++) {
        float U = (float)(k & 1 ? L1 : L0), V = (float)(k & 2 ? T1 : T0);
        float X = dev[0] * U + dev[2] * V + dev[4], Y = dev[1] * U + dev[3] * V + dev[5];
        bx0 = minf(bx0, X); by0 = minf(by0, Y); bx1 = maxf(bx1, X); by1 = maxf(by1, Y);
    }
    int X0 = (int)floorf(maxf(bx0, (float)cx0)), Y0 = (int)floorf(maxf(by0, (float)cy0));
    int X1 = (int)ceilf(minf(bx1, (float)cx1)), Y1 = (int)ceilf(minf(by1, (float)cy1));
    for (int Y = Y0; Y < Y1; Y++) {
        uint32_t *row = c->px + (ptrdiff_t)Y * c->stride;
        for (int X = X0; X < X1; X++) {
            float u = devinv[0] * (X + .5f) + devinv[2] * (Y + .5f) + devinv[4] - .5f - (float)L0;
            float v = devinv[1] * (X + .5f) + devinv[3] * (Y + .5f) + devinv[5] - .5f - (float)T0;
            if (u < -1 || v < -1 || u >= w || v >= h) continue;
            int iu = (int)floorf(u), iv = (int)floorf(v);
            float fu = u - (float)iu, fv = v - (float)iv;
            float acc[4] = {0, 0, 0, 0};   // premultiplied r g b, alpha
            for (int q = 0; q < 4; q++) {
                int su = iu + (q & 1), sv = iv + (q >> 1);
                if (su < 0 || sv < 0 || su >= w || sv >= h) continue;
                float wt = (q & 1 ? fu : 1 - fu) * (q >> 1 ? fv : 1 - fv);
                float const *f = F + 4 * ((ptrdiff_t)sv * w + su);
                if (mask) wt *= (float)mask[(ptrdiff_t)sv * w + su] / 255;
                acc[0] += wt * f[0]; acc[1] += wt * f[1]; acc[2] += wt * f[2]; acc[3] += wt * f[3];
            }
            if (gop < 1) for (int q = 0; q < 4; q++) acc[q] *= gop;
            if (acc[3] <= 0.002f) continue;
            uint32_t d = row[X], o = 0xff000000u;
            if (blend) {
                float cb[3] = {(float)(d >> 16 & 255) / 255, (float)(d >> 8 & 255) / 255, (float)(d & 255) / 255}, cs[3], bl[3];
                for (int q = 0; q < 3; q++) cs[q] = clampf(acc[q] / (255 * acc[3]), 0, 1);
                blend_px(xs->mix_blend_mode, cb, cs, bl);
                for (int q = 0; q < 3; q++) acc[q] = bl[q] * 255 * acc[3];
            }
            float ia = 1 - acc[3];
            o |= (uint32_t)clampf(acc[0] + (float)(d >> 16 & 255) * ia + .5f, 0, 255) << 16;
            o |= (uint32_t)clampf(acc[1] + (float)(d >> 8 & 255) * ia + .5f, 0, 255) << 8;
            o |= (uint32_t)clampf(acc[2] + (float)(d & 255) * ia + .5f, 0, 255);
            row[X] = o;
        }
    }
    free(F); free(mask);
}

static void paint_context_masked(P *P_, int32_t b, float op, int depth)
{
    gal_box const *x = &P_->d->boxes[b];
    gal_cstyle const *s = x->style;
    int masked = is_element_box(x) && (s->nmask_image > 1 || (s->nmask_image == 1 && s->mask_image[0].kind != GAL_IMAGE_NONE));
    if (!masked) { paint_context_(P_, b, op, depth); return; }
    if (!clip_for(P_, b)) return;
    gb_canvas *c = P_->c;
    float bb[4];
    box_rect(P_, b, x->x, x->y, x->w, x->h, bb);
    int x0 = (int)floorf(maxf(bb[0], (float)c->cx0)), y0 = (int)floorf(maxf(bb[1], (float)c->cy0));
    int x1 = (int)ceilf(minf(bb[2], (float)c->cx1)), y1 = (int)ceilf(minf(bb[3], (float)c->cy1));
    if (x1 <= x0 || y1 <= y0) return;
    int w = x1 - x0, h = y1 - y0;
    uint32_t *back = malloc((size_t)w * h * 4), *mask = malloc((size_t)w * h * 4);
    if (!back || !mask) { free(back); free(mask); paint_context_(P_, b, op, depth); return; }
    for (int y = 0; y < h; y++) memcpy(back + (ptrdiff_t)y * w, c->px + (ptrdiff_t)(y0 + y) * c->stride + x0, (size_t)w * 4);
    paint_context_(P_, b, op, depth);
    // the mask's alpha: its layers painted like backgrounds, white on black
    for (ptrdiff_t i = 0; i < (ptrdiff_t)w * h; i++) mask[i] = 0xff000000u;
    gb_canvas mc = {mask - ((ptrdiff_t)y0 * w + x0), x1, y1, w, x0, y0, x1, y1};
    gal_cstyle ms = *s;
    ms.background_color = (gal_color){0, 0, 0, 0};
    ms.background_image = s->mask_image; ms.nbackground_image = s->nmask_image;
    ms.background_position = s->mask_position; ms.nbackground_position = s->nmask_position;
    ms.background_size = s->mask_size; ms.nbackground_size = s->nmask_size;
    ms.background_repeat = s->mask_repeat; ms.nbackground_repeat = s->nmask_repeat;
    ms.background_origin = s->mask_origin; ms.nbackground_origin = s->nmask_origin;
    ms.background_clip = s->mask_clip; ms.nbackground_clip = s->nmask_clip;
    ms.nbackground_attachment = 0;
    float bw[4], pd[4], r[4][2] = {{0}};
    for (int i = 0; i < 4; i++) { bw[i] = x->border[i] * P_->scale; pd[i] = x->padding[i]; }
    P mp = *P_;
    mp.c = &mc;
    mp.vx0 = x0; mp.vy0 = y0; mp.vx1 = x1; mp.vy1 = y1;
    int32_t savedcanvas = P_->p->canvasbox;
    P_->p->canvasbox = -1;
    alpha_mode = 1;
    paint_bg_layers(&mp, b, &ms, bb, bw, pd, r, 1, 0);
    alpha_mode = 0;
    P_->p->canvasbox = savedcanvas;
    for (int y = 0; y < h; y++) {
        uint32_t *row = c->px + (ptrdiff_t)(y0 + y) * c->stride + x0, *bk = back + (ptrdiff_t)y * w, *mk = mask + (ptrdiff_t)y * w;
        for (int i = 0; i < w; i++) {
            uint32_t a = mk[i] & 255, p = row[i], q = bk[i], o = 0xff000000u;
            for (int sh = 0; sh < 24; sh += 8) {
                int pv = (int)(p >> sh & 255), qv = (int)(q >> sh & 255);
                o |= (uint32_t)(qv + ((pv - qv) * (int)a + 127) / 255) << sh;
            }
            row[i] = o;
        }
    }
    free(back);
    free(mask);
}

// A scroll container shows where it is scrolled to: a thin bar.
static void paint_scrollbar(P *P_, int32_t b)
{
    gal_box const *x = &P_->d->boxes[b];
    if ((x->flags & GAL_BF_SCROLL) && x->style && (x->style->overflow_y == GAL_OVERFLOW_AUTO || x->style->overflow_y == GAL_OVERFLOW_SCROLL)) {
        float mx, my;
        page_scroll_range(P_->p, b, &mx, &my);
        if (my > .5f && clip_for(P_, b)) {
            float bb[4], sc = P_->scale;
            box_rect(P_, b, x->x + x->border[3], x->y + x->border[0], x->w - x->border[1] - x->border[3], x->h - x->border[0] - x->border[2], bb);
            float vh = bb[3] - bb[1], th = maxf(vh * vh / (vh + my * sc), 12 * sc);
            float ty = bb[1] + (vh - th) * P_->p->bscroll[b][1] / my, r[4][2];
            for (int k = 0; k < 4; k++) r[k][0] = r[k][1] = 2 * sc;
            pt_rrect(P_->c, bb[2] - 6 * sc, ty, bb[2] - 2 * sc, ty + th, r, 0x66000000u);
        }
    }
}

static void paint_context_(P *P_, int32_t b, float op, int depth)
{
    gal_doc *d = P_->d;
    gal_box const *x = &d->boxes[b];
    if (depth > GAL_MAX_DEPTH + 8) return;
    if (is_element_box(x)) op *= x->style->opacity;
    if (op <= 0.003f) return;
    items flow = {0}, floats = {0}, inl = {0}, pos = {0};
    int rmark = R_npend;
    collect(P_, b, &flow, &floats, &inl, &pos, b != 0 && !real_context(P_, x));
    if (pos.n > 1) qsort(pos.v, (size_t)pos.n, sizeof *pos.v, zcmp);
    // the box itself
    if (x->kind == GAL_BOX_INLINE) paint_frags(P_, b, op);
    else if (x->kind == GAL_BOX_TEXT || x->kind == GAL_BOX_MARKER) { item it = {b, 0, IT_TEXT}; paint_item(P_, &it, op, depth); }
    else {
        paint_box_decor(P_, b, op);
        if (x->kind == GAL_BOX_REPLACED) paint_replaced(P_, b, op);
    }
    int i = 0;
    for (; i < pos.n && pos.v[i].z < 0; i++) paint_context(P_, pos.v[i].box, op, depth + 1);
    for (int k = 0; k < flow.n; k++) paint_item(P_, &flow.v[k], op, depth);
    for (int k = 0; k < floats.n; k++) paint_context(P_, floats.v[k].box, op, depth + 1);
    for (int k = 0; k < inl.n; k++) paint_item(P_, &inl.v[k], op, depth);
    for (; i < pos.n; i++) paint_context(P_, pos.v[i].box, op, depth + 1);
    while (R_npend > rmark) rclip_end(P_->c, &R_pend[--R_npend]);
    if (P_->v->scrollbars) {
        paint_scrollbar(P_, b);
        for (int k = 0; k < flow.n; k++) paint_scrollbar(P_, flow.v[k].box);
    }
    items self = {0};
    add(&self, b, 0, 0);
    paint_outlines(P_, &self, op);
    paint_outlines(P_, &flow, op);
    paint_outlines(P_, &inl, op);
    free(self.v); free(flow.v); free(floats.v); free(inl.v); free(pos.v);
}

// ------------------------------------------------------------ debug views

static void overlay_node(P *P_, int32_t node)
{
    gal_doc *d = P_->d;
    gb_canvas *c = P_->c;
    float s = P_->scale;
    for (int32_t b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        if (x->node != node || (x->flags & GAL_BF_ANON)) continue;
        c->cx0 = P_->vx0; c->cy0 = P_->vy0; c->cx1 = P_->vx1; c->cy1 = P_->vy1;
        int nf = x->kind == GAL_BOX_INLINE ? x->nfrags : 1;
        for (int k = 0; k < nf; k++) {
            float X = x->x, Y = x->y, W = x->w, H = x->h;
            if (x->kind == GAL_BOX_INLINE && x->nfrags) {
                gal_frag const *f = &d->frags[x->frag + k];
                X = f->x; Y = f->y; W = f->w; H = f->h;
            }
            float bb[4], mb[4], pb[4], cb[4];
            box_rect(P_, b, X, Y, W, H, bb);
            mb[0] = bb[0] - x->margin[3] * s; mb[1] = bb[1] - x->margin[0] * s; mb[2] = bb[2] + x->margin[1] * s; mb[3] = bb[3] + x->margin[2] * s;
            pb[0] = bb[0] + x->border[3] * s; pb[1] = bb[1] + x->border[0] * s; pb[2] = bb[2] - x->border[1] * s; pb[3] = bb[3] - x->border[2] * s;
            cb[0] = pb[0] + x->padding[3] * s; cb[1] = pb[1] + x->padding[0] * s; cb[2] = pb[2] - x->padding[1] * s; cb[3] = pb[3] - x->padding[2] * s;
            // as DevTools: margin orange, border yellow, padding green, content blue
            uint32_t cm = 0x88f6b26bu, cbd = 0x88fddd9bu, cp = 0x88c3d08bu, cc = 0x888cb6c0u;
            pt_rect(c, mb[0], mb[1], mb[2], bb[1], cm); pt_rect(c, mb[0], bb[3], mb[2], mb[3], cm);
            pt_rect(c, mb[0], bb[1], bb[0], bb[3], cm); pt_rect(c, bb[2], bb[1], mb[2], bb[3], cm);
            pt_rect(c, bb[0], bb[1], bb[2], pb[1], cbd); pt_rect(c, bb[0], pb[3], bb[2], bb[3], cbd);
            pt_rect(c, bb[0], pb[1], pb[0], pb[3], cbd); pt_rect(c, pb[2], pb[1], bb[2], pb[3], cbd);
            pt_rect(c, pb[0], pb[1], pb[2], cb[1], cp); pt_rect(c, pb[0], cb[3], pb[2], pb[3], cp);
            pt_rect(c, pb[0], cb[1], cb[0], cb[3], cp); pt_rect(c, cb[2], cb[1], pb[2], cb[3], cp);
            pt_rect(c, cb[0], cb[1], cb[2], cb[3], cc);
        }
    }
}

static void outline_all(P *P_)
{
    gal_doc *d = P_->d;
    static uint32_t const kc[] = {0xcc1f77b4u, 0xccd62728u, 0x99999999u, 0xcc2ca02cu, 0xcc9467bdu,
                                  0xcc8c564bu, 0xcce377c2u, 0xcc7f7f7fu, 0xccbcbd22u, 0xcc17becfu};
    for (int32_t b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        if (x->kind == GAL_BOX_TEXT) continue;
        P_->c->cx0 = P_->vx0; P_->c->cy0 = P_->vy0; P_->c->cx1 = P_->vx1; P_->c->cy1 = P_->vy1;
        float bb[4];
        box_rect(P_, b, x->x, x->y, x->w, x->h, bb);
        pt_frame(P_->c, bb[0], bb[1], bb[2], bb[3], 1, kc[x->kind % 10]);
    }
}

static void paint_highlights(P *P_)
{
    gb_view const *v = P_->v;
    gal_doc *d = P_->d;
    for (int i = 0; i < v->nhl; i++) {
        int32_t r = v->hl_run[i];
        if (r < 0 || r >= d->nruns) continue;
        gal_run const *u = &d->runs[r];
        if (u->box < 0 || !clip_for(P_, u->box)) continue;
        float sc = P_->scale, ox = ox_of(P_, u->box), oy = oy_of(P_, u->box);
        float a = font_width(u->font, u->size, sc, u->text.data, v->hl_off[i]);
        float b = font_width(u->font, u->size, sc, u->text.data, v->hl_off[i] + v->hl_len[i]);
        pt_rect(P_->c, ox + (u->x + a) * sc, oy + u->y * sc, ox + (u->x + b) * sc, oy + (u->y + u->h) * sc,
                i == v->hl_cur ? 0x99ff9632u : 0x77ffe100u);
    }
}

void page_paint(gb_page *p, gb_canvas *c, gb_view const *v)
{
    double t0 = gb_now();
    P P_ = {p, p->doc, c, v, p->scale, v->ox, v->oy, v->ox + v->w, v->oy + v->h, {1, 0, 0, 1, 0, 0}, -1};
    if (P_.vx0 < 0) P_.vx0 = 0;
    if (P_.vy0 < 0) P_.vy0 = 0;
    if (P_.vx1 > c->w) P_.vx1 = c->w;
    if (P_.vy1 > c->h) P_.vy1 = c->h;
    gb_canvas save = *c;
    c->cx0 = P_.vx0; c->cy0 = P_.vy0; c->cx1 = P_.vx1; c->cy1 = P_.vy1;
    pt_fill(c, pt_color(p->canvas, 1));
    if (p->doc && p->doc->nboxes) {
        for (int32_t b = 0; b < p->doc->nboxes; b++)
            if (p->doc->boxes[b].parent < 0) paint_context(&P_, b, 1, 0);
        if (v->nhl) paint_highlights(&P_);
        if (v->outlines) outline_all(&P_);
        if (v->hover > 0) overlay_node(&P_, v->hover);
    }
    c->cx0 = save.cx0; c->cy0 = save.cy0; c->cx1 = save.cx1; c->cy1 = save.cy1;
    p->t.paint = (gb_now() - t0) * 1000;
}
