// ----------------------------------------------------------------------
// Layout: text into pieces, and measuring
// ----------------------------------------------------------------------

// Simple case mapping for text-transform: ASCII and Latin-1. (Full
// Unicode case mapping needs tables the core does not carry.)
static i32 gal_toupper_cp_(i32 c)
{
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0xe0 && c <= 0xfe && c != 0xf7) return c - 32;
    if (c == 0xff) return 0x178;
    return c;
}
static i32 gal_tolower_cp_(i32 c)
{
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xc0 && c <= 0xde && c != 0xd7) return c + 32;
    return c;
}
static b32 gal_isletter_cp_(i32 c) { return gal_isalpha_(c) || gal_isdigit_(c) || c >= 0xc0; }

// Ideographs and other characters between which lines may break.
static b32 gal_isideo_(i32 c)
{
    return (c >= 0x2e80 && c <= 0x9fff) || (c >= 0xac00 && c <= 0xd7af) || (c >= 0xf900 && c <= 0xfaff) ||
           (c >= 0x20000 && c <= 0x3ffff) || (c >= 0x3040 && c <= 0x30ff);
}

// The default break classes for a word (no spaces in it): breaks after
// hyphens between letters, and around ideographs.
static void gal_defaultbreaks_(gal_str w, u8 *out, i32 wordbreak)
{
    i32 prev = 0;
    iz i = 0;
    while (i < w.len) {
        iz j = i;
        i32 c = gal_utf8_((u8 const *)w.data, w.len, &j);
        u8 cls = GAL_BRK_NONE;
        if (i > 0) {
            if ((prev == '-' || prev == 0x2010) && gal_isletter_cp_(c)) cls = GAL_BRK_ALLOW;
            else if (wordbreak != GAL_WORDBREAK_KEEP_ALL && (gal_isideo_(c) || gal_isideo_(prev))) cls = GAL_BRK_ALLOW;
            else if (wordbreak == GAL_WORDBREAK_BREAK_ALL && gal_isletter_cp_(c) && gal_isletter_cp_(prev)) cls = GAL_BRK_ALLOW;
            else if (prev == 0xad) cls = GAL_BRK_HYPHEN;   // soft hyphen
            else if (prev == 0x200b) cls = GAL_BRK_ALLOW;   // zero width space
        }
        for (iz k = i; k < j; k++) out[k] = k == i ? cls : GAL_BRK_NONE;
        prev = c;
        i = j;
    }
}

typedef struct {
    gal_buf out;          // processed text of the box being built
    b32 prevspace;        // the last character emitted in the context was a collapsible space
    b32 prevword;         // ... was part of a word (no break between boxes)
    b32 capnext;          // capitalize: next letter starts a word
    // where pieces go: the layout's array, or a job's own (merged after)
    gal_t *t;
    gal_piece *pc; i32 npc, cpc;
    u8 *brk; i32 cbrk;    // break classes of the current word (reused)
} gal_wsstate;

// Append one piece to the state's piece array.
static gal_piece *gal_pcpush_(gal_wsstate *W, i32 kind, i32 off, i32 len, i32 soff, i32 slen, u8 brk)
{
    gal_piece *p = PUSH(W->t, W->pc, W->npc, W->cpc);
    p->kind = (u8)kind;
    p->off = off; p->len = len; p->soff = soff; p->slen = slen;
    p->brk = brk;
    return p;
}

// Append text to the processed buffer, applying text-transform.
static void gal_emit_(gal_L *L, gal_wsstate *W, gal_cstyle const *s, char const *p, iz n)
{
    i32 tt = s->text_transform;
    (void)L;
    if (tt == GAL_TEXTTRANSFORM_NONE || tt == GAL_TEXTTRANSFORM_FULL_WIDTH) { gal_bput_(W->t, &W->out, p, n); return; }
    iz i = 0;
    while (i < n) {
        iz j = i;
        i32 c = gal_utf8_((u8 const *)p, n, &j);
        if (tt == GAL_TEXTTRANSFORM_UPPERCASE) c = gal_toupper_cp_(c);
        else if (tt == GAL_TEXTTRANSFORM_LOWERCASE) c = gal_tolower_cp_(c);
        else if (tt == GAL_TEXTTRANSFORM_CAPITALIZE) {
            if (W->capnext && gal_isletter_cp_(c)) c = gal_toupper_cp_(c);
            W->capnext = !gal_isletter_cp_(c);
        }
        char u[4];
        gal_bput_(W->t, &W->out, u, gal_utf8enc_(c, u));
        i = j;
    }
}

// Process a text box's source text into pieces (white-space, transform,
// break opportunities). W carries state across the context's boxes.
static void gal_textpieces_(gal_L *L, i32 b, gal_wsstate *W)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_cstyle const *s = x->style;
    gal_str src = X->text;
    u8 const *u = (u8 const *)src.data;
    iz n = src.len;
    i32 ws = s->ws_collapse;
    b32 collapse = ws == GAL_WSCOLLAPSE_COLLAPSE || ws == GAL_WSCOLLAPSE_PRESERVE_BREAKS;
    b32 keepbreaks = ws != GAL_WSCOLLAPSE_COLLAPSE;
    b32 wrap = s->text_wrap != GAL_TEXTWRAP_NOWRAP;
    W->out.data = 0; W->out.len = 0; W->out.cap = 0;
    X->pc = W->npc;
    if (x->kind == GAL_BOX_MARKER) {
        // marker text is kept as written (white-space: pre)
        collapse = 0;
        keepbreaks = 0;
        wrap = 0;
    }
    u8 *brk = 0;
    iz i = 0;
    while (i < n) {
        u8 c = u[i];
        b32 isws = c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
        if (isws) {
            if (collapse) {
                // a run of white space: a forced break for preserved newlines
                iz j = i;
                b32 nl = 0;
                while (j < n && (u[j] == ' ' || u[j] == '\t' || u[j] == '\n' || u[j] == '\r' || u[j] == '\f')) {
                    if (u[j] == '\n' && keepbreaks) nl = 1;
                    j++;
                }
                if (nl) {
                    // spaces around the newline go; each newline breaks
                    if (W->npc > X->pc && W->pc[W->npc - 1].kind == GAL_PK_SPACE && W->pc[W->npc - 1].hang) {
                        W->pc[W->npc - 1].w = 0;
                        W->pc[W->npc - 1].len = 0;
                    }
                    for (iz k = i; k < j; k++) {
                        if (u[k] != '\n') continue;
                        gal_pcpush_(W, GAL_PK_BREAK, W->out.len, 0, (i32)k, 1, GAL_BRK_MUST);
                    }
                    W->prevspace = 1;
                    W->prevword = 0;
                } else if (!W->prevspace) {
                    i32 off = W->out.len;
                    gal_bputc_(W->t, &W->out, ' ');
                    gal_piece *p = gal_pcpush_(W, GAL_PK_SPACE, off, 1, (i32)i, (i32)(j - i), GAL_BRK_NONE);
                    p->hang = 1;
                    W->prevspace = 1;
                    W->prevword = 0;
                } else {
                    // collapsed into the previous space (keep the source span)
                    if (W->npc > X->pc && W->pc[W->npc - 1].kind == GAL_PK_SPACE) W->pc[W->npc - 1].slen = (i32)(j - W->pc[W->npc - 1].soff);
                }
                W->capnext = 1;
                i = j;
                continue;
            }
            // preserved
            if (c == '\n' || c == '\r' || c == '\f') {
                if (c == '\r' && i + 1 < n && u[i + 1] == '\n') { i++; continue; }
                gal_pcpush_(W, GAL_PK_BREAK, W->out.len, 0, (i32)i, 1, GAL_BRK_MUST);
                W->prevspace = 0;
                W->prevword = 0;
                i++;
                continue;
            }
            i32 off = W->out.len;
            gal_bputc_(W->t, &W->out, (char)c);
            gal_piece *p = gal_pcpush_(W, c == '\t' ? GAL_PK_TAB : GAL_PK_SPACE, off, 1, (i32)i, 1, GAL_BRK_NONE);
            // pre-wrap spaces hang at the end of a line; break-spaces do not
            p->hang = (u8)(ws == GAL_WSCOLLAPSE_PRESERVE && wrap);
            W->prevspace = 0;
            W->prevword = 0;
            W->capnext = 1;
            i++;
            continue;
        }
        // a word: up to the next white space
        iz j = i;
        while (j < n && !(u[j] == ' ' || u[j] == '\t' || u[j] == '\n' || u[j] == '\r' || u[j] == '\f')) j++;
        gal_str w = {(char const *)u + i, j - i};
        // break opportunities within the word
        if (!brk || 1) {
            if (w.len > W->cbrk) {
                i32 nc = W->cbrk ? W->cbrk : 64;
                while (nc < w.len) { if (nc > 0x3fffffff / 2) gal_oom_(W->t); nc *= 2; }
                W->brk = NEWRAW(W->t, nc, u8);
                W->cbrk = nc;
            }
            brk = W->brk;
            gal_host const *h = &L->cx->host;
            if (h->breaks) h->breaks(h->ctx, w, s->lang, brk);
            else gal_defaultbreaks_(w, brk, s->word_break);
            // split the word at its opportunities into pieces
            iz a = 0;
            for (iz k = 1; k <= w.len; k++) {
                if (k < w.len && (brk[k] == GAL_BRK_NONE || !wrap)) continue;
                i32 off = W->out.len;
                gal_emit_(L, W, s, w.data + a, k - a);
                u8 pb;
                if (a == 0) pb = (W->prevspace || !W->prevword) && wrap && W->npc > 0 ? GAL_BRK_ALLOW : GAL_BRK_NONE;
                else pb = brk[a];
                if (a == 0 && !W->prevspace && W->prevword) pb = GAL_BRK_NONE;
                if (!wrap) pb = GAL_BRK_NONE;
                gal_pcpush_(W, GAL_PK_WORD, off, W->out.len - off, (i32)(i + a), (i32)(k - a), pb);
                a = k;
            }
        }
        W->prevspace = 0;
        W->prevword = 1;
        i = j;
    }
    X->npc = W->npc - X->pc;
    X->text.data = W->out.data ? W->out.data : "";
    X->text.len = W->out.len;
}

// The processed text of a piece.
static gal_str gal_pctext_(gal_L *L, i32 b, gal_piece const *p)
{
    gal_str r = {L->X[b].text.data + p->off, p->len};
    return r;
}

static i32 gal_cpcount_(gal_str s)
{
    i32 n = 0;
    for (iz i = 0; i < s.len; i++) n += ((u8)s.data[i] & 0xc0) != 0x80;
    return n;
}

static void gal_hostmeasure_(gal_ctx *cx, i32 font, f32 size, gal_str const *runs, i32 n, f32 *w)
{
    if (cx->host.measure) { cx->host.measure(cx->host.ctx, font, size, runs, n, w); return; }
    for (i32 i = 0; i < n; i++) w[i] = (f32)gal_cpcount_(runs[i]) * size;
}

// Measure the pieces of text boxes [b0, b1) of the list: words and spaces
// in one host call per box (a batch), plus letter- and word-spacing.
typedef struct { gal_L *L; i32 *boxes; i32 n; gal_t *wt; } gal_measurejob;

static void gal_measurebox_(gal_L *L, gal_t *t, i32 b)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_cstyle const *s = x->style;
    i32 n = X->npc;
    if (!n) return;
    gal_mark mk = gal_save(t->arena);
    gal_str *runs = NEWRAW(t, n, gal_str);
    f32 *w = NEWRAW(t, n, f32);
    i32 k = 0;
    for (i32 q = 0; q < n; q++) {
        gal_piece *p = &L->pc[X->pc + q];
        if (p->kind == GAL_PK_WORD || p->kind == GAL_PK_SPACE) runs[k++] = gal_pctext_(L, b, p);
    }
    gal_hostmeasure_(L->cx, s->font, s->font_size, runs, k, w);
    k = 0;
    for (i32 q = 0; q < n; q++) {
        gal_piece *p = &L->pc[X->pc + q];
        if (p->kind == GAL_PK_WORD || p->kind == GAL_PK_SPACE) {
            f32 v = w[k++];
            gal_str tx = gal_pctext_(L, b, p);
            v += s->letter_spacing * (f32)gal_cpcount_(tx);
            if (p->kind == GAL_PK_SPACE) v += s->word_spacing;
            p->w = p->len ? v : 0;
        }
    }
    gal_reset(t->arena, mk);
}

static void gal_measurejob_(void *arg, i32 i, i32 w)
{
    gal_measurejob *J = (gal_measurejob *)arg;
    (void)w;
    i32 b0 = i * 256, b1 = b0 + 256 < J->n ? b0 + 256 : J->n;
    // scratch only: a thread-local arena on the stack
    char buf[1 << 14];
    gal_arena a;
    gal_zero_(&a, (iz)sizeof(a));
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = J->L->cx;
    t.arena = &a;
    for (i32 q = b0; q < b1; q++) {
        i32 b = J->boxes[q];
        // big boxes may need more scratch than the stack buffer: then the
        // pieces are measured in slices
        gal_lb *X = &J->L->X[b];
        i32 total = X->npc, first = X->pc;
        i32 slice = (i32)((sizeof(buf) - 64) / (sizeof(gal_str) + sizeof(f32) + 16));
        for (i32 s0 = 0; s0 < total; s0 += slice) {
            a.beg = buf;
            a.end = buf + sizeof(buf);
            X->pc = first + s0;
            X->npc = total - s0 < slice ? total - s0 : slice;
            gal_measurebox_(J->L, &t, b);
        }
        X->pc = first;
        X->npc = total;
    }
}
