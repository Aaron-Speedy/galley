// Unlicense (public domain): see LICENSE in the repository root
//
// URLs and fetching. http and https go through libcurl (redirects,
// compression, timeouts, a size cap); file: URLs and plain paths read the
// file (a directory becomes a listing); data: URLs are decoded here.
// Every failure is reported in gb_fetch.err, never fatal.
#include "gb.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdarg.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <curl/curl.h>

// ------------------------------------------------------------ utility

static void buf_grow(gb_buf *b, ptrdiff_t n)
{
    if (b->len + n + 1 <= b->cap) return;
    ptrdiff_t c = b->cap ? b->cap : 256;
    while (c < b->len + n + 1) c *= 2;
    char *p = realloc(b->data, (size_t)c);
    if (!p) abort();
    b->data = p;
    b->cap = c;
}

void buf_put(gb_buf *b, void const *p, ptrdiff_t n)
{
    if (n <= 0) { if (!b->data) { buf_grow(b, 0); b->data[0] = 0; } return; }
    buf_grow(b, n);
    memcpy(b->data + b->len, p, (size_t)n);
    b->len += n;
    b->data[b->len] = 0;
}

void buf_puts(gb_buf *b, char const *s) { buf_put(b, s, (ptrdiff_t)strlen(s)); }

void buf_printf(gb_buf *b, char const *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char tmp[512];
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < (int)sizeof tmp) { buf_put(b, tmp, n); return; }
    buf_grow(b, n);
    va_start(ap, fmt);
    vsnprintf(b->data + b->len, (size_t)n + 1, fmt, ap);
    va_end(ap);
    b->len += n;
}

void buf_html(gb_buf *b, char const *s, ptrdiff_t n)
{
    ptrdiff_t run = 0;
    for (ptrdiff_t i = 0; i < n; i++) {
        char const *e = s[i] == '<' ? "&lt;" : s[i] == '>' ? "&gt;" : s[i] == '&' ? "&amp;" : s[i] == '"' ? "&quot;" : 0;
        if (!e) continue;
        buf_put(b, s + run, i - run);
        buf_puts(b, e);
        run = i + 1;
    }
    buf_put(b, s + run, n - run);
}

void buf_free(gb_buf *b) { free(b->data); memset(b, 0, sizeof *b); }

void *gb_xalloc(ptrdiff_t n)
{
    void *p = calloc(1, (size_t)(n > 0 ? n : 1));
    if (!p) { fprintf(stderr, "galley-browser: out of memory\n"); abort(); }
    return p;
}

char *gb_strndup(char const *s, ptrdiff_t n)
{
    char *p = gb_xalloc(n + 1);
    memcpy(p, s, (size_t)n);
    return p;
}

char *gb_strdup(char const *s) { return gb_strndup(s, (ptrdiff_t)strlen(s)); }

double gb_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec * 1e-9;
}

uint64_t gb_hash(void const *p, ptrdiff_t n, uint64_t seed)
{
    uint64_t h = 0xcbf29ce484222325u ^ (seed * 0x9e3779b97f4a7c15u);
    uint8_t const *s = p;
    for (ptrdiff_t i = 0; i < n; i++) h = (h ^ s[i]) * 0x100000001b3u;
    h ^= h >> 31; h *= 0xbf58476d1ce4e5b9u; h ^= h >> 29;
    return h ? h : 1;
}

// ------------------------------------------------------------ URLs

typedef struct { char const *s; ptrdiff_t n; } span;
typedef struct { span scheme, auth, path, query, frag; int hasauth, hasquery, hasfrag; } urlparts;

static void url_split(char const *u, urlparts *p)
{
    memset(p, 0, sizeof *p);
    char const *s = u;
    char const *c = s;
    while (*c && (isalnum((unsigned char)*c) || *c == '+' || *c == '-' || *c == '.')) c++;
    if (*c == ':' && c > s && isalpha((unsigned char)*s)) { p->scheme = (span){s, c - s}; s = c + 1; }
    if (s[0] == '/' && s[1] == '/') {
        s += 2;
        char const *e = s;
        while (*e && *e != '/' && *e != '?' && *e != '#') e++;
        p->auth = (span){s, e - s};
        p->hasauth = 1;
        s = e;
    }
    char const *e = s;
    while (*e && *e != '?' && *e != '#') e++;
    p->path = (span){s, e - s};
    s = e;
    if (*s == '?') {
        e = ++s;
        while (*e && *e != '#') e++;
        p->query = (span){s, e - s};
        p->hasquery = 1;
        s = e;
    }
    if (*s == '#') { p->frag = (span){s + 1, (ptrdiff_t)strlen(s + 1)}; p->hasfrag = 1; }
}

// Remove dot segments from a path (RFC 3986 5.2.4).
static void dedot(gb_buf *out, char const *src, ptrdiff_t n)
{
    char *in = gb_strndup(src, n);
    gb_buf o = {0};
    buf_put(&o, "", 0);
    ptrdiff_t i = 0;
    while (i < n) {
        char *s = in + i;
        ptrdiff_t r = n - i;
        if (r >= 3 && !strncmp(s, "../", 3)) i += 3;
        else if (r >= 2 && !strncmp(s, "./", 2)) i += 2;
        else if (r >= 3 && !strncmp(s, "/./", 3)) i += 2;
        else if (r == 2 && !strncmp(s, "/.", 2)) { i += 1; in[i] = '/'; }
        else if ((r >= 4 && !strncmp(s, "/../", 4)) || (r == 3 && !strncmp(s, "/..", 3))) {
            if (r >= 4) i += 3;
            else { i += 2; in[i] = '/'; }
            while (o.len > 0 && o.data[o.len - 1] != '/') o.len--;
            if (o.len > 0) o.len--;
            o.data[o.len] = 0;
        } else if ((r == 1 && s[0] == '.') || (r == 2 && !strncmp(s, "..", 2))) i = n;
        else {
            ptrdiff_t j = i + (in[i] == '/');
            while (j < n && in[j] != '/') j++;
            buf_put(&o, in + i, j - i);
            i = j;
        }
    }
    buf_put(out, o.data, o.len);
    buf_free(&o);
    free(in);
}

char *url_resolve(char const *base, char const *ref)
{
    // trim surrounding white space and drop tabs and newlines (as browsers do)
    gb_buf r = {0};
    while (*ref && (unsigned char)*ref <= ' ') ref++;
    for (char const *c = ref; *c; c++) if (*c != '\t' && *c != '\n' && *c != '\r') buf_put(&r, c, 1);
    while (r.len && (unsigned char)r.data[r.len - 1] <= ' ') r.data[--r.len] = 0;
    buf_put(&r, "", 0);
    urlparts R, B;
    url_split(r.data, &R);
    url_split(base ? base : "", &B);
    // "http:foo" with the base's scheme is relative in special schemes; keep it simple
    gb_buf o = {0};
    span scheme;
    if (R.scheme.n) {
        scheme = R.scheme;
        buf_put(&o, R.scheme.s, R.scheme.n);
        buf_puts(&o, ":");
        if (R.hasauth) { buf_puts(&o, "//"); buf_put(&o, R.auth.s, R.auth.n); }
        dedot(&o, R.path.s, R.path.n);
        if (R.hasquery) { buf_puts(&o, "?"); buf_put(&o, R.query.s, R.query.n); }
    } else {
        scheme = B.scheme;
        if (B.scheme.n) { buf_put(&o, B.scheme.s, B.scheme.n); buf_puts(&o, ":"); }
        if (R.hasauth) {
            buf_puts(&o, "//"); buf_put(&o, R.auth.s, R.auth.n);
            dedot(&o, R.path.s, R.path.n);
            if (R.hasquery) { buf_puts(&o, "?"); buf_put(&o, R.query.s, R.query.n); }
        } else {
            if (B.hasauth) { buf_puts(&o, "//"); buf_put(&o, B.auth.s, B.auth.n); }
            if (!R.path.n) {
                buf_put(&o, B.path.s, B.path.n);
                if (R.hasquery) { buf_puts(&o, "?"); buf_put(&o, R.query.s, R.query.n); }
                else if (B.hasquery) { buf_puts(&o, "?"); buf_put(&o, B.query.s, B.query.n); }
            } else {
                gb_buf m = {0};
                if (R.path.s[0] == '/') buf_put(&m, R.path.s, R.path.n);
                else {
                    if (B.hasauth && !B.path.n) buf_puts(&m, "/");
                    else {
                        ptrdiff_t k = B.path.n;
                        while (k > 0 && B.path.s[k - 1] != '/') k--;
                        buf_put(&m, B.path.s, k);
                    }
                    buf_put(&m, R.path.s, R.path.n);
                }
                dedot(&o, m.data, m.len);
                buf_free(&m);
                if (R.hasquery) { buf_puts(&o, "?"); buf_put(&o, R.query.s, R.query.n); }
            }
        }
    }
    (void)scheme;
    if (R.hasfrag) { buf_puts(&o, "#"); buf_put(&o, R.frag.s, R.frag.n); }
    // percent-encode spaces, controls, non-ASCII bytes and " < > `, as the
    // URL standard's path, query and fragment encode sets do
    {
        gb_buf e = {0};
        for (ptrdiff_t i = 0; i < o.len; i++) {
            unsigned char ch = (unsigned char)o.data[i];
            if (ch <= ' ' || ch >= 0x7f || ch == '"' || ch == '<' || ch == '>' || ch == '`') {
                char hx[4];
                snprintf(hx, sizeof hx, "%%%02X", ch);
                buf_put(&e, hx, 3);
            } else buf_put(&e, o.data + i, 1);
        }
        buf_free(&o);
        o = e;
    }
    buf_put(&o, "", 0);
    // data:, about:, javascript: and mailto: URLs are opaque: kept as given
    if (R.scheme.n && (!strncasecmp(R.scheme.s, "data", 4) || !strncasecmp(R.scheme.s, "about", 5) ||
                       !strncasecmp(R.scheme.s, "javascript", 10) || !strncasecmp(R.scheme.s, "mailto", 6))) {
        buf_free(&o);
        o.data = gb_strdup(r.data);
    }
    buf_free(&r);
    return o.data;
}

void url_scheme(char const *url, char *out, int cap)
{
    urlparts p;
    url_split(url, &p);
    int n = (int)(p.scheme.n < cap - 1 ? p.scheme.n : cap - 1);
    for (int i = 0; i < n; i++) out[i] = (char)tolower((unsigned char)p.scheme.s[i]);
    out[n] = 0;
}

char const *url_fragment(char const *url)
{
    char const *h = strchr(url, '#');
    return h ? h : url + strlen(url);
}

char *url_from_input(char const *t)
{
    while (*t == ' ') t++;
    ptrdiff_t n = (ptrdiff_t)strlen(t);
    while (n && t[n - 1] == ' ') n--;
    char *s = gb_strndup(t, n);
    char sch[16];
    url_scheme(s, sch, sizeof sch);
    if (sch[0] && strlen(sch) > 1 && (strstr(s, "://") || !strcmp(sch, "about") || !strcmp(sch, "data") || !strcmp(sch, "view-source")))
        return s;
    if (s[0] == '/' || s[0] == '.' || s[0] == '~') {
        gb_buf b = {0};
        buf_puts(&b, "file://");
        if (s[0] == '~') { char const *h = getenv("HOME"); buf_puts(&b, h ? h : ""); buf_puts(&b, s + 1); }
        else if (s[0] == '.') {
            char cwd[4096];
            char *rp = realpath(s, 0);
            if (rp) { buf_puts(&b, rp); free(rp); }
            else { if (getcwd(cwd, sizeof cwd)) buf_puts(&b, cwd); buf_puts(&b, "/"); buf_puts(&b, s); }
        } else buf_puts(&b, s);
        free(s);
        return b.data;
    }
    struct stat st;
    if (!stat(s, &st)) {   // a relative path that exists
        char *rp = realpath(s, 0);
        gb_buf b = {0};
        buf_puts(&b, "file://");
        buf_puts(&b, rp ? rp : s);
        free(rp);
        free(s);
        return b.data;
    }
    gb_buf b = {0};
    buf_puts(&b, "https://");
    buf_puts(&b, s);
    free(s);
    return b.data;
}

// ------------------------------------------------------------ fetching

void net_init(void) { curl_global_init(CURL_GLOBAL_DEFAULT); }

void net_free(gb_fetch *f)
{
    buf_free(&f->body);
    free(f->url); free(f->ctype); free(f->charset);
    memset(f, 0, sizeof *f);
}

static void set_ctype(gb_fetch *f, char const *ct)
{
    free(f->ctype); free(f->charset);
    f->ctype = 0; f->charset = 0;
    if (!ct) return;
    ptrdiff_t n = 0;
    while (ct[n] && ct[n] != ';' && ct[n] != ' ') n++;
    f->ctype = gb_strndup(ct, n);
    for (char *c = f->ctype; *c; c++) *c = (char)tolower((unsigned char)*c);
    char const *cs = strcasestr(ct, "charset=");
    if (cs) {
        cs += 8;
        if (*cs == '"') cs++;
        ptrdiff_t k = 0;
        while (cs[k] && cs[k] != ';' && cs[k] != '"' && cs[k] != ' ') k++;
        f->charset = gb_strndup(cs, k);
        for (char *c = f->charset; *c; c++) *c = (char)tolower((unsigned char)*c);
    }
}

static char const *guess_type(char const *path)
{
    char const *dot = strrchr(path, '.');
    if (!dot) return "text/html";
    static char const *const t[][2] = {
        {".html", "text/html"}, {".htm", "text/html"}, {".xhtml", "text/html"}, {".css", "text/css"},
        {".png", "image/png"}, {".jpg", "image/jpeg"}, {".jpeg", "image/jpeg"}, {".gif", "image/gif"},
        {".webp", "image/webp"}, {".svg", "image/svg+xml"}, {".bmp", "image/bmp"}, {".txt", "text/plain"},
        {".md", "text/plain"}, {".c", "text/plain"}, {".h", "text/plain"}, {".py", "text/plain"},
        {".sh", "text/plain"}, {".json", "text/plain"}, {".js", "text/plain"}, {".xml", "text/plain"},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) if (!strcasecmp(dot, t[i][0])) return t[i][1];
    return "application/octet-stream";
}

static int hexval(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

static void pct_decode(gb_buf *o, char const *s, ptrdiff_t n)
{
    for (ptrdiff_t i = 0; i < n; i++) {
        if (s[i] == '%' && i + 2 < n && hexval(s[i + 1]) >= 0 && hexval(s[i + 2]) >= 0) {
            char c = (char)(hexval(s[i + 1]) * 16 + hexval(s[i + 2]));
            buf_put(o, &c, 1);
            i += 2;
        } else buf_put(o, s + i, 1);
    }
}

static int get_file(char const *url, gb_fetch *f, ptrdiff_t maxbytes)
{
    char const *p = url;
    if (!strncasecmp(p, "file://", 7)) p += 7;
    if (!strncasecmp(p, "localhost/", 10)) p += 9;
    ptrdiff_t n = 0;
    while (p[n] && p[n] != '?' && p[n] != '#') n++;
    gb_buf path = {0};
    pct_decode(&path, p, n);
    buf_put(&path, "", 0);
    f->url = gb_strdup(url);
    struct stat st;
    if (stat(path.data, &st)) {
        snprintf(f->err, sizeof f->err, "cannot open %s", path.data);
        buf_free(&path);
        return 0;
    }
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path.data);
        if (!d) { snprintf(f->err, sizeof f->err, "cannot list %s", path.data); buf_free(&path); return 0; }
        // a listing, sorted by name
        char **names = 0; int nn = 0, cap = 0;
        for (struct dirent *e; (e = readdir(d));) {
            if (!strcmp(e->d_name, ".")) continue;
            if (nn == cap) { cap = cap ? 2 * cap : 64; names = realloc(names, (size_t)cap * sizeof *names); }
            names[nn++] = gb_strdup(e->d_name);
        }
        closedir(d);
        for (int i = 1; i < nn; i++)
            for (int j = i; j > 0 && strcmp(names[j - 1], names[j]) > 0; j--) { char *t = names[j]; names[j] = names[j - 1]; names[j - 1] = t; }
        gb_buf *b = &f->body;
        buf_puts(b, "<!doctype html><meta charset=utf-8><title>");
        buf_html(b, path.data, path.len);
        buf_puts(b, "</title><style>body{font:15px/1.5 sans-serif;margin:2em}a{text-decoration:none}</style><h1>Index of ");
        buf_html(b, path.data, path.len);
        buf_puts(b, "</h1><ul>");
        for (int i = 0; i < nn; i++) {
            gb_buf full = {0};
            buf_printf(&full, "%s/%s", path.data, names[i]);
            struct stat es;
            int dir = !stat(full.data, &es) && S_ISDIR(es.st_mode);
            buf_puts(b, "<li><a href=\"");
            buf_html(b, names[i], (ptrdiff_t)strlen(names[i]));
            if (dir) buf_puts(b, "/");
            buf_puts(b, "\">");
            buf_html(b, names[i], (ptrdiff_t)strlen(names[i]));
            if (dir) buf_puts(b, "/");
            buf_puts(b, "</a>");
            buf_free(&full);
            free(names[i]);
        }
        free(names);
        buf_puts(b, "</ul>");
        if (url[strlen(url) - 1] != '/') { free(f->url); gb_buf u = {0}; buf_puts(&u, url); buf_puts(&u, "/"); f->url = u.data; }
        set_ctype(f, "text/html");
        f->status = 200;
        buf_free(&path);
        return 1;
    }
    if (st.st_size > maxbytes) { snprintf(f->err, sizeof f->err, "file too large"); buf_free(&path); return 0; }
    FILE *fp = fopen(path.data, "rb");
    if (!fp) { snprintf(f->err, sizeof f->err, "cannot read %s", path.data); buf_free(&path); return 0; }
    char tmp[65536];
    for (size_t k; (k = fread(tmp, 1, sizeof tmp, fp)) > 0;) buf_put(&f->body, tmp, (ptrdiff_t)k);
    buf_put(&f->body, "", 0);
    fclose(fp);
    set_ctype(f, guess_type(path.data));
    f->status = 200;
    buf_free(&path);
    return 1;
}

static int get_data(char const *url, gb_fetch *f)
{
    char const *c = strchr(url, ',');
    f->url = gb_strdup(url);
    if (!c) { snprintf(f->err, sizeof f->err, "bad data: URL"); return 0; }
    gb_buf meta = {0};
    buf_put(&meta, url + 5, c - (url + 5));
    int b64 = meta.len >= 7 && !strcasecmp(meta.data + meta.len - 7, ";base64");
    if (b64) meta.data[meta.len -= 7] = 0;
    set_ctype(f, meta.len ? meta.data : "text/plain");
    buf_free(&meta);
    gb_buf raw = {0};
    pct_decode(&raw, c + 1, (ptrdiff_t)strlen(c + 1));
    buf_put(&raw, "", 0);
    if (!b64) { f->body = raw; f->status = 200; return 1; }
    uint32_t acc = 0; int bits = 0;
    for (ptrdiff_t i = 0; i < raw.len; i++) {
        int ch = (unsigned char)raw.data[i], v;
        if (ch >= 'A' && ch <= 'Z') v = ch - 'A';
        else if (ch >= 'a' && ch <= 'z') v = ch - 'a' + 26;
        else if (ch >= '0' && ch <= '9') v = ch - '0' + 52;
        else if (ch == '+' || ch == '-') v = 62;
        else if (ch == '/' || ch == '_') v = 63;
        else continue;
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) { bits -= 8; char o = (char)(acc >> bits); buf_put(&f->body, &o, 1); }
    }
    buf_put(&f->body, "", 0);
    buf_free(&raw);
    f->status = 200;
    return 1;
}

typedef struct { gb_fetch *f; ptrdiff_t max; int over; } sink;

static size_t on_data(char *p, size_t sz, size_t n, void *u)
{
    sink *s = u;
    size_t k = sz * n;
    if (s->f->body.len + (ptrdiff_t)k > s->max) { s->over = 1; return 0; }
    buf_put(&s->f->body, p, (ptrdiff_t)k);
    return k;
}

static CURL *easy_for(char const *url, sink *s)
{
    CURL *c = curl_easy_init();
    if (!c) return 0;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, GB_UA);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 45L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, s);
    curl_easy_setopt(c, CURLOPT_COOKIEFILE, "");   // session cookies, for redirect loops
    static struct curl_slist *hdr;
    if (!hdr) {
        hdr = curl_slist_append(hdr, "Accept: text/html,application/xhtml+xml,text/css,image/png,image/jpeg,image/gif,image/webp,*/*;q=0.8");
        hdr = curl_slist_append(hdr, "Accept-Language: en-US,en;q=0.9");
    }
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdr);
    return c;
}

static int finish_easy(CURL *c, CURLcode rc, sink *s)
{
    gb_fetch *f = s->f;
    long code = 0;
    char *eff = 0, *ct = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &eff);
    curl_easy_getinfo(c, CURLINFO_CONTENT_TYPE, &ct);
    free(f->url);
    f->url = gb_strdup(eff ? eff : "");
    set_ctype(f, ct);
    f->status = (int)code;
    buf_put(&f->body, "", 0);
    if (rc != CURLE_OK) {
        snprintf(f->err, sizeof f->err, "%s", s->over ? "response too large" : curl_easy_strerror(rc));
        f->status = 0;
        return 0;
    }
    if (code < 200 || code >= 300) {
        snprintf(f->err, sizeof f->err, "HTTP %ld", code);
        return 0;
    }
    return 1;
}

int net_get(char const *url, gb_fetch *f, ptrdiff_t maxbytes)
{
    memset(f, 0, sizeof *f);
    char sch[16];
    url_scheme(url, sch, sizeof sch);
    if (!strcmp(sch, "data")) return get_data(url, f);
    if (!strcmp(sch, "file") || !sch[0]) return get_file(url, f, maxbytes);
    if (strcmp(sch, "http") && strcmp(sch, "https")) {
        f->url = gb_strdup(url);
        snprintf(f->err, sizeof f->err, "unsupported scheme \"%s\"", sch);
        return 0;
    }
    sink s = {f, maxbytes, 0};
    CURL *c = easy_for(url, &s);
    if (!c) { snprintf(f->err, sizeof f->err, "curl failed to start"); return 0; }
    char fu[4096];
    ptrdiff_t n = url_fragment(url) - url;
    snprintf(fu, sizeof fu, "%.*s", (int)n, url);
    curl_easy_setopt(c, CURLOPT_URL, fu);
    CURLcode rc = curl_easy_perform(c);
    int ok = finish_easy(c, rc, &s);
    curl_easy_cleanup(c);
    return ok;
}

void net_get_many(char const *const *urls, int n, gb_fetch *out, ptrdiff_t maxbytes)
{
    CURLM *m = curl_multi_init();
    curl_multi_setopt(m, CURLMOPT_MAX_TOTAL_CONNECTIONS, 8L);
    curl_multi_setopt(m, CURLMOPT_MAX_HOST_CONNECTIONS, 6L);
    sink *sinks = gb_xalloc((ptrdiff_t)n * (ptrdiff_t)sizeof *sinks);
    CURL **easies = gb_xalloc((ptrdiff_t)n * (ptrdiff_t)sizeof *easies);
    int active = 0;
    for (int i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof out[i]);
        char sch[16];
        url_scheme(urls[i], sch, sizeof sch);
        if (strcmp(sch, "http") && strcmp(sch, "https")) { net_get(urls[i], &out[i], maxbytes); continue; }
        sinks[i] = (sink){&out[i], maxbytes, 0};
        easies[i] = easy_for(urls[i], &sinks[i]);
        if (!easies[i]) { snprintf(out[i].err, sizeof out[i].err, "curl failed to start"); continue; }
        curl_easy_setopt(easies[i], CURLOPT_PRIVATE, (char *)&sinks[i]);
        curl_multi_add_handle(m, easies[i]);
        active++;
    }
    int running = active;
    double t0 = gb_now();
    while (running) {
        curl_multi_perform(m, &running);
        if (running) curl_multi_poll(m, 0, 0, 200, 0);
        if (gb_now() - t0 > 60) break;   // a hard cap on the whole batch
    }
    CURLMsg *msg;
    int left;
    while ((msg = curl_multi_info_read(m, &left)))
        if (msg->msg == CURLMSG_DONE) {
            sink *s = 0;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_PRIVATE, (char **)&s);
            if (s) finish_easy(msg->easy_handle, msg->data.result, s);
        }
    for (int i = 0; i < n; i++)
        if (easies[i]) {
            if (!out[i].status && !out[i].err[0]) snprintf(out[i].err, sizeof out[i].err, "timed out");
            curl_multi_remove_handle(m, easies[i]);
            curl_easy_cleanup(easies[i]);
        }
    curl_multi_cleanup(m);
    free(sinks);
    free(easies);
}

// ------------------------------------------------------------ charsets

static uint16_t const cp1252[32] = {
    0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f,
    0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178,
};

static void put_utf8(gb_buf *o, uint32_t c)
{
    char b[4]; int n;
    if (c < 0x80) { b[0] = (char)c; n = 1; }
    else if (c < 0x800) { b[0] = (char)(0xc0 | c >> 6); b[1] = (char)(0x80 | (c & 63)); n = 2; }
    else if (c < 0x10000) { b[0] = (char)(0xe0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 63)); b[2] = (char)(0x80 | (c & 63)); n = 3; }
    else { b[0] = (char)(0xf0 | c >> 18); b[1] = (char)(0x80 | (c >> 12 & 63)); b[2] = (char)(0x80 | (c >> 6 & 63)); b[3] = (char)(0x80 | (c & 63)); n = 4; }
    buf_put(o, b, n);
}

static void sniff_meta(gb_buf const *b, char *out, int cap)
{
    out[0] = 0;
    ptrdiff_t n = b->len < 2048 ? b->len : 2048;
    for (ptrdiff_t i = 0; i + 8 < n; i++) {
        if (strncasecmp(b->data + i, "charset=", 8)) continue;
        ptrdiff_t j = i + 8;
        if (j < n && (b->data[j] == '"' || b->data[j] == '\'')) j++;
        int k = 0;
        while (j < n && k < cap - 1 && (isalnum((unsigned char)b->data[j]) || b->data[j] == '-' || b->data[j] == '_')) out[k++] = (char)tolower((unsigned char)b->data[j++]);
        out[k] = 0;
        return;
    }
}

void net_to_utf8(gb_buf *b, char const *charset, int html)
{
    char cs[40] = {0};
    if (b->len >= 2 && ((uint8_t)b->data[0] == 0xff && (uint8_t)b->data[1] == 0xfe)) snprintf(cs, sizeof cs, "utf-16le");
    else if (b->len >= 2 && ((uint8_t)b->data[0] == 0xfe && (uint8_t)b->data[1] == 0xff)) snprintf(cs, sizeof cs, "utf-16be");
    else if (b->len >= 3 && !memcmp(b->data, "\xef\xbb\xbf", 3)) return;
    else if (charset) snprintf(cs, sizeof cs, "%s", charset);
    else if (html) sniff_meta(b, cs, sizeof cs);
    int latin = !strcmp(cs, "windows-1252") || !strcmp(cs, "iso-8859-1") || !strcmp(cs, "latin1") ||
                !strcmp(cs, "us-ascii") || !strcmp(cs, "iso-8859-15") || !strcmp(cs, "cp1252") || !strcmp(cs, "ascii");
    int u16le = !strcmp(cs, "utf-16le") || !strcmp(cs, "utf-16"), u16be = !strcmp(cs, "utf-16be");
    if (!latin && !u16le && !u16be) return;
    gb_buf o = {0};
    if (latin) {
        for (ptrdiff_t i = 0; i < b->len; i++) {
            uint8_t c = (uint8_t)b->data[i];
            put_utf8(&o, c >= 0x80 && c < 0xa0 ? cp1252[c - 0x80] : c);
        }
    } else {
        ptrdiff_t i = (b->len >= 2 && ((uint8_t)b->data[0] == 0xff || (uint8_t)b->data[0] == 0xfe)) ? 2 : 0;
        for (; i + 1 < b->len; i += 2) {
            uint32_t c = u16be ? ((uint8_t)b->data[i] << 8 | (uint8_t)b->data[i + 1]) : ((uint8_t)b->data[i + 1] << 8 | (uint8_t)b->data[i]);
            if (c >= 0xd800 && c < 0xdc00 && i + 3 < b->len) {
                uint32_t d = u16be ? ((uint8_t)b->data[i + 2] << 8 | (uint8_t)b->data[i + 3]) : ((uint8_t)b->data[i + 3] << 8 | (uint8_t)b->data[i + 2]);
                if (d >= 0xdc00 && d < 0xe000) { c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00); i += 2; }
            }
            put_utf8(&o, c);
        }
    }
    buf_put(&o, "", 0);
    buf_free(b);
    *b = o;
}
