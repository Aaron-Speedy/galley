// Unlicense (public domain): see LICENSE in the repository root
//
// galley-browser: the entry point. With a window (SDL3) it is the
// browser; the headless modes never touch the display:
//
//   --shot URL OUT.png    render a page (or with --chrome, the whole
//                         browser) to a PNG
//   --script FILE         drive the browser with scripted input, headless
//   --layout URL          print Galley's box tree
//   --times URL           print Galley's timings for a page
#include "gb.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <signal.h>
#include <unistd.h>
#include <SDL3/SDL.h>

static void usage(FILE *f)
{
    fprintf(f,
        GB_NAME " " GB_VERSION " (Galley " GALLEY_VERSION ")\n"
        "usage: galley-browser [URL]\n"
        "       galley-browser --shot URL OUT.png [--size WxH] [--full] [--zoom Z] [--dpr D] [--chrome] [--dark]\n"
        "       galley-browser --script FILE [--size WxH] [--dpr D]\n"
        "       galley-browser --layout URL [--size WxH]\n"
        "       galley-browser --times URL [--size WxH]\n"
        "       galley-browser --styles URL [--size WxH]    every element's computed style\n"
        "       galley-browser --diff A.png B.png [--tol T] [--max-pct P] [--diff-out OUT.png]\n"
        "       galley-browser --score A.png B.png [--limit PX]   (corpus likeness, %% of 16px cells)\n"
        "       galley-browser --selftest\n"
        "       galley-browser --version | --help\n"
        "Keys: Ctrl+K opens the command palette; F1 shows every key.\n");
}

// ------------------------------------------------------------ headless

static int wait_loaded(gb_app *a)
{
    double t0 = gb_now();
    while (app_busy(a)) {
        app_tick(a);
        struct timespec ts = {0, 5 * 1000 * 1000};
        nanosleep(&ts, 0);
        if (gb_now() - t0 > 120) return 0;
    }
    app_tick(a);
    return 1;
}

static int shot(char const *url, char const *out, int w, int h, float zoom, float dpr, int full, int chrome, int dark)
{
    if (chrome) {
        gb_app *a = app_new((int)(w * dpr), (int)(h * dpr), dpr);
        if (dark) app_command(a, "Toggle dark preference");
        app_open(a, url);
        wait_loaded(a);
        gb_canvas *c = app_paint(a);
        int ok = pt_png(c, out);
        app_free(a);
        return ok ? 0 : 1;
    }
    char *u = url_from_input(url);
    float scale = zoom * dpr;
    gb_page *p = page_load(u, (float)w / zoom, (float)h / zoom, scale, dark);
    free(u);
    int H = (int)(h * dpr);
    if (full) {
        float dh = p->doch * scale;
        H = dh > 16384 ? 16384 : (int)ceilf(dh);
        if (H < 1) H = 1;
    }
    gb_canvas c = {0};
    c.w = (int)(w * dpr); c.h = H; c.stride = c.w;
    c.px = gb_xalloc((ptrdiff_t)c.w * c.h * 4);
    pt_noclip(&c);
    gb_view v = {0};
    v.w = c.w; v.h = c.h;
    page_paint(p, &c, &v);
    int ok = pt_png(&c, out);
    if (p->err[0]) fprintf(stderr, "galley-browser: %s\n", p->err);
    if (p->status >= 400) fprintf(stderr, "galley-browser: HTTP status %d\n", p->status);
    free(c.px);
    page_free(p);
    return ok ? 0 : 1;
}

static int parse_key(char const *s, int *key, int *mods)
{
    *mods = 0;
    for (;;) {
        if (!strncasecmp(s, "ctrl+", 5)) { *mods |= M_CTRL; s += 5; }
        else if (!strncasecmp(s, "shift+", 6)) { *mods |= M_SHIFT; s += 6; }
        else if (!strncasecmp(s, "alt+", 4)) { *mods |= M_ALT; s += 4; }
        else break;
    }
    static struct { char const *n; int k; } const names[] = {
        {"esc", K_ESC}, {"enter", K_ENTER}, {"backspace", K_BACKSPACE}, {"delete", K_DELETE}, {"tab", K_TAB},
        {"left", K_LEFT}, {"right", K_RIGHT}, {"up", K_UP}, {"down", K_DOWN}, {"pageup", K_PGUP},
        {"pagedown", K_PGDN}, {"home", K_HOME}, {"end", K_END}, {"space", K_SPACE}, {"f1", K_F1},
        {"f3", K_F3}, {"f5", K_F5}, {"f12", K_F12},
    };
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) if (!strcasecmp(s, names[i].n)) { *key = names[i].k; return 1; }
    if (strlen(s) == 1) { *key = (unsigned char)s[0]; return 1; }
    return 0;
}

// A script: one command per line.
//   size W H | open URL | wait | key KEY | type TEXT | move X Y | click X Y [BUTTON]
//   wheel DY | command NAME | shot OUT.png | echo TEXT
// Coordinates are UI px (multiplied by the dpr).
static int script(char const *path, int w, int h, float dpr)
{
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "galley-browser: cannot read %s\n", path); return 1; }
    gb_app *a = app_new((int)(w * dpr), (int)(h * dpr), dpr);
    char line[4096];
    int status = 0, ln = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        char *arg = strchr(line, ' ');
        if (arg) *arg++ = 0; else arg = line + n;
        if (!line[0] || line[0] == '#') continue;
        if (!strcmp(line, "size")) { int W = 0, H = 0; sscanf(arg, "%d %d", &W, &H); app_resize(a, (int)(W * dpr), (int)(H * dpr), dpr); }
        else if (!strcmp(line, "open")) app_open(a, arg);
        else if (!strcmp(line, "wait")) wait_loaded(a);
        else if (!strcmp(line, "key")) { int k, m; if (parse_key(arg, &k, &m)) app_key(a, k, m); else fprintf(stderr, "%s:%d: bad key %s\n", path, ln, arg); }
        else if (!strcmp(line, "type")) app_text(a, arg);
        else if (!strcmp(line, "move")) { float x = 0, y = 0; sscanf(arg, "%f %f", &x, &y); app_mouse(a, x * dpr, y * dpr); }
        else if (!strcmp(line, "click")) { float x = 0, y = 0; int b = 1; sscanf(arg, "%f %f %d", &x, &y, &b); app_click(a, x * dpr, y * dpr, b); }
        else if (!strcmp(line, "wheel")) { float dy = 0; sscanf(arg, "%f", &dy); app_wheel(a, 0, dy, 0); }
        else if (!strcmp(line, "command")) app_command(a, arg);
        else if (!strcmp(line, "shot")) { app_tick(a); if (!pt_png(app_paint(a), arg)) status = 1; }
        else if (!strcmp(line, "echo")) printf("%s\n", arg);
        else if (!strcmp(line, "title")) printf("%s\n", app_title(a));
        else { fprintf(stderr, "%s:%d: unknown command %s\n", path, ln, line); status = 1; }
    }
    fclose(f);
    wait_loaded(a);
    app_free(a);
    return status;
}

static int dump(char const *url, int w, int h, int layout)
{
    char *u = url_from_input(url);
    gb_page *p = page_load(u, (float)w, (float)h, 1, 0);
    free(u);
    if (layout == 2 && p->doc) {   // every element's non-initial computed values
        gal_doc *d = p->doc;
        char *tmp = malloc(1 << 20);
        for (int32_t e = 0; e < d->nelems; e++) {
            int32_t node = d->elems[e];
            gal_str nm = gal_atom_name(d, d->nodes[node].name);
            gal_str id = gal_attr_get(d, node, GAL_A_id), cl = gal_attr_get(d, node, GAL_A_class);
            int32_t b = gal_box_of(d, node);
            printf("<%.*s", (int)nm.len, nm.data);
            if (id.data) printf(" id=\"%.*s\"", (int)id.len, id.data);
            if (cl.data) printf(" class=\"%.*s\"", (int)cl.len, cl.data);
            if (b >= 0) printf("> box %d at %g,%g %gx%g\n", b, d->boxes[b].x, d->boxes[b].y, d->boxes[b].w, d->boxes[b].h);
            else printf("> no box\n");
            ptrdiff_t n = gal_dump_style(d, node, 0, tmp, 1 << 20);
            if (n > (1 << 20)) n = 1 << 20;
            for (ptrdiff_t i = 0; i < n;) {
                ptrdiff_t j = i;
                while (j < n && tmp[j] != '\n') j++;
                printf("    %.*s\n", (int)(j - i), tmp + i);
                i = j + 1;
            }
        }
        free(tmp);
    } else if (layout && p->doc) {
        ptrdiff_t n = gal_dump_layout(p->doc, 0, 0);
        char *b = malloc((size_t)n + 1);
        gal_dump_layout(p->doc, b, n + 1);
        fwrite(b, 1, (size_t)n, stdout);
        free(b);
    } else if (p->doc) {
        gb_canvas c = {0};   // one paint of the first screen, for its time
        c.w = w; c.h = h; c.stride = w;
        c.px = gb_xalloc((ptrdiff_t)w * h * 4);
        pt_noclip(&c);
        gb_view v = {0};
        v.w = w; v.h = h;
        page_paint(p, &c, &v);
        double cold = p->t.paint;
        page_paint(p, &c, &v);   // again, with glyphs and SVGs cached: a scroll's cost
        free(c.px);
        printf("paint   %.2f ms (first %.2f ms)\n", p->t.paint, cold);
        printf("url     %s\nfetch   %.2f ms\nparse   %.2f ms\nstyle   %.2f ms\nlayout  %.2f ms\n"
               "nodes   %d\nboxes   %d\nruns    %d\nsheets  %d\nimages  %d\nheight  %.0f\n",
               p->url, p->t.fetch, p->t.parse, p->t.style, p->t.layout, p->doc->nnodes, p->doc->nboxes,
               p->doc->nruns, p->nsheets, p->nimgs, p->doch);
    }
    int bad = p->err[0] != 0;
    if (bad) fprintf(stderr, "galley-browser: %s\n", p->err);
    page_free(p);
    return bad;
}

// Compare two PNGs: pixels whose channels differ by more than tol.
// Prints "diff N/M pixels (P%) max D" and returns 0 when at most maxpct
// percent differ (and the sizes match); writes a picture of the
// differences when out is given.
static int diff(char const *pa, char const *pb, char const *out, int tol, double maxpct)
{
    gb_fetch fa, fb;
    gb_image a = {0}, b = {0};
    char *ua = url_from_input(pa), *ub = url_from_input(pb);
    int ok = net_get(ua, &fa, 1 << 28) && image_decode(fa.body.data, fa.body.len, "image/png", &a);
    ok = ok && net_get(ub, &fb, 1 << 28) && image_decode(fb.body.data, fb.body.len, "image/png", &b);
    free(ua); free(ub);
    if (!ok || !a.px || !b.px) { fprintf(stderr, "galley-browser: cannot read %s or %s\n", pa, pb); return 2; }
    int w = a.w < b.w ? a.w : b.w, h = a.h < b.h ? a.h : b.h;
    long n = 0, maxd = 0;
    gb_canvas c = {0};
    if (out) { c.w = w; c.h = h; c.stride = w; c.px = gb_xalloc((ptrdiff_t)w * h * 4); }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint32_t p = a.px[(ptrdiff_t)y * a.w + x], q = b.px[(ptrdiff_t)y * b.w + x];
            long d = 0;
            for (int sh = 0; sh < 24; sh += 8) { long e = labs((long)(p >> sh & 255) - (long)(q >> sh & 255)); if (e > d) d = e; }
            if (d > maxd) maxd = d;
            if (d > tol) n++;
            if (out) {
                uint32_t g = ((p >> 16 & 255) + (p >> 8 & 255) + (p & 255)) / 3 / 3 + 170;
                c.px[(ptrdiff_t)y * w + x] = d > tol ? 0xffff0000u : 0xff000000u | g << 16 | g << 8 | g;
            }
        }
    long total = (long)a.w * a.h > (long)b.w * b.h ? (long)a.w * a.h : (long)b.w * b.h;
    n += total - (long)w * h;   // pixels outside the common area all differ
    double pct = total ? 100.0 * (double)n / (double)total : 0;
    printf("diff %ld/%ld pixels (%.3f%%) max %ld%s\n", n, total, pct, maxd, a.w != b.w || a.h != b.h ? " (sizes differ)" : "");
    if (out) { pt_png(&c, out); free(c.px); }
    image_free(&a); image_free(&b);
    net_free(&fa); net_free(&fb);
    return pct <= maxpct ? 0 : 1;
}

// A rough likeness of two page shots for corpus triage: both are cut to
// the top `lim` px and split into 16 px cells; a cell of A matches when
// the cell of B at the same place, or one cell up or down, has a mean
// colour within 24 per channel. Prints "score P heights HA HB" (P the
// percentage of matching cells, over the taller of the two cut heights,
// so missing content counts).
static int score(char const *pa, char const *pb, int lim)
{
    gb_fetch fa, fb;
    gb_image a = {0}, b = {0};
    char *ua = url_from_input(pa), *ub = url_from_input(pb);
    int ok = net_get(ua, &fa, 1 << 28) && image_decode(fa.body.data, fa.body.len, "image/png", &a);
    ok = ok && net_get(ub, &fb, 1 << 28) && image_decode(fb.body.data, fb.body.len, "image/png", &b);
    free(ua); free(ub);
    if (!ok || !a.px || !b.px) { fprintf(stderr, "galley-browser: cannot read %s or %s\n", pa, pb); return 2; }
    enum { C = 16 };
    int w = (a.w < b.w ? a.w : b.w) / C;
    int ha = (a.h < lim ? a.h : lim) / C, hb = (b.h < lim ? b.h : lim) / C;
    int hmax = ha > hb ? ha : hb;
    float *ma = gb_xalloc((ptrdiff_t)w * ha * 3 * 4), *mb = gb_xalloc((ptrdiff_t)w * hb * 3 * 4);
    for (int k = 0; k < 2; k++) {
        gb_image *im = k ? &b : &a; float *m = k ? mb : ma; int hh = k ? hb : ha;
        for (int cy = 0; cy < hh; cy++)
            for (int cx = 0; cx < w; cx++) {
                float sum[3] = {0, 0, 0};
                for (int y = cy * C; y < cy * C + C; y++)
                    for (int x = cx * C; x < cx * C + C; x++) {
                        uint32_t p = im->px[(ptrdiff_t)y * im->w + x];
                        sum[0] += (float)(p >> 16 & 255); sum[1] += (float)(p >> 8 & 255); sum[2] += (float)(p & 255);
                    }
                for (int c = 0; c < 3; c++) m[((ptrdiff_t)cy * w + cx) * 3 + c] = sum[c] / (C * C);
            }
    }
    long match = 0;
    for (int cy = 0; cy < ha; cy++)
        for (int cx = 0; cx < w; cx++) {
            int hit = 0;
            for (int dy = -1; dy <= 1 && !hit; dy++) {
                int y = cy + dy;
                if (y < 0 || y >= hb) continue;
                float const *p = &ma[((ptrdiff_t)cy * w + cx) * 3], *q = &mb[((ptrdiff_t)y * w + cx) * 3];
                hit = fabsf(p[0] - q[0]) < 24 && fabsf(p[1] - q[1]) < 24 && fabsf(p[2] - q[2]) < 24;
            }
            match += hit;
        }
    double pct = hmax && w ? 100.0 * (double)match / ((double)hmax * w) : 100;
    printf("score %.1f heights %d %d\n", pct, a.h, b.h);
    free(ma); free(mb);
    image_free(&a); image_free(&b);
    net_free(&fa); net_free(&fb);
    return 0;
}

// Checks of the parts with no pixels: URL resolution (RFC 3986's
// examples), input to URL, charsets.
static int selftest(void)
{
    static char const *const rfc[][2] = {
        {"g:h", "g:h"}, {"g", "http://a/b/c/g"}, {"./g", "http://a/b/c/g"}, {"g/", "http://a/b/c/g/"},
        {"/g", "http://a/g"}, {"//g", "http://g"}, {"?y", "http://a/b/c/d;p?y"}, {"g?y", "http://a/b/c/g?y"},
        {"#s", "http://a/b/c/d;p?q#s"}, {"g#s", "http://a/b/c/g#s"}, {"g?y#s", "http://a/b/c/g?y#s"},
        {";x", "http://a/b/c/;x"}, {"g;x", "http://a/b/c/g;x"}, {"", "http://a/b/c/d;p?q"}, {".", "http://a/b/c/"},
        {"./", "http://a/b/c/"}, {"..", "http://a/b/"}, {"../", "http://a/b/"}, {"../g", "http://a/b/g"},
        {"../..", "http://a/"}, {"../../", "http://a/"}, {"../../g", "http://a/g"}, {"../../../g", "http://a/g"},
        {"/./g", "http://a/g"}, {"/../g", "http://a/g"}, {"g.", "http://a/b/c/g."}, {".g", "http://a/b/c/.g"},
        {"g..", "http://a/b/c/g.."}, {"..g", "http://a/b/c/..g"}, {"./../g", "http://a/b/g"}, {"./g/.", "http://a/b/c/g/"},
        {"g/./h", "http://a/b/c/g/h"}, {"g/../h", "http://a/b/c/h"}, {"g;x=1/./y", "http://a/b/c/g;x=1/y"},
        {"g;x=1/../y", "http://a/b/c/y"}, {" \tg\n ", "http://a/b/c/g"},
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof rfc / sizeof rfc[0]; i++) {
        char *r = url_resolve("http://a/b/c/d;p?q", rfc[i][0]);
        if (strcmp(r, rfc[i][1])) { printf("url_resolve(%s) = %s, want %s\n", rfc[i][0], r, rfc[i][1]); bad++; }
        free(r);
    }
    static char const *const typed[][2] = {
        {"example.com", "https://example.com"}, {"http://x.org/a", "http://x.org/a"}, {"about:help", "about:help"},
        {"/etc/hostname", "file:///etc/hostname"}, {"  example.com/a b ", "https://example.com/a b"},
    };
    for (size_t i = 0; i < sizeof typed / sizeof typed[0]; i++) {
        char *r = url_from_input(typed[i][0]);
        if (strcmp(r, typed[i][1])) { printf("url_from_input(%s) = %s, want %s\n", typed[i][0], r, typed[i][1]); bad++; }
        free(r);
    }
    gb_buf b = {0};
    buf_puts(&b, "caf\xe9 \x93q\x94");
    net_to_utf8(&b, "windows-1252", 0);
    if (strcmp(b.data, "caf\xc3\xa9 \xe2\x80\x9cq\xe2\x80\x9d")) { printf("windows-1252: %s\n", b.data); bad++; }
    buf_free(&b);
    gb_fetch f;
    if (!net_get("data:text/plain;base64,aGVsbG8=", &f, 100) || strcmp(f.body.data, "hello")) { printf("data: URL\n"); bad++; }
    net_free(&f);
    if (net_get("gopher://x/", &f, 100) || !f.err[0]) { printf("unsupported scheme accepted\n"); bad++; }
    net_free(&f);
    printf("selftest: %s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}

// ------------------------------------------------------------ the window

static void set_clip(char const *s) { SDL_SetClipboardText(s); }
static char *get_clip(void)
{
    char *t = SDL_GetClipboardText();
    char *r = t ? gb_strdup(t) : 0;
    SDL_free(t);
    return r;
}

static int map_key(SDL_Keycode k)
{
    switch (k) {
    case SDLK_ESCAPE: return K_ESC;
    case SDLK_RETURN: case SDLK_KP_ENTER: return K_ENTER;
    case SDLK_BACKSPACE: return K_BACKSPACE;
    case SDLK_DELETE: return K_DELETE;
    case SDLK_TAB: return K_TAB;
    case SDLK_LEFT: return K_LEFT;
    case SDLK_RIGHT: return K_RIGHT;
    case SDLK_UP: return K_UP;
    case SDLK_DOWN: return K_DOWN;
    case SDLK_PAGEUP: return K_PGUP;
    case SDLK_PAGEDOWN: return K_PGDN;
    case SDLK_HOME: return K_HOME;
    case SDLK_END: return K_END;
    case SDLK_SPACE: return K_SPACE;
    case SDLK_F1: return K_F1;
    case SDLK_F3: return K_F3;
    case SDLK_F5: return K_F5;
    case SDLK_F12: return K_F12;
    case SDLK_AC_BACK: return K_BACK;
    case SDLK_AC_FORWARD: return K_FORWARD;
    case SDLK_KP_PLUS: return '+';
    case SDLK_KP_MINUS: return '-';
    }
    if (k >= 32 && k < 127) return (int)k;
    return K_NONE;
}

static volatile sig_atomic_t stop_signal;
static void on_signal(int sig) { (void)sig; stop_signal = 1; alarm(3); }   // SIGALRM ends a stuck exit
static void on_alarm(int sig) { (void)sig; _exit(1); }

// A watchdog for SDL itself: when the compositor goes away, libwayland can
// leave SDL spinning inside a call. Calls into SDL normally return within
// a frame; one that has not returned in five seconds means the display is
// gone, and the process ends.
static _Atomic double sdl_since;   // when the current SDL call began (0: none)
static void *watchdog(void *arg)
{
    (void)arg;
    for (;;) {
        struct timespec ts = {1, 0};
        nanosleep(&ts, 0);
        double t = sdl_since;
        if (t > 0 && gb_now() - t > 5) {
            static char const msg[] = "galley-browser: the display stopped responding\n";
            if (write(2, msg, sizeof msg - 1) < 0) {}
            _exit(1);
        }
    }
    return 0;
}

static int window(char const *url)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "galley-browser: %s\n", SDL_GetError()); return 1; }
    SDL_Window *win = SDL_CreateWindow(GB_NAME, 1200, 860, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!win) { fprintf(stderr, "galley-browser: %s\n", SDL_GetError()); return 1; }
    SDL_Renderer *ren = SDL_CreateRenderer(win, 0);
    if (!ren) { fprintf(stderr, "galley-browser: %s\n", SDL_GetError()); return 1; }
    SDL_SetRenderVSync(ren, 1);
    int pw, ph;
    SDL_GetWindowSizeInPixels(win, &pw, &ph);
    float dens = SDL_GetWindowPixelDensity(win), dscale = SDL_GetWindowDisplayScale(win);
    float dpr = dscale > 0 ? dscale : dens > 0 ? dens : 1;
    gb_app *a = app_new(pw, ph, dpr);
    app_set_clipboard(a, set_clip, get_clip);
    SDL_Texture *tex = 0;
    int tw = 0, th = 0;
    SDL_Cursor *cursors[4] = {SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT), SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER),
                              SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT), SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_PROGRESS)};
    int cur = -1;
    app_open(a, url && *url ? url : "about:help");
    SDL_StartTextInput(win);
    int dirty = 1, idlespins = 0;
    char lasttitle[512] = "";
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGHUP, on_signal);
    signal(SIGALRM, on_alarm);
    pthread_t wd;
    pthread_create(&wd, 0, watchdog, 0);
    pthread_detach(wd);
    while (!app_quit(a) && !stop_signal) {
        SDL_Event e;
        double t0 = gb_now();
        sdl_since = t0;
        int got = SDL_WaitEventTimeout(&e, app_busy(a) ? 16 : 100);
        sdl_since = 0;
        // a display that went away makes waiting return at once: leave
        // rather than spin
        if (!got && gb_now() - t0 < .002) {
            if (++idlespins > 500) { fprintf(stderr, "galley-browser: lost the display (%s)\n", SDL_GetError()); break; }
        } else idlespins = 0;
        while (got) {
            float k = dens > 0 ? dens : 1;   // event coordinates are in window units
            switch (e.type) {
            case SDL_EVENT_QUIT: app_command(a, "Quit"); break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: case SDL_EVENT_WINDOW_RESIZED: case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                SDL_GetWindowSizeInPixels(win, &pw, &ph);
                dens = SDL_GetWindowPixelDensity(win);
                dscale = SDL_GetWindowDisplayScale(win);
                app_resize(a, pw, ph, dscale > 0 ? dscale : dens);
                break;
            case SDL_EVENT_KEY_DOWN: {
                int m = 0;
                if (e.key.mod & SDL_KMOD_CTRL) m |= M_CTRL;
                if (e.key.mod & SDL_KMOD_SHIFT) m |= M_SHIFT;
                if (e.key.mod & SDL_KMOD_ALT) m |= M_ALT;
                int key = map_key(e.key.key);
                // printable keys without Ctrl or Alt arrive as text instead
                if (key && (key >= K_ESC || (m & (M_CTRL | M_ALT)))) app_key(a, key, m);
                break;
            }
            case SDL_EVENT_TEXT_INPUT: {
                SDL_Keymod mod = SDL_GetModState();
                if (!(mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT)) && strcmp(e.text.text, " ")) app_text(a, e.text.text);
                else if (!strcmp(e.text.text, " ")) {
                    // space: text in a field, else a page scroll (sent as a key)
                    app_text(a, " ");
                }
                break;
            }
            case SDL_EVENT_MOUSE_MOTION: app_mouse(a, e.motion.x * k, e.motion.y * k); break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN: {
                int b = e.button.button == SDL_BUTTON_LEFT ? 1 : e.button.button == SDL_BUTTON_MIDDLE ? 2 :
                        e.button.button == SDL_BUTTON_X1 ? 4 : e.button.button == SDL_BUTTON_X2 ? 5 : 3;
                app_click(a, e.button.x * k, e.button.y * k, b);
                break;
            }
            case SDL_EVENT_MOUSE_WHEEL: {
                SDL_Keymod mod = SDL_GetModState();
                int m = (mod & SDL_KMOD_CTRL ? M_CTRL : 0) | (mod & SDL_KMOD_SHIFT ? M_SHIFT : 0);
                app_wheel(a, e.wheel.x, e.wheel.y, m);
                break;
            }
            }
            dirty = 1;
            sdl_since = gb_now();
            got = SDL_PollEvent(&e);
            sdl_since = 0;
        }
        if (app_tick(a)) dirty = 1;
        if (app_busy(a)) dirty = 1;   // the loading bar moves
        if (!dirty) continue;
        dirty = 0;
        gb_canvas *c = app_paint(a);
        if (!tex || tw != c->w || th != c->h) {
            if (tex) SDL_DestroyTexture(tex);
            tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, c->w, c->h);
            tw = c->w; th = c->h;
        }
        sdl_since = gb_now();
        SDL_UpdateTexture(tex, 0, c->px, c->stride * 4);
        SDL_RenderTexture(ren, tex, 0, 0);
        SDL_RenderPresent(ren);
        sdl_since = 0;
        char const *t = app_title(a);
        if (strcmp(t, lasttitle)) { SDL_SetWindowTitle(win, t); snprintf(lasttitle, sizeof lasttitle, "%s", t); }
        int want = app_cursor(a);
        if (want != cur && want >= 0 && want < 4 && cursors[want]) { SDL_SetCursor(cursors[want]); cur = want; }
    }
    app_free(a);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}

int main(int argc, char **argv)
{
    font_init();
    net_init();
    int w = 1024, h = 768, full = 0, chrome = 0, dark = 0;
    float zoom = 1, dpr = 1;
    char const *mode = 0, *a1 = 0, *a2 = 0, *url = 0, *diffout = 0;
    int tol = 8, limit = 3072;
    double maxpct = 0.5;
    for (int i = 1; i < argc; i++) {
        char const *s = argv[i];
        if (!strcmp(s, "--help") || !strcmp(s, "-h")) { usage(stdout); return 0; }
        if (!strcmp(s, "--version")) { printf(GB_NAME " " GB_VERSION " (Galley " GALLEY_VERSION ")\n"); return 0; }
        if (!strcmp(s, "--size") && i + 1 < argc) { if (sscanf(argv[++i], "%dx%d", &w, &h) != 2 || w < 16 || h < 16 || w > 16384 || h > 16384) { fprintf(stderr, "galley-browser: bad --size\n"); return 2; } }
        else if (!strcmp(s, "--zoom") && i + 1 < argc) zoom = (float)atof(argv[++i]);
        else if (!strcmp(s, "--dpr") && i + 1 < argc) dpr = (float)atof(argv[++i]);
        else if (!strcmp(s, "--full")) full = 1;
        else if (!strcmp(s, "--chrome")) chrome = 1;
        else if (!strcmp(s, "--dark")) dark = 1;
        else if (!strcmp(s, "--shot") && i + 2 < argc) { mode = "shot"; a1 = argv[++i]; a2 = argv[++i]; }
        else if (!strcmp(s, "--script") && i + 1 < argc) { mode = "script"; a1 = argv[++i]; }
        else if (!strcmp(s, "--layout") && i + 1 < argc) { mode = "layout"; a1 = argv[++i]; }
        else if (!strcmp(s, "--times") && i + 1 < argc) { mode = "times"; a1 = argv[++i]; }
        else if (!strcmp(s, "--styles") && i + 1 < argc) { mode = "styles"; a1 = argv[++i]; }
        else if (!strcmp(s, "--diff") && i + 2 < argc) { mode = "diff"; a1 = argv[++i]; a2 = argv[++i]; }
        else if (!strcmp(s, "--score") && i + 2 < argc) { mode = "score"; a1 = argv[++i]; a2 = argv[++i]; }
        else if (!strcmp(s, "--limit") && i + 1 < argc) limit = atoi(argv[++i]);
        else if (!strcmp(s, "--diff-out") && i + 1 < argc) diffout = argv[++i];
        else if (!strcmp(s, "--tol") && i + 1 < argc) tol = atoi(argv[++i]);
        else if (!strcmp(s, "--max-pct") && i + 1 < argc) maxpct = atof(argv[++i]);
        else if (!strcmp(s, "--selftest")) mode = "selftest";
        else if (!strcmp(s, "--about") && i + 1 < argc) { mode = "about"; a1 = argv[++i]; }
        else if (s[0] == '-' && s[1]) { fprintf(stderr, "galley-browser: unknown option %s\n", s); usage(stderr); return 2; }
        else url = s;
    }
    if (zoom < .1f || zoom > 10) zoom = 1;
    if (dpr < .5f || dpr > 4) dpr = 1;
    if (mode && !strcmp(mode, "shot")) return shot(a1, a2, w, h, zoom, dpr, full, chrome, dark);
    if (mode && !strcmp(mode, "script")) return script(a1, w, h, dpr);
    if (mode && !strcmp(mode, "layout")) return dump(a1, w, h, 1);
    if (mode && !strcmp(mode, "times")) return dump(a1, w, h, 0);
    if (mode && !strcmp(mode, "styles")) return dump(a1, w, h, 2);
    if (mode && !strcmp(mode, "diff")) return diff(a1, a2, diffout, tol, maxpct);
    if (mode && !strcmp(mode, "score")) return score(a1, a2, limit);
    if (mode && !strcmp(mode, "selftest")) return selftest();
    if (mode && !strcmp(mode, "about")) {   // an about: page's HTML, to compare with other browsers
        char const *h = ui_about(a1);
        if (!h) return 1;
        fputs(h, stdout);
        return 0;
    }
    return window(url);
}
