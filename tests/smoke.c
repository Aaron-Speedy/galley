#define GALLEY_IMPLEMENTATION
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdio.h>
int main(void)
{
    gal_arena a = gal_newarena(1 << 16);
    gal_ctx *cx = gal_new(&a, 0);
    printf("ctx %p atom div=%d\n", (void *)cx, GAL_A_div);
    gal_freechain(&a);
    return 0;
}
