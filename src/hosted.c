// ----------------------------------------------------------------------
// The hosted layer: malloc, files, pthreads
// ----------------------------------------------------------------------
#ifdef GALLEY_HOSTED
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>

static void *gal_hostgrow_(void *ctx, iz *size)
{
    iz want = *size, block = (iz)(uintptr_t)ctx;
    if (want < block) want = block;
    void *p = malloc((size_t)want);
    if (p) *size = want;
    return p;
}

static void gal_hostdrop_(void *ctx, void *p, iz size)
{
    (void)ctx;
    (void)size;
    free(p);
}

gal_arena gal_newarena(ptrdiff_t blocksize)
{
    gal_arena a;
    gal_zero_(&a, (iz)sizeof(a));
    a.grow = gal_hostgrow_;
    a.drop = gal_hostdrop_;
    a.ctx  = (void *)(uintptr_t)(blocksize > 4096 ? blocksize : 4096);
    return a;
}

gal_str gal_readfile(gal_arena *a, char const *path)
{
    gal_str r = {0, 0};
    FILE *f = fopen(path, "rb");
    if (!f) return r;
    iz cap = 1 << 16, len = 0;
    char *buf = (char *)gal_alloc(a, cap, 16);
    while (buf) {
        size_t n = fread(buf + len, 1, (size_t)(cap - len), f);
        len += (iz)n;
        if (len < cap) break;
        char *nb = (char *)gal_alloc(a, cap*2, 16);
        if (nb) gal_cpy_(nb, buf, len);
        buf = nb;
        cap *= 2;
    }
    if (buf && !ferror(f)) {
        r.data = buf;
        r.len = len;
    }
    fclose(f);
    return r;
}

int32_t gal_hostfetch(void *ctx, gal_str base, gal_str url, gal_arena *a, gal_str *out)
{
    char path[4096];
    iz n = 0;
    b32 allowabs = ctx && *(int32_t *)ctx;
    if (url.len > 7 && gal_strieq_((gal_str){url.data, 7}, S("file://"))) { url.data += 7; url.len -= 7; }
    for (iz i = 0; i < url.len; i++) if (url.data[i] == ':' ) return 0;   // other schemes
    if (url.len && url.data[0] == '/') {
        if (!allowabs) return 0;
    } else {
        if (base.len > 7 && gal_strieq_((gal_str){base.data, 7}, S("file://"))) { base.data += 7; base.len -= 7; }
        iz slash = -1;
        for (iz i = 0; i < base.len; i++) if (base.data[i] == '/') slash = i;
        if (slash >= 0) {
            if (slash + 1 >= (iz)sizeof(path)) return 0;
            gal_cpy_(path, base.data, slash + 1);
            n = slash + 1;
        }
    }
    // the query and fragment are not part of a file name
    iz ul = 0;
    while (ul < url.len && url.data[ul] != '?' && url.data[ul] != '#') ul++;
    if (n + ul + 1 > (iz)sizeof(path)) return 0;
    gal_cpy_(path + n, url.data, ul);
    n += ul;
    path[n] = 0;
    gal_str r = gal_readfile(a, path);
    if (!r.data) return 0;
    *out = r;
    return 1;
}

// gal_hostthreads: each run makes its threads and joins them; jobs are
// taken from a shared counter. Runs are few (a handful per document
// stage), so thread creation is not worth a pool's complexity.
long sysconf(int);
typedef struct {
    pthread_mutex_t take;
    i32 n;
} gal_hpool;

typedef struct {
    gal_hpool *p;
    void (*job)(void *, i32, i32);
    void *arg;
    i32   n, *next, w;
} gal_hrun;

static void *gal_hwork_(void *arg)
{
    gal_hrun *r = (gal_hrun *)arg;
    for (;;) {
        pthread_mutex_lock(&r->p->take);
        i32 i = (*r->next)++;
        pthread_mutex_unlock(&r->p->take);
        if (i >= r->n) break;
        r->job(r->arg, i, r->w);
    }
    return 0;
}

static void gal_hrunall_(void *ctx, i32 n, void (*job)(void *, i32, i32), void *arg)
{
    gal_hpool *p = (gal_hpool *)ctx;
    i32 nt = p->n < n ? p->n : n, next = 0;
    gal_hrun r[64];
    pthread_t t[64];
    b32 made[64] = {0};
    for (i32 k = 0; k < nt; k++) {
        r[k].p = p; r[k].job = job; r[k].arg = arg; r[k].n = n; r[k].next = &next; r[k].w = k;
        if (k) made[k] = !pthread_create(&t[k], 0, gal_hwork_, &r[k]);
    }
    gal_hwork_(&r[0]);   // this thread too (and any work a thread failed to take)
    for (i32 k = 1; k < nt; k++) if (made[k]) pthread_join(t[k], 0);
}

void gal_hostthreads(gal_ctx *cx, int32_t n)
{
    if (!cx) return;
    if (n <= 0) n = (i32)sysconf(84);   // _SC_NPROCESSORS_ONLN (Linux)
    if (n > 64) n = 64;
    if (n < 2) { gal_threads(cx, 0); return; }
    gal_hpool *p = (gal_hpool *)gal_alloc(cx->arena, (iz)sizeof(gal_hpool), (iz)gal_alignof_(gal_hpool));
    if (!p) return;
    pthread_mutex_init(&p->take, 0);
    p->n = n;
    gal_workers w;
    w.run = gal_hrunall_;
    w.ctx = p;
    w.nworkers = n;
    gal_threads(cx, &w);
}
#endif  // GALLEY_HOSTED
