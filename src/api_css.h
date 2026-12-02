
// ----------------------------------------------------------------------
// CSS syntax
// ----------------------------------------------------------------------

// The CSS Syntax Level 3 layer, public because extensions (custom
// at-rules, functions and properties) receive their input as tokens, and
// for tools and tests.
//
// A sheet is tokenized once into a flat array. Blocks and functions are
// not nested structures: an opening token ({, [, (, or a function) holds
// in match the index of its closing token (or of the final EOF token
// when unclosed), so a component value is the range [i, match+1) and
// walking the tree needs no recursion. Strings point into the source when
// it needs no unescaping, else into the arena.

enum {
    GAL_T_EOF, GAL_T_IDENT, GAL_T_FUNCTION, GAL_T_ATKEYWORD, GAL_T_HASH,
    GAL_T_STRING, GAL_T_BADSTRING, GAL_T_URL, GAL_T_BADURL, GAL_T_DELIM,
    GAL_T_NUMBER, GAL_T_PERCENTAGE, GAL_T_DIMENSION, GAL_T_URANGE,
    GAL_T_WS, GAL_T_CDO, GAL_T_CDC, GAL_T_COLON, GAL_T_SEMICOLON,
    GAL_T_COMMA, GAL_T_LBRACKET, GAL_T_RBRACKET, GAL_T_LPAREN,
    GAL_T_RPAREN, GAL_T_LBRACE, GAL_T_RBRACE,
    // Attribute-selector operators, two-character tokens: ~= |= ^= $= *= ||
    GAL_T_INCLUDES, GAL_T_DASHMATCH, GAL_T_PREFIX, GAL_T_SUFFIX,
    GAL_T_SUBSTRING, GAL_T_COLUMN,
};

// Token flags.
enum {
    GAL_TF_INTEGER = 1<<0,   // number, percentage, dimension: integer type
    GAL_TF_ID      = 1<<1,   // hash: the "id" type (would start an ident)
    GAL_TF_EOF     = 1<<2,   // string or url ended by the end of input
    GAL_TF_UNMATCHED = 1<<3, // a closing bracket with no opening one
};

typedef struct {
    uint8_t  type;    // GAL_T_
    uint8_t  flags;   // GAL_TF_
    uint16_t pad;
    int32_t  match;   // opening tokens: index of the closing token; urange: end
    int32_t  pos;     // byte offset of the token in the source
    int32_t  len;     // its length in the source (the representation)
    gal_str  s;       // ident, function, at-keyword, hash, string, url: the
                      // value; dimension: the unit; delim: the code point
    double   num;     // number, percentage, dimension; urange: start
} gal_ctok;

// A tokenized source.
typedef struct {
    gal_str   src;
    gal_ctok *t;
    int32_t   n;      // tokens, the last being GAL_T_EOF
} gal_ctoks;

// Tokenize CSS text. Null when out of memory. The source is not copied
// unless it needs preprocessing (CR, form feed, NUL, or invalid UTF-8).
// urange: make unicode-range tokens (U+0-7F) as the 2014 syntax did; only
// @font-face's unicode-range wants them, so this is off for sheets.
gal_ctoks *gal_css_tokenize(gal_ctx *, gal_arena *, gal_str css, int32_t urange);

// Generic parse results: rules, declarations and errors, with their parts
// as token ranges [beg, end) of the gal_ctoks they came from.
enum { GAL_CN_QUALIFIED, GAL_CN_AT, GAL_CN_DECL, GAL_CN_ERROR };
typedef struct {
    uint8_t  kind;       // GAL_CN_
    uint8_t  important;  // declarations: !important was given (and removed)
    uint8_t  hasblock;   // at-rules: a {} block follows the prelude
    uint8_t  pad;
    gal_str  name;       // at-rule and declaration name; error: its kind
    int32_t  pre, npre;  // prelude, or declaration value
    int32_t  blk, nblk;  // the block's contents (inside the braces)
} gal_cssnode;

// What to parse a token range as (the spec's entry points).
enum {
    GAL_CP_STYLESHEET,   // top level: <!-- and --> are ignored
    GAL_CP_RULES,        // a list of rules
    GAL_CP_DECLS,        // a list of declarations (and at-rules)
    GAL_CP_BLOCK,        // a block's contents: declarations, at-rules and
                         // nested qualified rules (CSS Nesting)
    GAL_CP_RULE,         // exactly one rule
    GAL_CP_DECL,         // exactly one declaration
};

// Parse tokens [beg, end) of ts as the given entry point; the nodes are
// stored in *out (in the arena), their count returned (-1: out of memory).
int32_t gal_css_parse(gal_ctx *, gal_arena *, gal_ctoks const *ts,
                      int32_t beg, int32_t end, int32_t what,
                      gal_cssnode **out);

// Parse An+B (as in :nth-child) from tokens [beg, end); 1 on success.
int32_t gal_css_anb(gal_ctoks const *ts, int32_t beg, int32_t end,
                    int32_t *a, int32_t *b);
