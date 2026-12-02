# Third-party code in the browser

The browser is released under the Unlicense (see LICENSE in the
repository root). The vendored files below keep their own licenses; each
is permissive and compatible with that.

| what | where | license | notes |
|---|---|---|---|
| stb_image, stb_image_write (Sean Barrett) | `vendor/stb/` | public domain, or MIT (the user's choice) | License text at the end of each header and in `vendor/stb/LICENSE`. |
| nanosvg, nanosvgrast (Mikko Mononen) | `vendor/nanosvg/` | zlib | Keep `vendor/nanosvg/LICENSE.txt` with copies; altered versions must be marked as altered (these are unmodified). |

System libraries it links (not vendored): SDL3 (zlib), FreeType (FTL or
GPLv2; the FTL asks for a credit in the documentation, which README.md
gives), HarfBuzz (MIT), fontconfig (MIT-style), libcurl (curl license,
MIT-style), libwebp (BSD 3-clause).
