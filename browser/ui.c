// Unlicense (public domain): see LICENSE in the repository root
//
// The browser: a toolbar (back, forward, reload, the address bar), the
// page, a Ctrl+K command palette, find in page, and test aids (an
// inspector overlay with computed styles, box outlines, Galley's
// timings, view source, the box tree). It knows nothing of SDL: main.c
// feeds it events and shows the canvas it paints, and the headless modes
// drive it the same way.
//
// Loading runs on a thread (page_load fetches and builds); the page shown
// stays interactive until the new one is ready. Every command is in one
// table, which the palette, the shortcuts and the help page all read.
#include "gb.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <time.h>

#define TOOLBAR 40          // UI px
#define UIFONT  13.5f
#define PANELW  380

typedef struct { char *url; float sx, sy; } hist;

typedef struct {
    char   *url;
    float   w, h, scale;
    int     dark, gen;
    int     done;
    gb_page *page;
} job;

enum { F_PAGE, F_ADDR, F_PALETTE, F_FIND };

struct gb_app {
    int     w, h;           // device px
    float   dpr, zoom;
    int     dark;
    gb_page *page;
    hist   *hist; int nhist, hcur, caphist;
    float   sx, sy;
    // loading
    pthread_mutex_t lock;
    job    *job;            // the newest load
    int     gen;
    int     navmode;        // 0 push, 1 reload (keep entry), 2 history move
    char   *pendfrag;
    float   pendsx, pendsy; int pendscroll;
    // focus and text fields
    int     focus;
    char    addr[4096]; int addrn, caret, selall, addrscroll;
    char    pq[256]; int pqn, psel, pscroll;
    char    fq[256]; int fqn;
    int32_t *mrun, *moff, *mlen; int nm, capm, mcur;
    // views
    int     debug, pinned, outlines, timings;
    int32_t hover, link;
    char   *linkurl;
    float   mx, my;
    int     cursor, quit;
    char    status[1200]; double status_until;
    char    title[512];
    gb_canvas cv;
    void  (*setclip)(char const *);
    char *(*getclip)(void);
    int32_t uifont, uibold, monofont;
};

// ------------------------------------------------------------ commands

typedef void (*cmdfn)(gb_app *);
typedef struct { char const *name, *keys, *help; cmdfn fn; } command;

static void c_open(gb_app *a);
static void c_back(gb_app *a);
static void c_forward(gb_app *a);
static void c_reload(gb_app *a);
static void c_stop(gb_app *a);
static void c_zoomin(gb_app *a);
static void c_zoomout(gb_app *a);
static void c_zoomreset(gb_app *a);
static void c_find(gb_app *a);
static void c_debug(gb_app *a);
static void c_outlines(gb_app *a);
static void c_timings(gb_app *a);
static void c_source(gb_app *a);
static void c_boxtree(gb_app *a);
static void c_styles(gb_app *a);
static void c_copyurl(gb_app *a);
static void c_shot(gb_app *a);
static void c_dark(gb_app *a);
static void c_top(gb_app *a);
static void c_bottom(gb_app *a);
static void c_help(gb_app *a);
static void c_quit(gb_app *a);

static command const CMDS[] = {
    {"Open URL", "Ctrl+L", "Focus the address bar to type a URL or a file path.", c_open},
    {"Back", "Alt+Left", "Go back in history.", c_back},
    {"Forward", "Alt+Right", "Go forward in history.", c_forward},
    {"Reload", "Ctrl+R, F5", "Load the page again from the network.", c_reload},
    {"Stop loading", "Esc", "Abandon the page being loaded.", c_stop},
    {"Find in page", "Ctrl+F", "Search the page's text; Enter and Shift+Enter step through matches.", c_find},
    {"Zoom in", "Ctrl+=", "Make the page larger (it is laid out again).", c_zoomin},
    {"Zoom out", "Ctrl+-", "Make the page smaller.", c_zoomout},
    {"Reset zoom", "Ctrl+0", "Back to 100%.", c_zoomreset},
    {"Inspector overlay", "F12, Ctrl+Shift+I", "Show the box under the pointer (margin, border, padding, content) and its computed style. Click pins an element.", c_debug},
    {"Box outlines", "Ctrl+Shift+O", "Outline every box Galley made, colored by kind.", c_outlines},
    {"Galley timings", "Ctrl+Shift+T", "Show fetch, parse, style, layout and paint times.", c_timings},
    {"View source", "Ctrl+U", "Show the document's HTML source.", c_source},
    {"View box tree", "", "Show Galley's box tree (gal_dump_layout) as a page.", c_boxtree},
    {"View computed styles", "", "Show every element's non-initial computed values as a page.", c_styles},
    {"Copy page URL", "Ctrl+Shift+C", "Copy the address to the clipboard.", c_copyurl},
    {"Save screenshot", "Ctrl+Shift+S", "Write the window as a PNG in ~/Pictures.", c_shot},
    {"Toggle dark preference", "", "Flip prefers-color-scheme for pages.", c_dark},
    {"Scroll to top", "Home", "", c_top},
    {"Scroll to bottom", "End", "", c_bottom},
    {"Help: keys and commands", "F1", "This reference.", c_help},
    {"Quit", "Ctrl+Q", "Close the browser.", c_quit},
};
#define NCMDS ((int)(sizeof CMDS / sizeof CMDS[0]))

// ------------------------------------------------------------ about pages

static gb_buf ABOUT_HELP;

char const *ui_about(char const *name)
{
    if (!strcmp(name, "blank")) return "<!doctype html><title>about:blank</title>";
    if (strcmp(name, "help") && strcmp(name, "version")) return 0;
    if (ABOUT_HELP.len) return ABOUT_HELP.data;
    gb_buf *b = &ABOUT_HELP;
    buf_puts(b, "<!doctype html><meta charset=utf-8><title>" GB_NAME " help</title><style>"
                "body{font:15px/1.55 sans-serif;margin:2.5em auto;max-width:46em;padding:0 1em;color:#222}"
                "h1{font-size:1.7em;margin-bottom:.2em}h2{font-size:1.2em;margin-top:1.6em}"
                "table{border-collapse:collapse;width:100%}td{padding:5px 8px;border-bottom:1px solid #e4e4e4;vertical-align:top}"
                "td:first-child{white-space:nowrap;font-weight:600}kbd{font:13px monospace;background:#f1f1f1;"
                "border:1px solid #ccc;border-radius:3px;padding:1px 5px}.v{color:#666}</style>"
                "<h1>" GB_NAME "</h1><p class=v>Version " GB_VERSION ", built on Galley " GALLEY_VERSION
                ". Galley parses, styles and lays out; this browser fetches, paints and lets you look inside.</p>"
                "<h2>Commands</h2><p>Press <kbd>Ctrl+K</kbd> for the command palette: type part of a name, "
                "<kbd>Up</kbd>/<kbd>Down</kbd> to choose, <kbd>Enter</kbd> to run.</p><table>");
    for (int i = 0; i < NCMDS; i++) {
        buf_puts(b, "<tr><td>");
        buf_html(b, CMDS[i].name, (ptrdiff_t)strlen(CMDS[i].name));
        buf_puts(b, "</td><td>");
        if (CMDS[i].keys[0]) {
            char const *k = CMDS[i].keys;
            while (*k) {
                char const *e = strstr(k, ", ");
                ptrdiff_t n = e ? e - k : (ptrdiff_t)strlen(k);
                buf_puts(b, "<kbd>");
                buf_html(b, k, n);
                buf_puts(b, "</kbd> ");
                k += n + (e ? 2 : 0);
            }
        }
        buf_puts(b, "</td><td>");
        buf_html(b, CMDS[i].help, (ptrdiff_t)strlen(CMDS[i].help));
        buf_puts(b, "</td></tr>");
    }
    buf_puts(b, "</table><h2>Other keys</h2><table>"
                "<tr><td><kbd>Ctrl+K</kbd></td><td>Command palette</td></tr>"
                "<tr><td><kbd>Up</kbd> <kbd>Down</kbd></td><td>Scroll a line</td></tr>"
                "<tr><td><kbd>Page Up</kbd> <kbd>Page Down</kbd> <kbd>Space</kbd></td><td>Scroll a page</td></tr>"
                "<tr><td><kbd>Ctrl</kbd>+wheel</td><td>Zoom</td></tr>"
                "<tr><td><kbd>Shift</kbd>+wheel</td><td>Scroll sideways</td></tr>"
                "<tr><td>Wheel over a scrollable box</td><td>Scroll that box</td></tr>"
                "<tr><td>Mouse back and forward buttons</td><td>History</td></tr>"
                "<tr><td><kbd>Esc</kbd></td><td>Close the palette or find bar; leave the address bar; stop loading</td></tr>"
                "</table><h2>Addresses</h2><p><code>https://</code> and <code>http://</code> URLs, files "
                "(<code>/path</code>, <code>~/path</code>, <code>./path</code>, <code>file://</code>), directories "
                "(listed), <code>data:</code> URLs, <code>view-source:</code>URL, <code>about:help</code>, "
                "<code>about:blank</code>. A name without a scheme gets <code>https://</code>.</p>"
                "<h2>What it does not do</h2><p>No JavaScript (Galley has none), no forms, no text selection, "
                "scrollable boxes scroll with the wheel only; no video frames, no text inside SVG images.</p>");
    return b->data;
}

// ------------------------------------------------------------ state

static float css_w(gb_app *a) { return (float)a->w / (a->zoom * a->dpr); }
static float view_h(gb_app *a) { return (float)a->h - TOOLBAR * a->dpr; }
static float css_h(gb_app *a) { float h = view_h(a) / (a->zoom * a->dpr); return h > 1 ? h : 1; }

static void set_status(gb_app *a, double secs, char const *fmt, char const *arg)
{
    snprintf(a->status, sizeof a->status, fmt, arg ? arg : "");
    a->status_until = secs > 0 ? gb_now() + secs : 0;
}

static void addr_set(gb_app *a, char const *s)
{
    snprintf(a->addr, sizeof a->addr, "%s", s ? s : "");
    a->addrn = (int)strlen(a->addr);
    a->caret = a->addrn;
    a->addrscroll = 0;
}

static void clamp_scroll(gb_app *a)
{
    if (!a->page) { a->sx = a->sy = 0; return; }
    float my = a->page->doch - css_h(a), mx = a->page->docw - css_w(a);
    if (a->sy > my) a->sy = my;
    if (a->sx > mx) a->sx = mx;
    if (a->sy < 0) a->sy = 0;
    if (a->sx < 0) a->sx = 0;
}

static void find_update(gb_app *a);

static void *load_thread(void *arg)
{
    job *j = arg;
    gb_page *p = page_load(j->url, j->w, j->h, j->scale, j->dark);
    // the app adopts it, or frees it when another load replaced this one
    j->page = p;
    __atomic_store_n(&j->done, 1, __ATOMIC_RELEASE);
    return 0;
}

static void start_load(gb_app *a, char const *url, int mode)
{
    // a job replaced before it finishes is abandoned (its thread frees nothing:
    // app_tick frees its page when it sees the stale generation)
    job *j = gb_xalloc((ptrdiff_t)sizeof *j);
    j->url = gb_strdup(url);
    j->w = css_w(a); j->h = css_h(a); j->scale = a->zoom * a->dpr; j->dark = a->dark;
    j->gen = ++a->gen;
    pthread_mutex_lock(&a->lock);
    job *old = a->job;
    a->job = j;
    pthread_mutex_unlock(&a->lock);
    (void)old;   // still referenced by its thread's list below
    a->navmode = mode;
    free(a->pendfrag);
    char const *h = url_fragment(url);
    a->pendfrag = *h ? gb_strdup(h + 1) : 0;
    pthread_t t;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&at, 16 << 20);   // Galley's layout recursion at depth
    // keep abandoned jobs on a list so their pages are freed when they finish
    static job **pending; static int npending, cappending;
    if (npending == cappending) { cappending = cappending ? 2 * cappending : 8; pending = realloc(pending, (size_t)cappending * sizeof *pending); }
    pending[npending++] = j;
    for (int i = 0; i < npending; i++) {
        job *q = pending[i];
        if (q != j && q != a->job && __atomic_load_n(&q->done, __ATOMIC_ACQUIRE)) {
            page_free(q->page);
            free(q->url);
            free(q);
            pending[i--] = pending[--npending];
        }
    }
    if (pthread_create(&t, &at, load_thread, j)) {   // no thread: load here
        load_thread(j);
    }
    pthread_attr_destroy(&at);
    set_status(a, 0, "Loading %s", url);
    if (a->focus == F_ADDR) a->focus = F_PAGE;
    addr_set(a, url);
}

static void hist_push(gb_app *a, char const *url)
{
    if (a->hcur >= 0 && a->hcur < a->nhist) { a->hist[a->hcur].sx = a->sx; a->hist[a->hcur].sy = a->sy; }
    for (int i = a->hcur + 1; i < a->nhist; i++) free(a->hist[i].url);
    a->nhist = a->hcur + 1;
    if (a->nhist == a->caphist) { a->caphist = a->caphist ? 2 * a->caphist : 32; a->hist = realloc(a->hist, (size_t)a->caphist * sizeof *a->hist); }
    a->hist[a->nhist] = (hist){gb_strdup(url), 0, 0};
    a->hcur = a->nhist++;
}

static void scroll_to_node(gb_app *a, int32_t node)
{
    if (!a->page || !a->page->doc || !node) return;
    int32_t b = gal_box_of(a->page->doc, node);
    if (b < 0) {   // an element with no box: try its first descendant with one
        for (int32_t n = node + 1; n < a->page->doc->nnodes && b < 0; n++) b = gal_box_of(a->page->doc, n);
        if (b < 0) return;
    }
    a->sy = a->page->doc->boxes[b].y;
    clamp_scroll(a);
}

void app_open(gb_app *a, char const *typed)
{
    char *url = url_from_input(typed);
    char sch[16];
    url_scheme(url, sch, sizeof sch);
    if (!strcmp(sch, "javascript") || !strcmp(sch, "mailto")) {
        set_status(a, 3, "Not supported: %s", url);
        free(url);
        return;
    }
    // same document, another fragment: scroll, no load
    if (a->page && !a->job) {
        char const *cur = a->page->url;
        ptrdiff_t n1 = url_fragment(cur) - cur, n2 = url_fragment(url) - url;
        if (n1 == n2 && !strncmp(cur, url, (size_t)n1) && url[n2] == '#') {
            hist_push(a, url);
            free(a->page->url);
            a->page->url = gb_strdup(url);
            addr_set(a, url);
            int32_t node = page_anchor(a->page, url + n2 + 1);
            if (node) scroll_to_node(a, node);
            else if (!url[n2 + 1] || !strcasecmp(url + n2 + 1, "top")) a->sy = 0;
            free(url);
            return;
        }
    }
    hist_push(a, url);
    start_load(a, url, 0);
    free(url);
}

static void hist_go(gb_app *a, int delta)
{
    int k = a->hcur + delta;
    if (k < 0 || k >= a->nhist) return;
    a->hist[a->hcur].sx = a->sx; a->hist[a->hcur].sy = a->sy;
    a->hcur = k;
    a->pendsx = a->hist[k].sx; a->pendsy = a->hist[k].sy; a->pendscroll = 1;
    start_load(a, a->hist[k].url, 2);
}

int app_tick(gb_app *a)
{
    int dirty = 0;
    pthread_mutex_lock(&a->lock);
    job *j = a->job;
    int done = j && __atomic_load_n(&j->done, __ATOMIC_ACQUIRE);
    if (done) a->job = 0;
    pthread_mutex_unlock(&a->lock);
    if (done) {
        float keepx = a->sx, keepy = a->sy;
        page_free(a->page);
        a->page = j->page;
        j->page = 0;
        // j stays on the pending list and is freed by a later start_load
        if (a->hcur >= 0 && a->hcur < a->nhist && strcmp(a->hist[a->hcur].url, a->page->url)) {
            free(a->hist[a->hcur].url);   // follow redirects
            a->hist[a->hcur].url = gb_strdup(a->page->url);
        }
        addr_set(a, a->page->url);
        a->sx = a->sy = 0;
        if (a->navmode == 1) { a->sx = keepx; a->sy = keepy; }
        if (a->pendscroll) { a->sx = a->pendsx; a->sy = a->pendsy; a->pendscroll = 0; }
        else if (a->pendfrag) scroll_to_node(a, page_anchor(a->page, a->pendfrag));
        // the window may have changed while it loaded
        if (fabsf(a->page->media.width - css_w(a)) > .01f || fabsf(a->page->media.height - css_h(a)) > .01f ||
            a->page->scale != a->zoom * a->dpr)
            page_build(a->page, css_w(a), css_h(a), a->zoom * a->dpr, a->dark);
        clamp_scroll(a);
        a->hover = 0; a->pinned = 0; a->link = 0;
        free(a->linkurl); a->linkurl = 0;
        if (a->page->err[0]) set_status(a, 6, "%s", a->page->err);
        else a->status[0] = 0;
        if (a->focus == F_FIND) find_update(a);
        else a->nm = 0;
        dirty = 1;
    }
    if (a->status[0] && a->status_until > 0 && gb_now() > a->status_until) { a->status[0] = 0; dirty = 1; }
    return dirty;
}

int app_busy(gb_app *a) { return a->job != 0; }
int app_quit(gb_app *a) { return a->quit; }
int app_cursor(gb_app *a) { return a->cursor; }
gb_page *app_page(gb_app *a) { return a->page; }

char const *app_title(gb_app *a)
{
    char const *t = a->page && a->page->title && a->page->title[0] ? a->page->title : a->page ? a->page->url : "";
    snprintf(a->title, sizeof a->title, "%s - " GB_NAME, t);
    return a->title;
}

void app_set_clipboard(gb_app *a, void (*set)(char const *), char *(*get)(void)) { a->setclip = set; a->getclip = get; }

static void relayout(gb_app *a)
{
    if (!a->page) return;
    float fy = a->page->doch > 0 ? a->sy / a->page->doch : 0;
    page_build(a->page, css_w(a), css_h(a), a->zoom * a->dpr, a->dark);
    a->sy = fy * a->page->doch;
    clamp_scroll(a);
    if (a->nm) find_update(a);
}

void app_resize(gb_app *a, int w, int h, float dpr)
{
    if (w < 64) w = 64;
    if (h < 64) h = 64;
    if (w == a->w && h == a->h && dpr == a->dpr) return;
    a->w = w; a->h = h; a->dpr = dpr > 0 ? dpr : 1;
    free(a->cv.px);
    a->cv.px = gb_xalloc((ptrdiff_t)w * h * 4);
    a->cv.w = w; a->cv.h = h; a->cv.stride = w;
    pt_noclip(&a->cv);
    relayout(a);
}

static int32_t ui_font(int bold, int mono)
{
    gal_str fam = mono ? GAL_S("monospace") : GAL_S("sans-serif");
    gal_fontreq q = {&fam, 1, bold ? 600 : 400, 0, 100};
    return font_match(0, &q);
}

gb_app *app_new(int w, int h, float dpr)
{
    gb_app *a = gb_xalloc((ptrdiff_t)sizeof *a);
    pthread_mutex_init(&a->lock, 0);
    a->zoom = 1;
    a->hcur = -1;
    a->uifont = ui_font(0, 0);
    a->uibold = ui_font(1, 0);
    a->monofont = ui_font(0, 1);
    app_resize(a, w, h, dpr);
    return a;
}

void app_free(gb_app *a)
{
    // a running load keeps its job; the process is ending
    page_free(a->page);
    for (int i = 0; i < a->nhist; i++) free(a->hist[i].url);
    free(a->hist); free(a->mrun); free(a->moff); free(a->mlen);
    free(a->cv.px); free(a->pendfrag); free(a->linkurl);
    free(a);
}

// ------------------------------------------------------------ commands

static void c_open(gb_app *a) { a->focus = F_ADDR; a->selall = 1; a->caret = a->addrn; }
static void c_back(gb_app *a) { hist_go(a, -1); }
static void c_forward(gb_app *a) { hist_go(a, 1); }
static void c_reload(gb_app *a) { if (a->hcur >= 0) start_load(a, a->hist[a->hcur].url, 1); }
static void c_stop(gb_app *a)
{
    pthread_mutex_lock(&a->lock);
    a->job = 0;   // the thread finishes alone; the pending list frees it
    a->gen++;
    pthread_mutex_unlock(&a->lock);
    if (a->page) addr_set(a, a->page->url);
    a->status[0] = 0;
}
static void zoom_to(gb_app *a, float z)
{
    if (z < .25f) z = .25f;
    if (z > 5) z = 5;
    a->zoom = z;
    relayout(a);
    char t[32];
    snprintf(t, sizeof t, "%d%%", (int)roundf(z * 100));
    set_status(a, 1.5, "Zoom %s", t);
}
static float const ZOOMS[] = {.25f, .33f, .5f, .67f, .75f, .8f, .9f, 1, 1.1f, 1.25f, 1.5f, 1.75f, 2, 2.5f, 3, 4, 5};
static void c_zoomin(gb_app *a)
{
    for (size_t i = 0; i < sizeof ZOOMS / sizeof *ZOOMS; i++) if (ZOOMS[i] > a->zoom + .001f) { zoom_to(a, ZOOMS[i]); return; }
}
static void c_zoomout(gb_app *a)
{
    for (int i = (int)(sizeof ZOOMS / sizeof *ZOOMS) - 1; i >= 0; i--) if (ZOOMS[i] < a->zoom - .001f) { zoom_to(a, ZOOMS[i]); return; }
}
static void c_zoomreset(gb_app *a) { zoom_to(a, 1); }
static void c_find(gb_app *a) { a->focus = F_FIND; find_update(a); }
static void c_debug(gb_app *a) { a->debug = !a->debug; a->pinned = 0; }
static void c_outlines(gb_app *a) { a->outlines = !a->outlines; }
static void c_timings(gb_app *a) { a->timings = !a->timings; }
static void c_source(gb_app *a)
{
    if (!a->page) return;
    if (!strncmp(a->page->url, "view-source:", 12)) return;
    gb_buf u = {0};
    buf_puts(&u, "view-source:");
    buf_puts(&u, a->page->url);
    app_open(a, u.data);
    buf_free(&u);
}

// Show text (a dump) as a new page with its own history entry.
static void show_text(gb_app *a, char const *url, char const *text, ptrdiff_t n)
{
    gb_buf h = {0};
    buf_puts(&h, "<!doctype html><meta charset=utf-8><title>");
    buf_html(&h, url, (ptrdiff_t)strlen(url));
    buf_puts(&h, "</title><style>pre{font:12.5px/1.4 monospace;margin:8px;white-space:pre}</style><pre>");
    buf_html(&h, text, n);
    buf_puts(&h, "</pre>");
    hist_push(a, url);
    page_free(a->page);
    a->page = page_from_html(url, h.data, css_w(a), css_h(a), a->zoom * a->dpr, a->dark);
    a->sx = a->sy = 0;
    addr_set(a, url);
    buf_free(&h);
}

static void c_boxtree(gb_app *a)
{
    if (!a->page || !a->page->doc) return;
    ptrdiff_t n = gal_dump_layout(a->page->doc, 0, 0);
    char *b = malloc((size_t)n + 1);
    gal_dump_layout(a->page->doc, b, n + 1);
    gb_buf u = {0};
    buf_printf(&u, "galley:boxes:%s", a->page->url);
    show_text(a, u.data, b, n);
    buf_free(&u);
    free(b);
}

static void c_styles(gb_app *a)
{
    if (!a->page || !a->page->doc) return;
    gal_doc *d = a->page->doc;
    gb_buf o = {0};
    char *tmp = malloc(1 << 20);
    for (int32_t e = 0; e < d->nelems; e++) {
        int32_t node = d->elems[e];
        gal_str nm = gal_atom_name(d, d->nodes[node].name);
        buf_printf(&o, "<%.*s> node %d\n", (int)nm.len, nm.data, node);
        ptrdiff_t n = gal_dump_style(d, node, 0, tmp, 1 << 20);
        if (n > (1 << 20)) n = 1 << 20;
        for (ptrdiff_t i = 0; i < n;) {
            ptrdiff_t j = i;
            while (j < n && tmp[j] != '\n') j++;
            buf_puts(&o, "    ");
            buf_put(&o, tmp + i, j - i);
            buf_puts(&o, "\n");
            i = j + 1;
        }
    }
    free(tmp);
    gb_buf u = {0};
    buf_printf(&u, "galley:styles:%s", a->page->url);
    show_text(a, u.data, o.data ? o.data : "", o.len);
    buf_free(&u);
    buf_free(&o);
}

static void c_copyurl(gb_app *a)
{
    if (a->page && a->setclip) { a->setclip(a->page->url); set_status(a, 2, "Copied %s", a->page->url); }
}

static void c_shot(gb_app *a)
{
    char const *home = getenv("HOME");
    char path[1024];
    time_t t = time(0);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(path, sizeof path, "%s/Pictures/galley-browser-%04d%02d%02d-%02d%02d%02d.png", home ? home : ".",
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    if (pt_png(&a->cv, path)) set_status(a, 4, "Saved %s", path);
    else set_status(a, 4, "Could not write %s", path);
}

static void c_dark(gb_app *a) { a->dark = !a->dark; relayout(a); set_status(a, 2, a->dark ? "Pages see prefers-color-scheme: dark%s" : "Pages see prefers-color-scheme: light%s", ""); }
static void c_top(gb_app *a) { a->sy = 0; }
static void c_bottom(gb_app *a) { a->sy = 1e9f; clamp_scroll(a); }
static void c_help(gb_app *a) { app_open(a, "about:help"); }
static void c_quit(gb_app *a) { a->quit = 1; }

void app_command(gb_app *a, char const *name)
{
    for (int i = 0; i < NCMDS; i++) if (!strcasecmp(CMDS[i].name, name)) { CMDS[i].fn(a); return; }
}

// ------------------------------------------------------------ find

static void find_update(gb_app *a)
{
    a->nm = 0;
    a->mcur = 0;
    if (!a->page || !a->page->doc || !a->fqn) return;
    gal_doc *d = a->page->doc;
    for (int32_t r = 0; r < d->nruns; r++) {
        gal_str t = d->runs[r].text;
        for (ptrdiff_t i = 0; i + a->fqn <= t.len; i++) {
            if (strncasecmp(t.data + i, a->fq, (size_t)a->fqn)) continue;
            if (a->nm == a->capm) {
                a->capm = a->capm ? 2 * a->capm : 64;
                a->mrun = realloc(a->mrun, (size_t)a->capm * sizeof *a->mrun);
                a->moff = realloc(a->moff, (size_t)a->capm * sizeof *a->moff);
                a->mlen = realloc(a->mlen, (size_t)a->capm * sizeof *a->mlen);
            }
            a->mrun[a->nm] = r; a->moff[a->nm] = (int32_t)i; a->mlen[a->nm] = a->fqn;
            a->nm++;
            i += a->fqn - 1;
        }
    }
    // start at the first match below the current scroll
    for (int i = 0; i < a->nm; i++) if (d->runs[a->mrun[i]].y >= a->sy) { a->mcur = i; break; }
}

static void find_show(gb_app *a)
{
    if (!a->nm || !a->page) return;
    gal_run const *u = &a->page->doc->runs[a->mrun[a->mcur]];
    if (u->y < a->sy || u->y + u->h > a->sy + css_h(a)) { a->sy = u->y - css_h(a) / 3; clamp_scroll(a); }
    if (u->x < a->sx || u->x > a->sx + css_w(a)) { a->sx = u->x - css_w(a) / 3; clamp_scroll(a); }
}

// ------------------------------------------------------------ text fields

static int utf8_prev(char const *s, int i) { do i--; while (i > 0 && ((uint8_t)s[i] & 0xc0) == 0x80); return i < 0 ? 0 : i; }
static int utf8_nextpos(char const *s, int n, int i) { do i++; while (i < n && ((uint8_t)s[i] & 0xc0) == 0x80); return i > n ? n : i; }

// Edit a field; returns 1 when the text changed.
static int field_key(gb_app *a, char *buf, int *n, int cap, int *caret, int *selall, int key, int mods)
{
    if ((mods & M_CTRL) && key == 'a') { *selall = 1; return 0; }
    if ((mods & M_CTRL) && key == 'c') { if (a->setclip) { char t = buf[*n]; buf[*n] = 0; a->setclip(buf); buf[*n] = t; } return 0; }
    if ((mods & M_CTRL) && key == 'v') {
        char *t = a->getclip ? a->getclip() : 0;
        if (t) {
            if (*selall) { *n = 0; *caret = 0; *selall = 0; }
            int k = (int)strlen(t);
            for (int i = 0; i < k; i++) if (t[i] == '\n' || t[i] == '\r' || t[i] == '\t') t[i] = ' ';
            if (*n + k >= cap) k = cap - 1 - *n;
            if (k > 0) {
                memmove(buf + *caret + k, buf + *caret, (size_t)(*n - *caret));
                memcpy(buf + *caret, t, (size_t)k);
                *n += k; *caret += k;
                buf[*n] = 0;
            }
            free(t);
            return 1;
        }
        return 0;
    }
    switch (key) {
    case K_BACKSPACE: case K_DELETE:
        if (*selall) { *n = 0; *caret = 0; buf[0] = 0; *selall = 0; return 1; }
        if (key == K_BACKSPACE && *caret > 0) {
            int p = (mods & M_CTRL) ? *caret : utf8_prev(buf, *caret);
            if (mods & M_CTRL) { while (p > 0 && buf[p - 1] == ' ') p--; while (p > 0 && buf[p - 1] != ' ' && buf[p - 1] != '/') p--; }
            memmove(buf + p, buf + *caret, (size_t)(*n - *caret));
            *n -= *caret - p; *caret = p; buf[*n] = 0;
            return 1;
        }
        if (key == K_DELETE && *caret < *n) {
            int q = utf8_nextpos(buf, *n, *caret);
            memmove(buf + *caret, buf + q, (size_t)(*n - q));
            *n -= q - *caret; buf[*n] = 0;
            return 1;
        }
        return 0;
    case K_LEFT: if (*selall) { *caret = 0; *selall = 0; } else if (*caret > 0) *caret = utf8_prev(buf, *caret); return 0;
    case K_RIGHT: if (*selall) { *caret = *n; *selall = 0; } else if (*caret < *n) *caret = utf8_nextpos(buf, *n, *caret); return 0;
    case K_HOME: *caret = 0; *selall = 0; return 0;
    case K_END: *caret = *n; *selall = 0; return 0;
    }
    return 0;
}

static int field_text(char *buf, int *n, int cap, int *caret, int *selall, char const *t)
{
    if (*selall) { *n = 0; *caret = 0; *selall = 0; }
    int k = (int)strlen(t);
    if (*n + k >= cap) return 0;
    memmove(buf + *caret + k, buf + *caret, (size_t)(*n - *caret));
    memcpy(buf + *caret, t, (size_t)k);
    *n += k; *caret += k;
    buf[*n] = 0;
    return 1;
}

// ------------------------------------------------------------ palette

static int fuzzy(char const *name, char const *q, int n)
{
    // every query word appears in the name; earlier is better
    if (!n) return 1000;
    int score = 1000;
    char w[256];
    for (int i = 0; i < n;) {
        while (i < n && q[i] == ' ') i++;
        int k = 0;
        while (i < n && q[i] != ' ' && k < 255) w[k++] = q[i++];
        w[k] = 0;
        if (!k) continue;
        char const *hit = strcasestr(name, w);
        if (!hit) {   // subsequence match as a fallback
            char const *p = name;
            for (int j = 0; j < k && p; j++) {
                while (*p && tolower((unsigned char)*p) != tolower((unsigned char)w[j])) p++;
                if (!*p) p = 0; else p++;
            }
            if (!p) return 0;
            score -= 400;
        } else score -= (int)(hit - name);
    }
    return score > 1 ? score : 1;
}

static int palette_list(gb_app *a, int *out)
{
    int sc[NCMDS], n = 0;
    for (int i = 0; i < NCMDS; i++) {
        int s = fuzzy(CMDS[i].name, a->pq, a->pqn);
        if (s > 0) { out[n] = i; sc[n++] = s; }
    }
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && sc[j] > sc[j - 1]; j--) { int t = sc[j]; sc[j] = sc[j - 1]; sc[j - 1] = t; t = out[j]; out[j] = out[j - 1]; out[j - 1] = t; }
    return n;
}

static void palette_open(gb_app *a) { a->focus = F_PALETTE; a->pqn = 0; a->pq[0] = 0; a->psel = 0; a->pscroll = 0; }

// ------------------------------------------------------------ input

static void scroll_by(gb_app *a, float dx, float dy) { a->sx += dx; a->sy += dy; clamp_scroll(a); }

void app_key(gb_app *a, int key, int mods)
{
    int ctrl = mods & M_CTRL, shift = mods & M_SHIFT, alt = mods & M_ALT;
    // global shortcuts
    if (ctrl && key == 'k') { if (a->focus == F_PALETTE) a->focus = F_PAGE; else palette_open(a); return; }
    if (ctrl && key == 'q') { c_quit(a); return; }
    if (a->focus == F_PALETTE) {
        int list[NCMDS], n = palette_list(a, list);
        if (key == K_ESC) { a->focus = F_PAGE; return; }
        if (key == K_UP) { if (a->psel > 0) a->psel--; return; }
        if (key == K_DOWN) { if (a->psel < n - 1) a->psel++; return; }
        if (key == K_ENTER) { a->focus = F_PAGE; if (n) CMDS[list[a->psel < n ? a->psel : 0]].fn(a); return; }
        int sel = 0;
        if (field_key(a, a->pq, &a->pqn, sizeof a->pq, &(int){a->pqn}, &sel, key, mods)) a->psel = 0;
        // the palette's caret is always at the end
        return;
    }
    if (ctrl && key == 'l') { c_open(a); return; }
    if (ctrl && key == 'f') { c_find(a); return; }
    if (alt && key == K_LEFT) { c_back(a); return; }
    if (alt && key == K_RIGHT) { c_forward(a); return; }
    if (key == K_BACK) { c_back(a); return; }
    if (key == K_FORWARD) { c_forward(a); return; }
    if ((ctrl && key == 'r') || key == K_F5) { c_reload(a); return; }
    if (ctrl && (key == '=' || key == '+')) { c_zoomin(a); return; }
    if (ctrl && key == '-') { c_zoomout(a); return; }
    if (ctrl && key == '0') { c_zoomreset(a); return; }
    if (key == K_F12 || (ctrl && shift && key == 'i')) { c_debug(a); return; }
    if (ctrl && shift && key == 'o') { c_outlines(a); return; }
    if (ctrl && shift && key == 't') { c_timings(a); return; }
    if (ctrl && shift && key == 'c') { c_copyurl(a); return; }
    if (ctrl && shift && key == 's') { c_shot(a); return; }
    if (ctrl && key == 'u') { c_source(a); return; }
    if (key == K_F1) { c_help(a); return; }
    if (a->focus == F_ADDR) {
        if (key == K_ESC) { a->focus = F_PAGE; if (a->page) addr_set(a, a->page->url); return; }
        if (key == K_ENTER) { a->focus = F_PAGE; if (a->addrn) app_open(a, a->addr); return; }
        field_key(a, a->addr, &a->addrn, sizeof a->addr, &a->caret, &a->selall, key, mods);
        return;
    }
    if (a->focus == F_FIND) {
        if (key == K_ESC) { a->focus = F_PAGE; a->nm = 0; return; }
        if (key == K_ENTER || key == K_F3) {
            if (a->nm) { a->mcur = (a->mcur + (shift ? a->nm - 1 : 1)) % a->nm; find_show(a); }
            return;
        }
        int sel = 0, caret = a->fqn;
        if (field_key(a, a->fq, &a->fqn, sizeof a->fq, &caret, &sel, key, mods)) { find_update(a); find_show(a); }
        return;
    }
    float line = 40, pagey = css_h(a) * .875f;
    switch (key) {
    case K_ESC: if (a->job) c_stop(a); else if (a->debug && a->pinned) a->pinned = 0; break;
    case K_UP: scroll_by(a, 0, -line); break;
    case K_DOWN: scroll_by(a, 0, line); break;
    case K_LEFT: scroll_by(a, -line, 0); break;
    case K_RIGHT: scroll_by(a, line, 0); break;
    case K_PGUP: scroll_by(a, 0, -pagey); break;
    case K_PGDN: scroll_by(a, 0, pagey); break;
    case K_SPACE: scroll_by(a, 0, shift ? -pagey : pagey); break;
    case K_HOME: if (!ctrl || 1) c_top(a); break;
    case K_END: c_bottom(a); break;
    case K_F3: if (a->nm) { a->mcur = (a->mcur + (shift ? a->nm - 1 : 1)) % a->nm; find_show(a); } break;
    }
}

void app_text(gb_app *a, char const *t)
{
    if (a->focus == F_ADDR) field_text(a->addr, &a->addrn, sizeof a->addr, &a->caret, &a->selall, t);
    else if (a->focus == F_PALETTE) { int c = a->pqn, s = 0; field_text(a->pq, &a->pqn, sizeof a->pq, &c, &s, t); a->psel = 0; }
    else if (a->focus == F_FIND) { int c = a->fqn, s = 0; if (field_text(a->fq, &a->fqn, sizeof a->fq, &c, &s, t)) { find_update(a); find_show(a); } }
}

// Toolbar geometry, device px.
typedef struct { float x0, y0, x1, y1; } rect;
static rect tb_button(gb_app *a, int i) { float d = a->dpr; return (rect){(6 + i * 34) * d, 6 * d, (6 + i * 34 + 30) * d, 34 * d}; }
static rect tb_addr(gb_app *a) { float d = a->dpr; return (rect){112 * d, 6 * d, (float)a->w - 96 * d, 34 * d}; }
static int inside(rect r, float x, float y) { return x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1; }

void app_mouse(gb_app *a, float x, float y)
{
    a->mx = x; a->my = y;
    a->cursor = CUR_ARROW;
    if (y < TOOLBAR * a->dpr) {
        if (inside(tb_addr(a), x, y)) a->cursor = CUR_TEXT;
        for (int i = 0; i < 3; i++) if (inside(tb_button(a, i), x, y)) a->cursor = CUR_HAND;
        a->link = 0;
        return;
    }
    if (!a->page || !a->page->doc) return;
    float s = a->zoom * a->dpr;
    float vx = x / s, vy = (y - TOOLBAR * a->dpr) / s;
    int32_t n = page_hit(a->page, vx, vy, a->sx, a->sy);
    if (a->debug && !a->pinned) {
        int32_t e = n;
        while (e > 0 && a->page->doc->nodes[e].type != GAL_ELEMENT) e = a->page->doc->nodes[e].parent;
        a->hover = e;
    }
    free(a->linkurl);
    a->linkurl = 0;
    a->link = page_link(a->page, n, &a->linkurl);
    gal_cstyle const *st = 0;
    for (int32_t e = n; e > 0 && !st; e = a->page->doc->nodes[e].parent) st = gal_style_of(a->page->doc, e);
    if (a->link) a->cursor = CUR_HAND;
    else if (st && st->cursor == GAL_CURSOR_POINTER) a->cursor = CUR_HAND;
    else if (st && st->cursor == GAL_CURSOR_TEXT) a->cursor = CUR_TEXT;
    else if (n && a->page->doc->nodes[n].type == GAL_TEXT) a->cursor = CUR_TEXT;
    if (a->job) a->cursor = a->cursor == CUR_ARROW ? CUR_WAIT : a->cursor;
}

void app_click(gb_app *a, float x, float y, int button)
{
    if (button == 4) { c_back(a); return; }
    if (button == 5) { c_forward(a); return; }
    if (a->focus == F_PALETTE) {
        // a click on an entry runs it; elsewhere closes the palette
        float d = a->dpr, pw = 560 * d, px = ((float)a->w - pw) / 2, py = (TOOLBAR + 10) * d, rowh = 30 * d;
        int list[NCMDS], n = palette_list(a, list);
        int row = (int)floorf((y - (py + 44 * d)) / rowh);
        a->focus = F_PAGE;
        if (x >= px && x < px + pw && row >= 0 && row < n && row < 14) CMDS[list[row + a->pscroll]].fn(a);
        return;
    }
    app_mouse(a, x, y);
    if (y < TOOLBAR * a->dpr) {
        if (inside(tb_button(a, 0), x, y)) c_back(a);
        else if (inside(tb_button(a, 1), x, y)) c_forward(a);
        else if (inside(tb_button(a, 2), x, y)) { if (a->job) c_stop(a); else c_reload(a); }
        else if (inside(tb_addr(a), x, y)) { if (a->focus != F_ADDR) { a->focus = F_ADDR; a->selall = 1; } else a->selall = 0; }
        return;
    }
    if (a->focus == F_ADDR) { a->focus = F_PAGE; if (a->page) addr_set(a, a->page->url); }
    if (a->debug && button == 1) { a->pinned = !a->pinned; return; }
    if (a->link && a->linkurl && (button == 1 || button == 2)) {
        char *u = gb_strdup(a->linkurl);
        app_open(a, u);
        free(u);
    }
}

void app_wheel(gb_app *a, float dx, float dy, int mods)
{
    if (mods & M_CTRL) { if (dy > 0) c_zoomin(a); else if (dy < 0) c_zoomout(a); return; }
    if (a->focus == F_PALETTE) {
        a->psel -= (int)dy;
        if (a->psel < 0) a->psel = 0;
        return;
    }
    if (mods & M_SHIFT) { dx = dy; dy = 0; }
    // a scroll container under the pointer takes the wheel first
    if (a->page && a->page->doc && a->my >= TOOLBAR * a->dpr) {
        float s = a->zoom * a->dpr;
        int32_t n = page_hit(a->page, a->mx / s, (a->my - TOOLBAR * a->dpr) / s, a->sx, a->sy);
        int32_t b = page_scroller(a->page, n, -dx, -dy);
        if (b >= 0) {
            float mx, my, *sc = a->page->bscroll[b];
            page_scroll_range(a->page, b, &mx, &my);
            sc[0] -= dx * 60; sc[1] -= dy * 60;
            sc[0] = sc[0] < 0 ? 0 : sc[0] > mx ? mx : sc[0];
            sc[1] = sc[1] < 0 ? 0 : sc[1] > my ? my : sc[1];
            a->page->scrolled = 1;
            page_rescroll(a->page);
            app_mouse(a, a->mx, a->my);
            return;
        }
    }
    scroll_by(a, -dx * 60, -dy * 60);
    app_mouse(a, a->mx, a->my);
}

// ------------------------------------------------------------ painting

static uint32_t const BG = 0xfff1f3f4u, LINE = 0xffd0d3d6u, TXT = 0xff202124u, DIM = 0xff5f6368u, ACC = 0xff1a73e8u;

static void rrect_u(gb_canvas *c, rect r, float rad, uint32_t col)
{
    float k[4][2] = {{rad, rad}, {rad, rad}, {rad, rad}, {rad, rad}};
    pt_rrect(c, r.x0, r.y0, r.x1, r.y1, k, col);
}

static float text_u(gb_app *a, int32_t font, float size, float x, float y, char const *s, uint32_t col)
{
    return pt_text(&a->cv, font, size, a->dpr, x, y, s, (ptrdiff_t)strlen(s), col);
}

static float tw_u(gb_app *a, int32_t font, float size, char const *s, ptrdiff_t n)
{
    return font_width(font, size, a->dpr, s, n) * a->dpr;
}

static void paint_toolbar(gb_app *a)
{
    gb_canvas *c = &a->cv;
    float d = a->dpr;
    pt_noclip(c);
    pt_rect(c, 0, 0, (float)a->w, TOOLBAR * d, BG);
    pt_rect(c, 0, TOOLBAR * d - d, (float)a->w, TOOLBAR * d, LINE);
    int enabled[3] = {a->hcur > 0, a->hcur < a->nhist - 1, 1};
    for (int i = 0; i < 3; i++) {
        rect r = tb_button(a, i);
        if (inside(r, a->mx, a->my) && enabled[i]) rrect_u(c, r, 15 * d, 0xffdfe1e5u);
        uint32_t col = enabled[i] ? 0xff474747u : 0xffb0b3b8u;
        float cx = (r.x0 + r.x1) / 2, cy = (r.y0 + r.y1) / 2, k = d;
        if (i < 2) {   // an arrow: shaft and head
            float s = i == 0 ? -1.f : 1.f;
            float ar[] = {cx - 6 * s * k, cy - .9f * k, cx + 1 * s * k, cy - .9f * k, cx + 1 * s * k, cy - 5 * k,
                          cx + 7 * s * k, cy, cx + 1 * s * k, cy + 5 * k, cx + 1 * s * k, cy + .9f * k, cx - 6 * s * k, cy + .9f * k};
            pt_poly(c, ar, 7, col);
        } else if (a->job) {   // stop: a cross
            float w = 1.f * k, l = 5.5f * k;
            float p1[] = {cx - l, cy - l + w, cx - l + w, cy - l, cx + l, cy + l - w, cx + l - w, cy + l};
            float p2[] = {cx + l - w, cy - l, cx + l, cy - l + w, cx - l + w, cy + l, cx - l, cy + l - w};
            pt_poly(c, p1, 4, col);
            pt_poly(c, p2, 4, col);
        } else {   // reload: a ring with a gap and an arrow head
            float R = 6.5f * k, w = 1.7f * k, bw[4] = {w, w, w, w};
            float rr[4][2] = {{R, R}, {R, R}, {R, R}, {R, R}};
            uint32_t cols[4] = {col, col, col, col};
            uint8_t sty[4] = {GAL_BORDERSTYLE_SOLID, GAL_BORDERSTYLE_SOLID, GAL_BORDERSTYLE_SOLID, GAL_BORDERSTYLE_SOLID};
            gb_canvas save = *c;
            pt_clip(c, (int)(cx - R - 1), (int)(cy - R - 1), (int)(cx + R + 2), (int)(cy + R + 2));
            // leave the top-right quarter open
            int gx0 = (int)cx, gy1 = (int)cy;
            gb_canvas left = *c; left.cx1 = gx0 + 1;
            pt_border(&left, cx - R, cy - R, cx + R, cy + R, bw, rr, cols, sty);
            gb_canvas low = *c; low.cx0 = gx0 + 1; low.cy0 = gy1;
            pt_border(&low, cx - R, cy - R, cx + R, cy + R, bw, rr, cols, sty);
            *c = save;
            float hd[] = {cx + R + 2.6f * k, cy - 1.5f * k, cx + R - 3.4f * k, cy - 1.5f * k, cx + R - .4f * k, cy + 2.8f * k};
            pt_poly(c, hd, 3, col);
        }
    }
    rect f = tb_addr(a);
    int foc = a->focus == F_ADDR;
    rrect_u(c, f, 14 * d, foc ? ACC : 0xffffffffu);
    rect in = {f.x0 + 2 * d, f.y0 + 2 * d, f.x1 - 2 * d, f.y1 - 2 * d};
    rrect_u(c, in, 12 * d, 0xffffffffu);
    if (!foc) { rect r = {f.x0, f.y0, f.x1, f.y1}; (void)r; }
    // text, scrolled to keep the caret in view
    float tx = f.x0 + 14 * d, avail = f.x1 - 14 * d - tx, base = f.y0 + 19 * d;
    float cw = tw_u(a, a->uifont, UIFONT, a->addr, a->caret);
    float off = 0;
    if (foc && cw > avail) off = cw - avail + 4 * d;
    gb_canvas save = *c;
    pt_clip(c, (int)tx, (int)f.y0, (int)(f.x1 - 10 * d), (int)f.y1);
    if (foc && a->selall && a->addrn) {
        float w = tw_u(a, a->uifont, UIFONT, a->addr, a->addrn);
        pt_rect(c, tx - off, f.y0 + 6 * d, tx - off + w, f.y1 - 6 * d, 0xffc6dafcu);
    }
    if (!foc && a->addrn) {
        // dim the scheme and path, as browsers do
        char const *host = strstr(a->addr, "://");
        int hs = host ? (int)(host - a->addr) + 3 : 0, he = hs;
        while (he < a->addrn && a->addr[he] != '/') he++;
        float x = tx;
        x += pt_text(c, a->uifont, UIFONT, d, x, base, a->addr, hs, DIM);
        x += pt_text(c, a->uifont, UIFONT, d, x, base, a->addr + hs, he - hs, TXT);
        pt_text(c, a->uifont, UIFONT, d, x, base, a->addr + he, a->addrn - he, DIM);
    } else pt_text(c, a->uifont, UIFONT, d, tx - off, base, a->addr, a->addrn, TXT);
    if (foc && !a->selall) pt_rect(c, tx - off + cw, f.y0 + 7 * d, tx - off + cw + d, f.y1 - 7 * d, TXT);
    *c = save;
    // right side: zoom and the palette hint
    char z[32] = "";
    if (fabsf(a->zoom - 1) > .001f) snprintf(z, sizeof z, "%d%%", (int)roundf(a->zoom * 100));
    float x = f.x1 + 10 * d;
    if (z[0]) x += text_u(a, a->uifont, 12, x, base, z, DIM) + 8 * d;
    text_u(a, a->uifont, 12, x, base, "Ctrl+K", 0xff9aa0a6u);
    if (a->job) {   // a loading bar under the toolbar
        double t = gb_now();
        float w = (float)a->w, p = (float)fmod(t * .6, 1.0);
        pt_rect(c, p * w * .8f, TOOLBAR * d - 3 * d, p * w * .8f + w * .2f, TOOLBAR * d, ACC);
    }
}

static void paint_status(gb_app *a)
{
    char const *s = a->linkurl ? a->linkurl : a->status[0] ? a->status : 0;
    if (!s) return;
    gb_canvas *c = &a->cv;
    float d = a->dpr;
    pt_noclip(c);
    float w = tw_u(a, a->uifont, 12, s, (ptrdiff_t)strlen(s)) + 16 * d;
    if (w > (float)a->w * .7f) w = (float)a->w * .7f;
    rect r = {0, (float)a->h - 24 * d, w, (float)a->h};
    pt_rect(c, r.x0, r.y0, r.x1, r.y1, 0xfff8f9fau);
    pt_rect(c, r.x0, r.y0, r.x1, r.y0 + d, LINE);
    pt_rect(c, r.x1 - d, r.y0, r.x1, r.y1, LINE);
    pt_clip(c, 0, (int)r.y0, (int)(r.x1 - 4 * d), (int)r.y1);
    text_u(a, a->uifont, 12, 8 * d, r.y1 - 8 * d, s, TXT);
    pt_noclip(c);
}

static void shadow_box(gb_app *a, rect r)
{
    float d = a->dpr;
    for (int i = 1; i <= 6; i++) {
        float k[4][2] = {{10 * d, 10 * d}, {10 * d, 10 * d}, {10 * d, 10 * d}, {10 * d, 10 * d}};
        pt_rrect(&a->cv, r.x0 - i * d, r.y0 - i * d + 2 * d, r.x1 + i * d, r.y1 + i * d + 2 * d, k, 0x0a000000u);
    }
    rrect_u(&a->cv, r, 10 * d, 0xffffffffu);
}

static void paint_palette(gb_app *a)
{
    gb_canvas *c = &a->cv;
    float d = a->dpr;
    pt_noclip(c);
    pt_rect(c, 0, 0, (float)a->w, (float)a->h, 0x30000000u);
    int list[NCMDS], n = palette_list(a, list);
    if (a->psel >= n) a->psel = n ? n - 1 : 0;
    int rows = n < 14 ? n : 14;
    if (a->psel < a->pscroll) a->pscroll = a->psel;
    if (a->psel >= a->pscroll + rows) a->pscroll = a->psel - rows + 1;
    float pw = 560 * d, px = ((float)a->w - pw) / 2, py = (TOOLBAR + 10) * d, rowh = 30 * d;
    if (pw > (float)a->w - 20 * d) { pw = (float)a->w - 20 * d; px = 10 * d; }
    rect box = {px, py, px + pw, py + 48 * d + rows * rowh + (n ? 6 * d : 30 * d)};
    shadow_box(a, box);
    float base = py + 28 * d;
    if (a->pqn) text_u(a, a->uifont, 15, px + 16 * d, base, a->pq, TXT);
    else text_u(a, a->uifont, 15, px + 16 * d, base, "Type a command", 0xff9aa0a6u);
    float cw = tw_u(a, a->uifont, 15, a->pq, a->pqn);
    pt_rect(c, px + 16 * d + cw, py + 13 * d, px + 17 * d + cw, py + 33 * d, ACC);
    pt_rect(c, px, py + 42 * d, px + pw, py + 43 * d, 0xffe8eaedu);
    if (!n) text_u(a, a->uifont, 13, px + 16 * d, py + 66 * d, "No matching command", DIM);
    for (int i = 0; i < rows; i++) {
        int k = list[i + a->pscroll];
        float y = py + 46 * d + i * rowh;
        if (i + a->pscroll == a->psel) rrect_u(c, (rect){px + 6 * d, y, px + pw - 6 * d, y + rowh - 2 * d}, 6 * d, 0xffe8f0feu);
        text_u(a, a->uifont, 13.5f, px + 16 * d, y + 19 * d, CMDS[k].name, TXT);
        if (CMDS[k].keys[0]) {
            float w = tw_u(a, a->uifont, 12, CMDS[k].keys, (ptrdiff_t)strlen(CMDS[k].keys));
            text_u(a, a->uifont, 12, px + pw - 16 * d - w, y + 19 * d, CMDS[k].keys, DIM);
        }
    }
}

static void paint_find(gb_app *a)
{
    gb_canvas *c = &a->cv;
    float d = a->dpr;
    pt_noclip(c);
    float w = 340 * d;
    rect r = {(float)a->w - w - 16 * d, (TOOLBAR + 8) * d, (float)a->w - 16 * d, (TOOLBAR + 44) * d};
    shadow_box(a, r);
    float base = r.y0 + 23 * d;
    if (a->fqn) text_u(a, a->uifont, 13.5f, r.x0 + 12 * d, base, a->fq, TXT);
    else text_u(a, a->uifont, 13.5f, r.x0 + 12 * d, base, "Find in page", 0xff9aa0a6u);
    float cw = tw_u(a, a->uifont, 13.5f, a->fq, a->fqn);
    pt_rect(c, r.x0 + 12 * d + cw, r.y0 + 9 * d, r.x0 + 13 * d + cw, r.y1 - 9 * d, ACC);
    char cnt[64];
    snprintf(cnt, sizeof cnt, a->fqn ? "%d/%d" : "", a->nm ? a->mcur + 1 : 0, a->nm);
    float cwid = tw_u(a, a->uifont, 12, cnt, (ptrdiff_t)strlen(cnt));
    text_u(a, a->uifont, 12, r.x1 - 12 * d - cwid, base, cnt, a->fqn && !a->nm ? 0xffd93025u : DIM);
}

// The inspector panel: the element, its boxes and computed style.
static void paint_inspector(gb_app *a)
{
    if (!a->page || !a->page->doc || a->hover <= 0) return;
    gal_doc *d = a->page->doc;
    gb_canvas *c = &a->cv;
    float u = a->dpr, pw = PANELW * u;
    if (pw > (float)a->w * .5f) pw = (float)a->w * .5f;
    float x0 = (float)a->w - pw, y0 = TOOLBAR * u;
    pt_noclip(c);
    pt_rect(c, x0, y0, (float)a->w, (float)a->h, 0xf2ffffffu);
    pt_rect(c, x0, y0, x0 + u, (float)a->h, LINE);
    pt_clip(c, (int)x0, (int)y0, a->w, a->h);
    float x = x0 + 12 * u, y = y0 + 22 * u, lh = 16 * u;
    int32_t n = a->hover;
    gb_buf t = {0};
    gal_str nm = gal_atom_name(d, d->nodes[n].name);
    buf_printf(&t, "%.*s", (int)nm.len, nm.data);
    gal_str id = gal_attr_get(d, n, GAL_A_id), cl = gal_attr_get(d, n, GAL_A_class);
    if (id.data) buf_printf(&t, "#%.*s", (int)id.len, id.data);
    if (cl.data) for (ptrdiff_t i = 0; i < cl.len;) {
        while (i < cl.len && isspace((unsigned char)cl.data[i])) i++;
        ptrdiff_t j = i;
        while (j < cl.len && !isspace((unsigned char)cl.data[j])) j++;
        if (j > i) buf_printf(&t, ".%.*s", (int)(j - i), cl.data + i);
        i = j;
    }
    text_u(a, a->uibold, 14, x, y, t.data, 0xff881280u);
    y += lh * 1.4f;
    t.len = 0;
    int32_t b = gal_box_of(d, n);
    if (b >= 0) {
        gal_box const *bx = &d->boxes[b];
        static char const *const kinds[] = {"block", "inline", "text", "flex", "grid", "table", "replaced", "br", "marker", "custom"};
        buf_printf(&t, "%s box %d  at %.2f, %.2f  size %.2f x %.2f", kinds[bx->kind % 10], b, bx->x, bx->y, bx->w, bx->h);
        text_u(a, a->monofont, 11.5f, x, y, t.data, TXT); y += lh; t.len = 0;
        buf_printf(&t, "margin  %g %g %g %g", bx->margin[0], bx->margin[1], bx->margin[2], bx->margin[3]);
        text_u(a, a->monofont, 11.5f, x, y, t.data, 0xffb26b00u); y += lh; t.len = 0;
        buf_printf(&t, "border  %g %g %g %g", bx->border[0], bx->border[1], bx->border[2], bx->border[3]);
        text_u(a, a->monofont, 11.5f, x, y, t.data, 0xff8a7000u); y += lh; t.len = 0;
        buf_printf(&t, "padding %g %g %g %g", bx->padding[0], bx->padding[1], bx->padding[2], bx->padding[3]);
        text_u(a, a->monofont, 11.5f, x, y, t.data, 0xff3d7a1fu); y += lh; t.len = 0;
        if (bx->style) {
            buf_printf(&t, "font    %s %gpx", font_facename(font_primary(bx->style->font)), bx->style->font_size);
            text_u(a, a->monofont, 11.5f, x, y, t.data, TXT); y += lh; t.len = 0;
        }
    }
    y += lh * .5f;
    text_u(a, a->uibold, 12.5f, x, y, a->pinned ? "Computed style (pinned: click or Esc to release)" : "Computed style (click to pin)", DIM);
    y += lh * 1.2f;
    char *buf = malloc(1 << 16);
    ptrdiff_t len = gal_dump_style(d, n, 0, buf, 1 << 16);
    if (len > (1 << 16)) len = 1 << 16;
    for (ptrdiff_t i = 0; i < len && y < (float)a->h; ) {
        ptrdiff_t j = i;
        while (j < len && buf[j] != '\n') j++;
        ptrdiff_t colon = i;
        while (colon < j && buf[colon] != ':') colon++;
        float w = pt_text(c, a->monofont, 11.5f, u, x, y, buf + i, colon - i, 0xffc80000u);
        pt_text(c, a->monofont, 11.5f, u, x + w, y, buf + colon, j - colon, TXT);
        y += lh;
        i = j + 1;
    }
    free(buf);
    buf_free(&t);
    pt_noclip(c);
}

static void paint_timings(gb_app *a)
{
    if (!a->page) return;
    gb_canvas *c = &a->cv;
    float u = a->dpr;
    gb_times const *t = &a->page->t;
    gal_doc *d = a->page->doc;
    char lines[8][96];
    int n = 0;
    snprintf(lines[n++], 96, "Galley %s", GALLEY_VERSION);
    snprintf(lines[n++], 96, "fetch   %8.1f ms", t->fetch);
    snprintf(lines[n++], 96, "parse   %8.1f ms", t->parse);
    snprintf(lines[n++], 96, "style   %8.1f ms", t->style);
    snprintf(lines[n++], 96, "layout  %8.1f ms", t->layout);
    snprintf(lines[n++], 96, "paint   %8.1f ms", t->paint);
    if (d) snprintf(lines[n++], 96, "%d nodes %d boxes %d runs", d->nnodes, d->nboxes, d->nruns);
    snprintf(lines[n++], 96, "%d sheets %d images %d diags", a->page->nsheets, a->page->nimgs, a->page->ndiags);
    float w = 250 * u, h = (n * 16 + 14) * u;
    float x0 = (float)a->w - w - 12 * u - (a->debug ? PANELW * u : 0), y0 = (float)a->h - h - 30 * u;
    if (x0 < 0) x0 = 0;
    pt_noclip(c);
    rrect_u(c, (rect){x0, y0, x0 + w, y0 + h}, 8 * u, 0xe0202124u);
    for (int i = 0; i < n; i++) text_u(a, a->monofont, 12, x0 + 12 * u, y0 + (20 + i * 16) * u, lines[i], i ? 0xffe8eaedu : 0xff8ab4f8u);
}

gb_canvas *app_paint(gb_app *a)
{
    gb_canvas *c = &a->cv;
    pt_noclip(c);
    if (a->page && a->page->doc) {
        gb_view v = {0};
        v.sx = a->sx; v.sy = a->sy;
        v.ox = 0; v.oy = (int)(TOOLBAR * a->dpr); v.w = a->w; v.h = a->h - v.oy;
        v.hover = a->debug ? a->hover : 0;
        v.outlines = a->outlines;
        v.scrollbars = 1;
        if (a->nm && a->focus == F_FIND) { v.hl_run = a->mrun; v.hl_off = a->moff; v.hl_len = a->mlen; v.nhl = a->nm; v.hl_cur = a->mcur; }
        page_paint(a->page, c, &v);
        // a scroll position bar on the right
        float vh = view_h(a), ch = css_h(a);
        if (a->page->doch > ch + 1) {
            float d = a->dpr, top = TOOLBAR * d;
            float bh = vh * ch / a->page->doch, by = top + (vh - bh) * a->sy / (a->page->doch - ch);
            if (bh < 20 * d) bh = 20 * d;
            pt_noclip(c);
            rrect_u(c, (rect){(float)a->w - 6 * d, by, (float)a->w - 2 * d, by + bh}, 2 * d, 0x66000000u);
        }
    } else {
        pt_rect(c, 0, 0, (float)a->w, (float)a->h, 0xffffffffu);
    }
    paint_toolbar(a);
    if (a->debug) paint_inspector(a);
    if (a->timings) paint_timings(a);
    paint_status(a);
    if (a->focus == F_FIND) paint_find(a);
    if (a->focus == F_PALETTE) paint_palette(a);
    pt_noclip(c);
    return c;
}
