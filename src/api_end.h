#ifdef GALLEY_HOSTED
// A growable arena backed by malloc, with blocks of at least blocksize.
// Free it with gal_freechain.
gal_arena gal_newarena(ptrdiff_t blocksize);
// Read a whole file into the arena; a null string on failure.
gal_str   gal_readfile(gal_arena *, char const *path);
// A gal_host.fetch for local files: url is resolved against the
// directory of base (file:// prefixes are dropped); absolute paths and
// other schemes are refused unless allow_abs is set in ctx (a pointer to
// an int32_t, or null for refusing).
int32_t   gal_hostfetch(void *ctx, gal_str base, gal_str url, gal_arena *, gal_str *out);
// gal_threads on pthreads: n threads (0: one per processor), in the
// context's arena. The threads live for each run only.
void      gal_hostthreads(gal_ctx *, int32_t n);
#endif

#ifdef __cplusplus
}
#endif
#endif  // GALLEY_H
