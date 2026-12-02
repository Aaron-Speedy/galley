
// ----------------------------------------------------------------------
// Layout
// ----------------------------------------------------------------------

typedef struct gal_lctx gal_lctx;

// A custom display type's layout (gal_ext_display): lay out the children
// of box within the available inline size, place them with
// gal_place_child, and store the content size in *w and *h. availh is
// the definite block size, or a negative number when it is not known.
typedef void (*gal_layoutfn)(void *ctx, gal_lctx *, int32_t box,
                             float availw, float availh, float *w, float *h);
