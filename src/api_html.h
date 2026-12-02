// ----------------------------------------------------------------------
// The HTML tokenizer, alone
// ----------------------------------------------------------------------

// gal_parse runs the tokenizer and tree construction together. This entry
// runs the tokenizer alone, for tests (html5lib's tokenizer suite) and
// tools: every token goes to a callback, valid only during the call.
// Adjacent character tokens are not merged. Bytes are UTF-8, preprocessed
// as gal_parse does (CR LF and CR become LF, invalid sequences U+FFFD).

// Tokenizer states a run may start in.
enum { GAL_TOK_DATA, GAL_TOK_RCDATA, GAL_TOK_RAWTEXT, GAL_TOK_SCRIPT,
       GAL_TOK_PLAINTEXT, GAL_TOK_CDATA };

// Token types.
enum { GAL_TK_CHARS = 1, GAL_TK_START, GAL_TK_END, GAL_TK_COMMENT,
       GAL_TK_DOCTYPE, GAL_TK_PI, GAL_TK_EOF };

typedef struct {
    int32_t        type;      // GAL_TK_
    gal_str        name;      // tag name, doctype name, PI target
    gal_str        data;      // characters, comment data, PI data
    gal_str const *attrs;     // start and end tags: name, value pairs
    int32_t        nattrs;    // pairs; duplicates already dropped
    int32_t        selfclosing;
    // DOCTYPE: identifiers, with whether each was present (missing is not
    // the same as empty), and the force-quirks flag.
    gal_str        pub, sys;
    int32_t        hasname, haspub, hassys, quirks;
} gal_token;

// Tokenize html from state (GAL_TOK_). last is the name of the last start
// tag (for "appropriate end tag"), or empty. Returns the number of parse
// errors, or -1 on out-of-memory. Scratch memory comes from the arena.
int32_t gal_html_tokens(gal_ctx *, gal_arena *, gal_str html, int32_t state,
                        gal_str last, void (*fn)(void *u, gal_token const *),
                        void *u);

