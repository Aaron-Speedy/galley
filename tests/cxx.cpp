// The header used from C++: declarations only (the implementation is
// compiled as C and linked).
#include "../galley.h"
#include <cstdio>

int main()
{
    gal_arena a = gal_newarena(1 << 16);
    gal_ctx *cx = gal_new(&a, nullptr);
    gal_doc *d = gal_parse(cx, &a, GAL_S("<p style='width:50px'>hi</p>"));
    gal_media m = gal_screen(800, 600);
    int ok = gal_style(d, &m) && gal_layout(d, &m) && d->nboxes > 0;
    gal_freechain(&a);
    if (!ok) { std::printf("C++: failed\n"); return 1; }
    return 0;
}
