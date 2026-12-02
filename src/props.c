// ----------------------------------------------------------------------
// Properties: the table, specified values and their parsers
// ----------------------------------------------------------------------

// Keyword sets, as string tables.
#define GAL_KWSTR_(set, name, s) {s, (iz)sizeof(s)-1},
#define GAL_KWSETS(X) \
    X(DISPLAY) X(POSITION) X(FLOAT) X(CLEAR) X(BOXSIZING) X(OVERFLOW) X(VISIBILITY) \
    X(BORDERSTYLE) X(FONTSTYLE) X(TEXTALIGN) X(TEXTALIGNLAST) X(TEXTTRANSFORM) \
    X(WSCOLLAPSE) X(TEXTWRAP) X(WORDBREAK) X(OVERFLOWWRAP) X(HYPHENS) X(DIRECTION) \
    X(UNICODEBIDI) X(WRITINGMODE) X(VALIGN) X(LISTPOS) X(FLEXDIR) X(FLEXWRAP) X(ALIGN) \
    X(GRIDFLOW) X(TABLELAYOUT) X(BORDERCOLLAPSE) X(CAPTIONSIDE) X(EMPTYCELLS) \
    X(OBJECTFIT) X(TRANSFORMBOX) X(BLEND) X(ISOLATION) X(CONTAINERTYPE) X(FILLRULE) X(LINECAP) X(LINEJOIN) X(ANIMDIR) X(ANIMFILL) X(TEXTOVERFLOW) X(BOXORIENT) X(POINTEREVENTS) X(DECOSTYLE) X(BGREPEAT) X(BGBOX) \
    X(BGATTACH) X(CURSOR) X(COLUMNFILL) X(COLUMNSPAN) X(FONTCAPS)
#define X(set) static gal_str const gal_kw_##set##_[] = { GAL_KWS_##set(GAL_KWSTR_) };
GAL_KWSETS(X)
#undef X
enum {
#define X(set) GAL_KS_##set,
    GAL_KWSETS(X)
#undef X
    GAL_KS_COUNT
};
static struct { gal_str const *s; i32 n; } const gal_kwsets_[] = {
#define X(set) {gal_kw_##set##_, (i32)countof(gal_kw_##set##_)},
    GAL_KWSETS(X)
#undef X
};

// Value types of properties: how they parse and compute.
enum {
    GAL_PT_KW,          // a keyword of set arg
    GAL_PT_DISPLAY,
    GAL_PT_LP,          // length-percentage (gal_len), flags arg
    GAL_PT_BWIDTH,      // border width: thin | medium | thick | length
    GAL_PT_COLOR,
    GAL_PT_NUM,         // non-negative number (flex-grow)
    GAL_PT_INT,         // integer (order)
    GAL_PT_CLAMP,       // none | positive integer (line-clamp), 0 for none
    GAL_PT_ZINDEX,
    GAL_PT_OPACITY,
    GAL_PT_ASPECT,
    GAL_PT_FFAMILY, GAL_PT_FSIZE, GAL_PT_FWEIGHT, GAL_PT_FSTYLE, GAL_PT_FSTRETCH,
    GAL_PT_LHEIGHT,
    GAL_PT_VALIGN,
    GAL_PT_SPACING,     // letter-/word-spacing: normal | length
    GAL_PT_TABSIZE,
    GAL_PT_LISTTYPE,
    GAL_PT_IMAGE,       // none | url()
    GAL_PT_CONTENT,
    GAL_PT_COUNTERS,    // arg: default value (0 reset/set, 1 increment)
    GAL_PT_QUOTES,
    GAL_PT_ALIGN,       // arg: which alignment property (GAL_AL_)
    GAL_PT_TRACKS,      // arg: 1 for grid-auto-*
    GAL_PT_AREAS,
    GAL_PT_GRIDFLOW,
    GAL_PT_GRIDLINE,
    GAL_PT_BSPACING,
    GAL_PT_RADIUS,      // a pair of lengths (horizontal, vertical)
    GAL_PT_PXLEN,       // a length, computed to px (outline-offset)
    GAL_PT_CURSOR,
    GAL_PT_IMAGES,      // background-image: a list of images
    GAL_PT_BGPOS,       // background-position: a list of x, y pairs
    GAL_PT_BGSIZE,
    GAL_PT_BGREPEAT,
    GAL_PT_KWLIST,      // a comma list of keywords of set arg
    GAL_PT_SHADOW,      // arg 1: box-shadow (inset, spread), 0: text-shadow
    GAL_PT_DECOLINE,
    GAL_PT_TRANSFORM,   // a list of gal_stfn
    GAL_PT_TORIGIN,     // 3 gal_sval: x, y, z
    GAL_PT_POSITION,    // 2 gal_sval: x, y (a <position>)
    GAL_PT_CLIPRECT,    // auto (kw), or 4 gal_sval (auto sides as GAL_V_KW)
    GAL_PT_TRANSLATE,   // 3 gal_sval, or none
    GAL_PT_ROTATE,      // 4 numbers (axis, deg), or none
    GAL_PT_SCALE,       // 3 numbers, or none
    GAL_PT_STRLIST,     // a comma list of names (none: empty)
    GAL_PT_TIMELIST,    // a comma list of times, s (arg 1: negative allowed)
    GAL_PT_ITERLIST,    // a comma list of numbers or infinite (-1)
    GAL_PT_CLIPPATH,    // a gal_sclip, or none
    GAL_PT_FILTER,      // a list of gal_sfilter, or none
    GAL_PT_NAMELIST,    // a space-separated list of custom identifiers (none: empty)
    GAL_PT_CONTAIN,     // GAL_CONTAIN_ bits (a number)
    GAL_PT_PAINT,       // a gal_spaint
    GAL_PT_DASH,        // none, or a list of gal_sval lengths
    GAL_PT_SVGLEN,      // length-percentage or a number (px), as gal_len; flags arg
    GAL_PT_COLCOUNT,    // auto | positive integer, as i32 (auto: 0)
};

// Flags of GAL_PT_LP.
enum {
    GAL_F_AUTO = 1, GAL_F_NONE = 2, GAL_F_NORMAL = 4, GAL_F_SIZEKW = 8,
    GAL_F_CONTENT = 16, GAL_F_NONNEG = 32, GAL_F_NOPCT = 64,
};
#define GAL_F_SIZE (GAL_F_AUTO | GAL_F_SIZEKW | GAL_F_NONNEG)
#define GAL_F_MAXSIZE (GAL_F_NONE | GAL_F_SIZEKW | GAL_F_NONNEG)

// Alignment properties.
enum { GAL_AL_JCONTENT, GAL_AL_ACONTENT, GAL_AL_AITEMS, GAL_AL_ASELF, GAL_AL_JITEMS, GAL_AL_JSELF };

#define GAL_OFF_(f) ((u16)offsetof(gal_cstyle, f))
#define GAL_SPAN_(a, b) GAL_OFF_(a), (u16)(offsetof(gal_cstyle, b) + sizeof(((gal_cstyle *)0)->b) - offsetof(gal_cstyle, a))

// The longhand properties: id, name, inherited, type, arg, and the span
// of gal_cstyle fields holding the computed value (for initial/inherit).
#define GAL_PROPS(X) \
    X(DISPLAY, "display", 0, DISPLAY, 0, display, display) \
    X(POSITION, "position", 0, KW, GAL_KS_POSITION, position, position) \
    X(FLOAT, "float", 0, KW, GAL_KS_FLOAT, float_, float_) \
    X(CLEAR, "clear", 0, KW, GAL_KS_CLEAR, clear, clear) \
    X(BOX_SIZING, "box-sizing", 0, KW, GAL_KS_BOXSIZING, box_sizing, box_sizing) \
    X(OVERFLOW_X, "overflow-x", 0, KW, GAL_KS_OVERFLOW, overflow_x, overflow_x) \
    X(OVERFLOW_Y, "overflow-y", 0, KW, GAL_KS_OVERFLOW, overflow_y, overflow_y) \
    X(VISIBILITY, "visibility", 1, KW, GAL_KS_VISIBILITY, visibility, visibility) \
    X(COLOR, "color", 1, COLOR, 0, color, color) \
    X(BORDER_TOP_STYLE, "border-top-style", 0, KW, GAL_KS_BORDERSTYLE, border_style[0], border_style[0]) \
    X(BORDER_RIGHT_STYLE, "border-right-style", 0, KW, GAL_KS_BORDERSTYLE, border_style[1], border_style[1]) \
    X(BORDER_BOTTOM_STYLE, "border-bottom-style", 0, KW, GAL_KS_BORDERSTYLE, border_style[2], border_style[2]) \
    X(BORDER_LEFT_STYLE, "border-left-style", 0, KW, GAL_KS_BORDERSTYLE, border_style[3], border_style[3]) \
    X(BORDER_TOP_WIDTH, "border-top-width", 0, BWIDTH, 0, border_width[0], border_width[0]) \
    X(BORDER_RIGHT_WIDTH, "border-right-width", 0, BWIDTH, 0, border_width[1], border_width[1]) \
    X(BORDER_BOTTOM_WIDTH, "border-bottom-width", 0, BWIDTH, 0, border_width[2], border_width[2]) \
    X(BORDER_LEFT_WIDTH, "border-left-width", 0, BWIDTH, 0, border_width[3], border_width[3]) \
    X(BORDER_TOP_COLOR, "border-top-color", 0, COLOR, 0, border_color[0], border_color[0]) \
    X(BORDER_RIGHT_COLOR, "border-right-color", 0, COLOR, 0, border_color[1], border_color[1]) \
    X(BORDER_BOTTOM_COLOR, "border-bottom-color", 0, COLOR, 0, border_color[2], border_color[2]) \
    X(BORDER_LEFT_COLOR, "border-left-color", 0, COLOR, 0, border_color[3], border_color[3]) \
    X(WIDTH, "width", 0, LP, GAL_F_SIZE, width, width) \
    X(HEIGHT, "height", 0, LP, GAL_F_SIZE, height, height) \
    X(MIN_WIDTH, "min-width", 0, LP, GAL_F_SIZE, min_width, min_width) \
    X(MIN_HEIGHT, "min-height", 0, LP, GAL_F_SIZE, min_height, min_height) \
    X(MAX_WIDTH, "max-width", 0, LP, GAL_F_MAXSIZE, max_width, max_width) \
    X(MAX_HEIGHT, "max-height", 0, LP, GAL_F_MAXSIZE, max_height, max_height) \
    X(MARGIN_TOP, "margin-top", 0, LP, GAL_F_AUTO, margin[0], margin[0]) \
    X(MARGIN_RIGHT, "margin-right", 0, LP, GAL_F_AUTO, margin[1], margin[1]) \
    X(MARGIN_BOTTOM, "margin-bottom", 0, LP, GAL_F_AUTO, margin[2], margin[2]) \
    X(MARGIN_LEFT, "margin-left", 0, LP, GAL_F_AUTO, margin[3], margin[3]) \
    X(PADDING_TOP, "padding-top", 0, LP, GAL_F_NONNEG, padding[0], padding[0]) \
    X(PADDING_RIGHT, "padding-right", 0, LP, GAL_F_NONNEG, padding[1], padding[1]) \
    X(PADDING_BOTTOM, "padding-bottom", 0, LP, GAL_F_NONNEG, padding[2], padding[2]) \
    X(PADDING_LEFT, "padding-left", 0, LP, GAL_F_NONNEG, padding[3], padding[3]) \
    X(TOP, "top", 0, LP, GAL_F_AUTO, inset[0], inset[0]) \
    X(RIGHT, "right", 0, LP, GAL_F_AUTO, inset[1], inset[1]) \
    X(BOTTOM, "bottom", 0, LP, GAL_F_AUTO, inset[2], inset[2]) \
    X(LEFT, "left", 0, LP, GAL_F_AUTO, inset[3], inset[3]) \
    X(ASPECT_RATIO, "aspect-ratio", 0, ASPECT, 0, aspect_ratio, aspect_auto) \
    X(Z_INDEX, "z-index", 0, ZINDEX, 0, z_index, z_auto) \
    X(OPACITY, "opacity", 0, OPACITY, 0, opacity, opacity) \
    X(TRANSFORM, "transform", 0, TRANSFORM, 0, transform, ntransform) \
    X(TRANSFORM_ORIGIN, "transform-origin", 0, TORIGIN, 0, transform_origin, transform_origin_z) \
    X(TRANSFORM_BOX, "transform-box", 0, KW, GAL_KS_TRANSFORMBOX, transform_box, transform_box) \
    X(TRANSLATE, "translate", 0, TRANSLATE, 0, translate, translate_z) \
    X(ROTATE, "rotate", 0, ROTATE, 0, rotate, rotate) \
    X(SCALE, "scale", 0, SCALE, 0, scale, scale) \
    X(CLIP_PATH, "clip-path", 0, CLIPPATH, 0, clip_path, clip_path) \
    X(FILTER, "filter", 0, FILTER, 0, filter, nfilter) \
    X(BACKDROP_FILTER, "backdrop-filter", 0, FILTER, 0, backdrop_filter, nbackdrop_filter) \
    X(MIX_BLEND_MODE, "mix-blend-mode", 0, KW, GAL_KS_BLEND, mix_blend_mode, mix_blend_mode) \
    X(ISOLATION, "isolation", 0, KW, GAL_KS_ISOLATION, isolation, isolation) \
    X(CONTAIN, "contain", 0, CONTAIN, 0, contain, contain) \
    X(FILL, "fill", 1, PAINT, 0, fill, fill) \
    X(STROKE, "stroke", 1, PAINT, 0, stroke, stroke) \
    X(FILL_OPACITY, "fill-opacity", 1, OPACITY, 0, fill_opacity, fill_opacity) \
    X(STROKE_OPACITY, "stroke-opacity", 1, OPACITY, 0, stroke_opacity, stroke_opacity) \
    X(STROKE_MITERLIMIT, "stroke-miterlimit", 1, NUM, 0, stroke_miterlimit, stroke_miterlimit) \
    X(STROKE_WIDTH, "stroke-width", 1, SVGLEN, GAL_F_NONNEG, stroke_width, stroke_width) \
    X(STROKE_DASHARRAY, "stroke-dasharray", 1, DASH, 0, stroke_dasharray, nstroke_dasharray) \
    X(STROKE_DASHOFFSET, "stroke-dashoffset", 1, SVGLEN, 0, stroke_dashoffset, stroke_dashoffset) \
    X(FILL_RULE, "fill-rule", 1, KW, GAL_KS_FILLRULE, fill_rule, fill_rule) \
    X(CLIP_RULE, "clip-rule", 1, KW, GAL_KS_FILLRULE, clip_rule, clip_rule) \
    X(STROKE_LINECAP, "stroke-linecap", 1, KW, GAL_KS_LINECAP, stroke_linecap, stroke_linecap) \
    X(STROKE_LINEJOIN, "stroke-linejoin", 1, KW, GAL_KS_LINEJOIN, stroke_linejoin, stroke_linejoin) \
    X(CONTAINER_TYPE, "container-type", 0, KW, GAL_KS_CONTAINERTYPE, container_type, container_type) \
    X(CONTAINER_NAME, "container-name", 0, NAMELIST, 0, container_name, ncontainer_name) \
    X(ANIMATION_NAME, "animation-name", 0, STRLIST, 0, animation_name, nanimation_name) \
    X(ANIMATION_DURATION, "animation-duration", 0, TIMELIST, 0, animation_duration, nanimation_duration) \
    X(ANIMATION_DELAY, "animation-delay", 0, TIMELIST, 1, animation_delay, nanimation_delay) \
    X(ANIMATION_ITERATION_COUNT, "animation-iteration-count", 0, ITERLIST, 0, animation_iteration_count, nanimation_iteration_count) \
    X(ANIMATION_DIRECTION, "animation-direction", 0, KWLIST, GAL_KS_ANIMDIR, animation_direction, nanimation_direction) \
    X(ANIMATION_FILL_MODE, "animation-fill-mode", 0, KWLIST, GAL_KS_ANIMFILL, animation_fill_mode, nanimation_fill_mode) \
    X(BACKGROUND_COLOR, "background-color", 0, COLOR, 0, background_color, background_color) \
    X(BORDER_TOP_LEFT_RADIUS, "border-top-left-radius", 0, RADIUS, 0, border_radius[0], border_radius[0]) \
    X(BORDER_TOP_RIGHT_RADIUS, "border-top-right-radius", 0, RADIUS, 0, border_radius[1], border_radius[1]) \
    X(BORDER_BOTTOM_RIGHT_RADIUS, "border-bottom-right-radius", 0, RADIUS, 0, border_radius[2], border_radius[2]) \
    X(BORDER_BOTTOM_LEFT_RADIUS, "border-bottom-left-radius", 0, RADIUS, 0, border_radius[3], border_radius[3]) \
    X(OBJECT_FIT, "object-fit", 0, KW, GAL_KS_OBJECTFIT, object_fit, object_fit) \
    X(OBJECT_POSITION, "object-position", 0, POSITION, 0, object_position, object_position) \
    X(CLIP, "clip", 0, CLIPRECT, 0, clip_rect, clip_auto) \
    X(POINTER_EVENTS, "pointer-events", 1, KW, GAL_KS_POINTEREVENTS, pointer_events, pointer_events) \
    X(TEXT_OVERFLOW, "text-overflow", 0, KW, GAL_KS_TEXTOVERFLOW, text_overflow, text_overflow) \
    X(BOX_ORIENT, "-webkit-box-orient", 0, KW, GAL_KS_BOXORIENT, box_orient, box_orient) \
    X(LINE_CLAMP, "line-clamp", 0, CLAMP, 0, line_clamp, line_clamp) \
    X(FONT_FAMILY, "font-family", 1, FFAMILY, 0, font_family, nfont_family) \
    X(FONT_SIZE, "font-size", 1, FSIZE, 0, font_size, font_size) \
    X(FONT_WEIGHT, "font-weight", 1, FWEIGHT, 0, font_weight, font_weight) \
    X(FONT_STYLE, "font-style", 1, FSTYLE, 0, font_style, font_style) \
    X(FONT_STRETCH, "font-stretch", 1, FSTRETCH, 0, font_stretch, font_stretch) \
    X(FONT_VARIANT_CAPS, "font-variant-caps", 1, KW, GAL_KS_FONTCAPS, font_variant_caps, font_variant_caps) \
    X(LINE_HEIGHT, "line-height", 1, LHEIGHT, 0, line_height, line_height_isnum) \
    X(TEXT_ALIGN, "text-align", 1, KW, GAL_KS_TEXTALIGN, text_align, text_align) \
    X(TEXT_ALIGN_LAST, "text-align-last", 1, KW, GAL_KS_TEXTALIGNLAST, text_align_last, text_align_last) \
    X(TEXT_TRANSFORM, "text-transform", 1, KW, GAL_KS_TEXTTRANSFORM, text_transform, text_transform) \
    X(WHITE_SPACE_COLLAPSE, "white-space-collapse", 1, KW, GAL_KS_WSCOLLAPSE, ws_collapse, ws_collapse) \
    X(TEXT_WRAP_MODE, "text-wrap-mode", 1, KW, GAL_KS_TEXTWRAP, text_wrap, text_wrap) \
    X(WORD_BREAK, "word-break", 1, KW, GAL_KS_WORDBREAK, word_break, word_break) \
    X(OVERFLOW_WRAP, "overflow-wrap", 1, KW, GAL_KS_OVERFLOWWRAP, overflow_wrap, overflow_wrap) \
    X(HYPHENS, "hyphens", 1, KW, GAL_KS_HYPHENS, hyphens, hyphens) \
    X(DIRECTION, "direction", 1, KW, GAL_KS_DIRECTION, direction, direction) \
    X(UNICODE_BIDI, "unicode-bidi", 0, KW, GAL_KS_UNICODEBIDI, unicode_bidi, unicode_bidi) \
    X(WRITING_MODE, "writing-mode", 1, KW, GAL_KS_WRITINGMODE, writing_mode, writing_mode) \
    X(VERTICAL_ALIGN, "vertical-align", 0, VALIGN, 0, vertical_align, vertical_align_len) \
    X(TEXT_INDENT, "text-indent", 1, LP, 0, text_indent, text_indent) \
    X(LETTER_SPACING, "letter-spacing", 1, SPACING, 0, letter_spacing, letter_spacing) \
    X(WORD_SPACING, "word-spacing", 1, SPACING, 0, word_spacing, word_spacing) \
    X(TAB_SIZE, "tab-size", 1, TABSIZE, 0, tab_size, tab_size_isnum) \
    X(LIST_STYLE_TYPE, "list-style-type", 1, LISTTYPE, 0, list_style_type, list_style_type) \
    X(LIST_STYLE_POSITION, "list-style-position", 1, KW, GAL_KS_LISTPOS, list_style_position, list_style_position) \
    X(LIST_STYLE_IMAGE, "list-style-image", 1, IMAGE, 0, list_style_image, list_style_image) \
    X(CONTENT, "content", 0, CONTENT, 0, content_kind, ncontent) \
    X(COUNTER_RESET, "counter-reset", 0, COUNTERS, 0, counter_reset, ncounter_reset) \
    X(COUNTER_INCREMENT, "counter-increment", 0, COUNTERS, 1, counter_increment, ncounter_increment) \
    X(COUNTER_SET, "counter-set", 0, COUNTERS, 0, counter_set, ncounter_set) \
    X(QUOTES, "quotes", 1, QUOTES, 0, quotes, nquotes) \
    X(FLEX_DIRECTION, "flex-direction", 0, KW, GAL_KS_FLEXDIR, flex_direction, flex_direction) \
    X(FLEX_WRAP, "flex-wrap", 0, KW, GAL_KS_FLEXWRAP, flex_wrap, flex_wrap) \
    X(JUSTIFY_CONTENT, "justify-content", 0, ALIGN, GAL_AL_JCONTENT, justify_content, justify_content) \
    X(ALIGN_CONTENT, "align-content", 0, ALIGN, GAL_AL_ACONTENT, align_content, align_content) \
    X(ALIGN_ITEMS, "align-items", 0, ALIGN, GAL_AL_AITEMS, align_items, align_items) \
    X(ALIGN_SELF, "align-self", 0, ALIGN, GAL_AL_ASELF, align_self, align_self) \
    X(JUSTIFY_ITEMS, "justify-items", 0, ALIGN, GAL_AL_JITEMS, justify_items, justify_items) \
    X(JUSTIFY_SELF, "justify-self", 0, ALIGN, GAL_AL_JSELF, justify_self, justify_self) \
    X(FLEX_GROW, "flex-grow", 0, NUM, 0, flex_grow, flex_grow) \
    X(FLEX_SHRINK, "flex-shrink", 0, NUM, 0, flex_shrink, flex_shrink) \
    X(FLEX_BASIS, "flex-basis", 0, LP, GAL_F_SIZE | GAL_F_CONTENT, flex_basis, flex_basis) \
    X(ORDER, "order", 0, INT, 0, order, order) \
    X(ROW_GAP, "row-gap", 0, LP, GAL_F_NORMAL | GAL_F_NONNEG, row_gap, row_gap) \
    X(COLUMN_GAP, "column-gap", 0, LP, GAL_F_NORMAL | GAL_F_NONNEG, column_gap, column_gap) \
    X(GRID_TEMPLATE_ROWS, "grid-template-rows", 0, TRACKS, 0, grid_template_rows, grid_template_rows) \
    X(GRID_TEMPLATE_COLUMNS, "grid-template-columns", 0, TRACKS, 0, grid_template_columns, grid_template_columns) \
    X(GRID_AUTO_ROWS, "grid-auto-rows", 0, TRACKS, 1, grid_auto_rows, grid_auto_rows) \
    X(GRID_AUTO_COLUMNS, "grid-auto-columns", 0, TRACKS, 1, grid_auto_columns, grid_auto_columns) \
    X(GRID_TEMPLATE_AREAS, "grid-template-areas", 0, AREAS, 0, grid_areas, grid_area_cols) \
    X(GRID_AUTO_FLOW, "grid-auto-flow", 0, GRIDFLOW, 0, grid_auto_flow, grid_auto_flow) \
    X(GRID_ROW_START, "grid-row-start", 0, GRIDLINE, 0, grid_row_start, grid_row_start) \
    X(GRID_ROW_END, "grid-row-end", 0, GRIDLINE, 0, grid_row_end, grid_row_end) \
    X(GRID_COLUMN_START, "grid-column-start", 0, GRIDLINE, 0, grid_column_start, grid_column_start) \
    X(GRID_COLUMN_END, "grid-column-end", 0, GRIDLINE, 0, grid_column_end, grid_column_end) \
    X(TABLE_LAYOUT, "table-layout", 0, KW, GAL_KS_TABLELAYOUT, table_layout, table_layout) \
    X(BORDER_COLLAPSE, "border-collapse", 1, KW, GAL_KS_BORDERCOLLAPSE, border_collapse, border_collapse) \
    X(CAPTION_SIDE, "caption-side", 1, KW, GAL_KS_CAPTIONSIDE, caption_side, caption_side) \
    X(EMPTY_CELLS, "empty-cells", 1, KW, GAL_KS_EMPTYCELLS, empty_cells, empty_cells) \
    X(BORDER_SPACING, "border-spacing", 1, BSPACING, 0, border_spacing, border_spacing) \
    X(CURSOR, "cursor", 1, CURSOR, 0, cursor, cursor) \
    X(BACKGROUND_IMAGE, "background-image", 0, IMAGES, 0, background_image, nbackground_image) \
    X(BACKGROUND_POSITION, "background-position", 0, BGPOS, 0, background_position, nbackground_position) \
    X(BACKGROUND_SIZE, "background-size", 0, BGSIZE, 0, background_size, nbackground_size) \
    X(BACKGROUND_REPEAT, "background-repeat", 0, BGREPEAT, 0, background_repeat, nbackground_repeat) \
    X(BACKGROUND_ORIGIN, "background-origin", 0, KWLIST, GAL_KS_BGBOX, background_origin, nbackground_origin) \
    X(BACKGROUND_CLIP, "background-clip", 0, KWLIST, GAL_KS_BGBOX, background_clip, nbackground_clip) \
    X(BACKGROUND_ATTACHMENT, "background-attachment", 0, KWLIST, GAL_KS_BGATTACH, background_attachment, nbackground_attachment) \
    X(MASK_IMAGE, "mask-image", 0, IMAGES, 0, mask_image, nmask_image) \
    X(MASK_POSITION, "mask-position", 0, BGPOS, 0, mask_position, nmask_position) \
    X(MASK_SIZE, "mask-size", 0, BGSIZE, 0, mask_size, nmask_size) \
    X(MASK_REPEAT, "mask-repeat", 0, BGREPEAT, 0, mask_repeat, nmask_repeat) \
    X(MASK_ORIGIN, "mask-origin", 0, KWLIST, GAL_KS_BGBOX, mask_origin, nmask_origin) \
    X(MASK_CLIP, "mask-clip", 0, KWLIST, GAL_KS_BGBOX, mask_clip, nmask_clip) \
    X(BOX_SHADOW, "box-shadow", 0, SHADOW, 1, box_shadow, nbox_shadow) \
    X(TEXT_SHADOW, "text-shadow", 1, SHADOW, 0, text_shadow, ntext_shadow) \
    X(OUTLINE_STYLE, "outline-style", 0, KW, GAL_KS_BORDERSTYLE, outline_style, outline_style) \
    X(OUTLINE_WIDTH, "outline-width", 0, BWIDTH, 0, outline_width, outline_width) \
    X(OUTLINE_COLOR, "outline-color", 0, COLOR, 0, outline_color, outline_color) \
    X(OUTLINE_OFFSET, "outline-offset", 0, PXLEN, 0, outline_offset, outline_offset) \
    X(TEXT_DECORATION_LINE, "text-decoration-line", 0, DECOLINE, 0, text_decoration_line, text_decoration_line) \
    X(TEXT_DECORATION_STYLE, "text-decoration-style", 0, KW, GAL_KS_DECOSTYLE, text_decoration_style, text_decoration_style) \
    X(TEXT_DECORATION_COLOR, "text-decoration-color", 0, COLOR, 0, text_decoration_color, text_decoration_color) \
    X(TEXT_DECORATION_THICKNESS, "text-decoration-thickness", 0, LP, GAL_F_AUTO, text_decoration_thickness, text_decoration_thickness) \
    X(COLUMN_COUNT, "column-count", 0, COLCOUNT, 0, column_count, column_count) \
    X(COLUMN_WIDTH, "column-width", 0, LP, GAL_F_AUTO | GAL_F_NONNEG | GAL_F_NOPCT, column_width, column_width) \
    X(COLUMN_FILL, "column-fill", 0, KW, GAL_KS_COLUMNFILL, column_fill, column_fill) \
    X(COLUMN_SPAN, "column-span", 0, KW, GAL_KS_COLUMNSPAN, column_span, column_span) \
    X(COLUMN_RULE_STYLE, "column-rule-style", 0, KW, GAL_KS_BORDERSTYLE, column_rule_style, column_rule_style) \
    X(COLUMN_RULE_WIDTH, "column-rule-width", 0, BWIDTH, 0, column_rule_width, column_rule_width) \
    X(COLUMN_RULE_COLOR, "column-rule-color", 0, COLOR, 0, column_rule_color, column_rule_color)

enum {
#define X(id, name, inh, ty, arg, f0, f1) GAL_P_##id,
    GAL_PROPS(X)
#undef X
    GAL_P_COUNT,
    GAL_P_CUSTOM = 0xfffe,   // a custom property (--name)
};

typedef struct {
    gal_str name;
    u8  inherited, type;
    u16 arg;
    u16 off, size;
} gal_propdef;

static gal_propdef const gal_props_[] = {
#define X(id, nm, inh, ty, arg, f0, f1) {{nm, (iz)sizeof(nm)-1}, inh, GAL_PT_##ty, (u16)(arg), GAL_SPAN_(f0, f1)},
    GAL_PROPS(X)
#undef X
};

// Shorthands, and aliases (legacy and logical names, mapped to the
// physical longhand for horizontal-tb, ltr).
#define GAL_SHORTHANDS(X) \
    X(MARGIN, "margin") X(PADDING, "padding") X(INSET, "inset") X(BORDER, "border") \
    X(BORDER_TOP, "border-top") X(BORDER_RIGHT, "border-right") X(BORDER_BOTTOM, "border-bottom") \
    X(BORDER_LEFT, "border-left") X(BORDER_WIDTH, "border-width") X(BORDER_STYLE, "border-style") \
    X(BORDER_COLOR, "border-color") X(BORDER_RADIUS, "border-radius") X(OVERFLOW, "overflow") \
    X(FLEX, "flex") X(FLEX_FLOW, "flex-flow") X(GAP, "gap") X(GRID_GAP, "grid-gap") \
    X(GRID_ROW, "grid-row") X(GRID_COLUMN, "grid-column") X(GRID_AREA, "grid-area") \
    X(GRID_TEMPLATE, "grid-template") X(GRID, "grid") X(PLACE_ITEMS, "place-items") \
    X(PLACE_CONTENT, "place-content") X(PLACE_SELF, "place-self") X(FONT, "font") \
    X(LIST_STYLE, "list-style") X(WHITE_SPACE, "white-space") X(TEXT_WRAP, "text-wrap") \
    X(BACKGROUND, "background") X(MARGIN_BLOCK, "margin-block") X(MARGIN_INLINE, "margin-inline") \
    X(PADDING_BLOCK, "padding-block") X(PADDING_INLINE, "padding-inline") \
    X(INSET_BLOCK, "inset-block") X(INSET_INLINE, "inset-inline") \
    X(BORDER_BLOCK, "border-block") X(BORDER_INLINE, "border-inline") \
    X(GRID_ROW_GAP, "grid-row-gap") X(GRID_COLUMN_GAP, "grid-column-gap") \
    X(OUTLINE, "outline") X(TEXT_DECORATION, "text-decoration") \
    X(MASK, "mask") X(WEBKIT_MASK, "-webkit-mask") X(ANIMATION, "animation") \
    X(WEBKIT_ANIMATION, "-webkit-animation") X(CONTAINER, "container") \
    X(COLUMNS, "columns") X(WEBKIT_COLUMNS, "-webkit-columns") \
    X(COLUMN_RULE, "column-rule") X(WEBKIT_COLUMN_RULE, "-webkit-column-rule") \
    X(FONT_VARIANT, "font-variant")
enum {
#define X(id, s) GAL_SH_##id,
    GAL_SHORTHANDS(X)
#undef X
    GAL_SH_COUNT
};
static gal_str const gal_shnames_[] = {
#define X(id, s) {s, (iz)sizeof(s)-1},
    GAL_SHORTHANDS(X)
#undef X
};

static struct { char const *alias; i32 prop; } const gal_aliases_[] = {
    {"word-wrap", GAL_P_OVERFLOW_WRAP},
    {"margin-block-start", GAL_P_MARGIN_TOP}, {"margin-block-end", GAL_P_MARGIN_BOTTOM},
    {"margin-inline-start", GAL_P_MARGIN_LEFT}, {"margin-inline-end", GAL_P_MARGIN_RIGHT},
    {"padding-block-start", GAL_P_PADDING_TOP}, {"padding-block-end", GAL_P_PADDING_BOTTOM},
    {"padding-inline-start", GAL_P_PADDING_LEFT}, {"padding-inline-end", GAL_P_PADDING_RIGHT},
    {"inset-block-start", GAL_P_TOP}, {"inset-block-end", GAL_P_BOTTOM},
    {"inset-inline-start", GAL_P_LEFT}, {"inset-inline-end", GAL_P_RIGHT},
    {"block-size", GAL_P_HEIGHT}, {"inline-size", GAL_P_WIDTH},
    {"min-block-size", GAL_P_MIN_HEIGHT}, {"min-inline-size", GAL_P_MIN_WIDTH},
    {"max-block-size", GAL_P_MAX_HEIGHT}, {"max-inline-size", GAL_P_MAX_WIDTH},
    {"border-block-start-width", GAL_P_BORDER_TOP_WIDTH}, {"border-block-end-width", GAL_P_BORDER_BOTTOM_WIDTH},
    {"border-inline-start-width", GAL_P_BORDER_LEFT_WIDTH}, {"border-inline-end-width", GAL_P_BORDER_RIGHT_WIDTH},
    {"border-block-start-style", GAL_P_BORDER_TOP_STYLE}, {"border-block-end-style", GAL_P_BORDER_BOTTOM_STYLE},
    {"border-inline-start-style", GAL_P_BORDER_LEFT_STYLE}, {"border-inline-end-style", GAL_P_BORDER_RIGHT_STYLE},
    {"border-block-start-color", GAL_P_BORDER_TOP_COLOR}, {"border-block-end-color", GAL_P_BORDER_BOTTOM_COLOR},
    {"border-inline-start-color", GAL_P_BORDER_LEFT_COLOR}, {"border-inline-end-color", GAL_P_BORDER_RIGHT_COLOR},
    {"-webkit-box-sizing", GAL_P_BOX_SIZING}, {"-webkit-line-clamp", GAL_P_LINE_CLAMP}, {"-webkit-flex-direction", GAL_P_FLEX_DIRECTION},
    {"-webkit-flex-wrap", GAL_P_FLEX_WRAP}, {"-webkit-flex-grow", GAL_P_FLEX_GROW},
    {"-webkit-flex-shrink", GAL_P_FLEX_SHRINK}, {"-webkit-flex-basis", GAL_P_FLEX_BASIS},
    {"-webkit-justify-content", GAL_P_JUSTIFY_CONTENT}, {"-webkit-align-items", GAL_P_ALIGN_ITEMS},
    {"-webkit-align-self", GAL_P_ALIGN_SELF}, {"-webkit-align-content", GAL_P_ALIGN_CONTENT},
    {"-webkit-order", GAL_P_ORDER}, {"grid-row-gap", GAL_P_ROW_GAP}, {"grid-column-gap", GAL_P_COLUMN_GAP},
    {"-webkit-text-decoration-line", GAL_P_TEXT_DECORATION_LINE}, {"-webkit-box-shadow", GAL_P_BOX_SHADOW},
    {"-webkit-background-size", GAL_P_BACKGROUND_SIZE}, {"-webkit-background-clip", GAL_P_BACKGROUND_CLIP},
    {"-webkit-animation-name", GAL_P_ANIMATION_NAME}, {"-webkit-animation-duration", GAL_P_ANIMATION_DURATION},
    {"-webkit-animation-delay", GAL_P_ANIMATION_DELAY}, {"-webkit-animation-iteration-count", GAL_P_ANIMATION_ITERATION_COUNT},
    {"-webkit-animation-direction", GAL_P_ANIMATION_DIRECTION}, {"-webkit-animation-fill-mode", GAL_P_ANIMATION_FILL_MODE},
    {"-webkit-clip-path", GAL_P_CLIP_PATH}, {"-webkit-filter", GAL_P_FILTER},
    {"-webkit-backdrop-filter", GAL_P_BACKDROP_FILTER}, {"-webkit-mask-image", GAL_P_MASK_IMAGE}, {"-webkit-mask-position", GAL_P_MASK_POSITION},
    {"-webkit-mask-size", GAL_P_MASK_SIZE}, {"-webkit-mask-repeat", GAL_P_MASK_REPEAT},
    {"-webkit-mask-origin", GAL_P_MASK_ORIGIN}, {"-webkit-mask-clip", GAL_P_MASK_CLIP},
    {"-webkit-column-count", GAL_P_COLUMN_COUNT}, {"-webkit-column-width", GAL_P_COLUMN_WIDTH},
    {"-webkit-column-gap", GAL_P_COLUMN_GAP}, {"-webkit-column-fill", GAL_P_COLUMN_FILL},
    {"-webkit-column-span", GAL_P_COLUMN_SPAN}, {"-webkit-column-rule-style", GAL_P_COLUMN_RULE_STYLE},
    {"-webkit-column-rule-width", GAL_P_COLUMN_RULE_WIDTH}, {"-webkit-column-rule-color", GAL_P_COLUMN_RULE_COLOR},
};

// List-valued properties are a pointer and an int32_t count, adjacent in
// gal_cstyle: their addresses from the property's offset and size.
#define GAL_LISTP_(s, pd, T) ((T const **)(void *)((char *)(s) + (pd)->off))
#define GAL_LISTN_(s, pd) ((i32 *)(void *)((char *)(s) + (pd)->off + (pd)->size - 4))

// The longhand with the name, or -1. Linear in the table, ASCII
// case-insensitive; names are short and the table is small, and sheets
// are parsed once.
static i32 gal_propfind_(gal_str name)
{
    for (i32 i = 0; i < GAL_P_COUNT; i++) if (gal_strieq_(gal_props_[i].name, name)) return i;
    for (i32 i = 0; i < countof(gal_aliases_); i++) {
        iz n = 0;
        while (gal_aliases_[i].alias[n]) n++;
        gal_str a = {gal_aliases_[i].alias, n};
        if (gal_strieq_(a, name)) return gal_aliases_[i].prop;
    }
    return -1;
}
static i32 gal_shfind_(gal_str name)
{
    for (i32 i = 0; i < GAL_SH_COUNT; i++) if (gal_strieq_(gal_shnames_[i], name)) return i;
    return -1;
}

// ---- specified values ----

enum { GAL_V_KW, GAL_V_LEN, GAL_V_CALC, GAL_V_NUM, GAL_V_COLOR, GAL_V_DATA };
typedef struct {
    u8  kind;    // GAL_V_
    u8  unit;    // GAL_V_LEN: GAL_U_
    u16 kw;      // GAL_V_KW: the keyword (enum of the set, or GAL_L_ kind)
    f32 num;     // GAL_V_LEN, GAL_V_NUM
    void const *p;   // GAL_V_CALC: gal_calc; GAL_V_COLOR: gal_scolor; GAL_V_DATA: by type
} gal_sval;

// CSS-wide keywords.
enum { GAL_W_NONE, GAL_W_INITIAL, GAL_W_INHERIT, GAL_W_UNSET, GAL_W_REVERT, GAL_W_REVERT_LAYER };

// Unparsed tokens (values with var(), and custom properties).
typedef struct { gal_ctoks const *ts; i32 beg, end; gal_str name; } gal_raw;

// A declaration, as specified: one longhand (shorthands are expanded at
// parse time), or a value pending var() substitution.
typedef struct {
    u16 prop;      // GAL_P_, or GAL_P_CUSTOM
    u8  imp;
    u8  wide;      // GAL_W_
    u8  pending;   // v.p is a gal_raw; sh is the shorthand it came from (+1), or 0
    u8  pad;
    u16 sh;
    gal_sval v;
} gal_decl;

// ---- parsing helpers ----

static b32 gal_vkwset_(gal_vp *p, i32 set, i32 *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || k->type != GAL_T_IDENT) return 0;
    gal_str const *s = gal_kwsets_[set].s;
    for (i32 i = 0; i < gal_kwsets_[set].n; i++) {
        if (gal_strieq_(s[i], k->s)) { *out = i; p->i++; return 1; }
    }
    return 0;
}

static b32 gal_isfn_(gal_ctok const *k, gal_str name) { return k && k->type == GAL_T_FUNCTION && gal_strieq_(k->s, name); }

// A length or percentage (or a keyword the flags allow).
static b32 gal_plp_(gal_vp *p, u32 flags, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (!k) return 0;
    if (k->type == GAL_T_IDENT) {
        i32 kw = -1;
        if ((flags & GAL_F_AUTO) && gal_strieq_(k->s, S("auto"))) kw = GAL_L_AUTO;
        else if ((flags & GAL_F_NONE) && gal_strieq_(k->s, S("none"))) kw = GAL_L_NONE;
        else if ((flags & GAL_F_NORMAL) && gal_strieq_(k->s, S("normal"))) kw = GAL_L_NORMAL;
        else if ((flags & GAL_F_CONTENT) && gal_strieq_(k->s, S("content"))) kw = GAL_L_CONTENT;
        else if (flags & GAL_F_SIZEKW) {
            if (gal_strieq_(k->s, S("min-content")) || gal_strieq_(k->s, S("-webkit-min-content"))) kw = GAL_L_MIN_CONTENT;
            else if (gal_strieq_(k->s, S("max-content")) || gal_strieq_(k->s, S("-webkit-max-content"))) kw = GAL_L_MAX_CONTENT;
            else if (gal_strieq_(k->s, S("fit-content")) || gal_strieq_(k->s, S("-webkit-fit-content"))) kw = GAL_L_FIT_CONTENT;
            else if (gal_strieq_(k->s, S("stretch")) || gal_strieq_(k->s, S("-webkit-fill-available"))) kw = GAL_L_STRETCH;
        }
        if (kw < 0) return 0;
        out->kind = GAL_V_KW;
        out->kw = (u16)kw;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_NUMBER) {
        if (k->num != 0) return 0;   // unitless zero only
        out->kind = GAL_V_LEN;
        out->unit = GAL_U_PX;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_PERCENTAGE) {
        if (flags & GAL_F_NOPCT) return 0;
        if ((flags & GAL_F_NONNEG) && k->num < 0) return 0;
        out->kind = GAL_V_LEN;
        out->unit = GAL_U_PCT;
        out->num = (f32)k->num;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_DIMENSION) {
        i32 u = gal_unitfind2_(p->cx, k->s);
        if (u < 0 || (u < GAL_U_COUNT && gal_units_[u].type != GAL_TY_LENGTH)) return 0;
        if ((flags & GAL_F_NONNEG) && k->num < 0) return 0;
        out->kind = GAL_V_LEN;
        out->unit = (u8)u;
        out->num = (f32)k->num;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_FUNCTION) {
        if ((flags & GAL_F_SIZEKW) && gal_strieq_(k->s, S("fit-content"))) {
            i32 close = k->match, end = p->end;
            p->i++;
            p->end = close;
            gal_sval *arg = NEW(p->t, 1, gal_sval);
            b32 ok = gal_plp_(p, GAL_F_NONNEG, arg) && gal_vdone_(p);
            p->end = end;
            if (!ok) return 0;
            p->i = close + 1;
            out->kind = GAL_V_KW;
            out->kw = GAL_L_FIT_CONTENT;
            out->p = arg;
            return 1;
        }
        if (!gal_isfuncname_math_(k->s)) return 0;
        gal_calc *c = gal_calcparse_(p, GAL_TY_LENGTH, (flags & GAL_F_NOPCT) ? -1 : GAL_TY_LENGTH);
        if (!c) return 0;
        out->kind = GAL_V_CALC;
        out->p = c;
        if (flags & GAL_F_NONNEG) out->unit = 1;   // clamp at computed time
        return 1;
    }
    return 0;
}

// A number (or calc() of one).
static b32 gal_pnum_(gal_vp *p, b32 nonneg, b32 integer, f64 *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k) return 0;
    if (k->type == GAL_T_NUMBER) {
        if (integer && !(k->flags & GAL_TF_INTEGER)) return 0;
        if (nonneg && k->num < 0) return 0;
        *out = k->num;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        gal_calc *c = gal_calcparse_(p, GAL_TY_N, -1);
        if (!c) return 0;
        f64 v = gal_calceval_(c, 0, 0);
        if (integer) v = gal_floor_(v + 0.5);
        if (nonneg && v < 0) v = 0;
        *out = v;
        return 1;
    }
    return 0;
}

static b32 gal_pcolor_(gal_vp *p, gal_sval *out)
{
    gal_scolor *c = NEW(p->t, 1, gal_scolor);
    if (!gal_vcolor_(p, c, 0)) return 0;
    out->kind = GAL_V_COLOR;
    out->p = c;
    return 1;
}

static b32 gal_pbwidth_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "thin")) { out->kind = GAL_V_LEN; out->unit = GAL_U_PX; out->num = 1; p->i++; return 1; }
    if (gal_vident_(k, "medium")) { out->kind = GAL_V_LEN; out->unit = GAL_U_PX; out->num = 3; p->i++; return 1; }
    if (gal_vident_(k, "thick")) { out->kind = GAL_V_LEN; out->unit = GAL_U_PX; out->num = 5; p->i++; return 1; }
    return gal_plp_(p, GAL_F_NONNEG | GAL_F_NOPCT, out);
}

// Copy the text of tokens [a, b) of the source (for strings kept as text).
static gal_str gal_tokstext_(gal_ctoks const *ts, i32 a, i32 b)
{
    gal_str r = {"", 0};
    if (a >= b) return r;
    r.data = ts->src.data + ts->t[a].pos;
    r.len = ts->t[b - 1].pos + ts->t[b - 1].len - ts->t[a].pos;
    return r;
}

// font-family: a comma list of strings or space-joined identifiers.
static b32 gal_pfamily_(gal_vp *p, gal_sval *out)
{
    gal_str *fam = 0;
    i32 n = 0, cap = 0;
    for (;;) {
        gal_ctok const *k = gal_vpeek_(p);
        if (!k) return 0;
        if (k->type == GAL_T_STRING) {
            *PUSH(p->t, fam, n, cap) = k->s;
            p->i++;
        } else if (k->type == GAL_T_IDENT) {
            gal_buf b = {0, 0, 0};
            i32 words = 0;
            while ((k = gal_vpeek_(p)) && k->type == GAL_T_IDENT) {
                if (words) gal_bputc_(p->t, &b, ' ');
                gal_bputs_(p->t, &b, k->s);
                words++;
                p->i++;
            }
            gal_str s = {b.data, b.len};
            if (words == 1 && (gal_strieq_(s, S("inherit")) || gal_strieq_(s, S("initial")) ||
                               gal_strieq_(s, S("unset")) || gal_strieq_(s, S("default")))) return 0;
            *PUSH(p->t, fam, n, cap) = s;
        } else return 0;
        gal_ctok const *c = gal_vpeek_(p);
        if (!c) break;
        if (c->type != GAL_T_COMMA) return 0;
        p->i++;
    }
    gal_str *list = NEW(p->t, n + 1, gal_str);
    for (i32 i = 0; i < n; i++) list[i] = fam[i];
    out->kind = GAL_V_DATA;
    out->num = (f32)n;
    out->p = list;
    return 1;
}

// font-size keywords: their factor of medium (0: larger/smaller).
static b32 gal_pfsize_(gal_vp *p, gal_sval *out)
{
    static struct { char const *k; f32 f; } const kws[] = {
        {"xx-small", 0.6f}, {"x-small", 0.75f}, {"small", 8.0f / 9}, {"medium", 1},
        {"large", 1.2f}, {"x-large", 1.5f}, {"xx-large", 2}, {"xxx-large", 3},
        {"larger", -1.2f}, {"smaller", -1 / 1.2f},
    };
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (k && k->type == GAL_T_IDENT) {
        for (i32 i = 0; i < countof(kws); i++) {
            if (gal_vident_(k, kws[i].k)) {
                out->kind = GAL_V_NUM;   // a factor: of medium (>0) or the parent (<0)
                out->num = kws[i].f;
                p->i++;
                return 1;
            }
        }
        return 0;
    }
    return gal_plp_(p, GAL_F_NONNEG, out);
}

static b32 gal_pfweight_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_NUM;
    if (gal_vident_(k, "normal")) { out->num = 400; p->i++; return 1; }
    if (gal_vident_(k, "bold")) { out->num = 700; p->i++; return 1; }
    if (gal_vident_(k, "bolder")) { out->num = -1; p->i++; return 1; }
    if (gal_vident_(k, "lighter")) { out->num = -2; p->i++; return 1; }
    f64 v;
    if (!gal_pnum_(p, 0, 0, &v) || v < 1 || v > 1000) return 0;
    out->num = (f32)v;
    return 1;
}

static b32 gal_pfstretch_(gal_vp *p, gal_sval *out)
{
    static struct { char const *k; f32 v; } const kws[] = {
        {"normal", 100}, {"ultra-condensed", 50}, {"extra-condensed", 62.5f}, {"condensed", 75},
        {"semi-condensed", 87.5f}, {"semi-expanded", 112.5f}, {"expanded", 125},
        {"extra-expanded", 150}, {"ultra-expanded", 200},
    };
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_NUM;
    for (i32 i = 0; i < countof(kws); i++) {
        if (gal_vident_(k, kws[i].k)) { out->num = kws[i].v; p->i++; return 1; }
    }
    if (k && k->type == GAL_T_PERCENTAGE && k->num >= 0) { out->num = (f32)k->num; p->i++; return 1; }
    return 0;
}

static b32 gal_pfstyle_(gal_vp *p, gal_sval *out)
{
    i32 kw;
    gal_zero_(out, (iz)sizeof(*out));
    if (!gal_vkwset_(p, GAL_KS_FONTSTYLE, &kw)) return 0;
    out->kind = GAL_V_KW;
    out->kw = (u16)kw;
    if (kw == GAL_FONTSTYLE_OBLIQUE) {
        gal_ctok const *k = gal_vpeek_(p);
        if (k && k->type == GAL_T_DIMENSION) {
            i32 u = gal_unitfind_(k->s);
            if (u >= 0 && gal_units_[u].type == GAL_TY_ANGLE) p->i++;   // the angle is not kept
        }
    }
    return 1;
}

static b32 gal_plheight_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "normal")) { out->kind = GAL_V_KW; out->kw = GAL_L_NORMAL; p->i++; return 1; }
    if (k && k->type == GAL_T_NUMBER) {
        if (k->num < 0) return 0;
        out->kind = GAL_V_NUM;
        out->num = (f32)k->num;
        p->i++;
        return 1;
    }
    if (k && k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        i32 save = p->i;
        gal_calc *c = gal_calcparse_(p, GAL_TY_N, -1);
        if (c) {
            f64 v = gal_calceval_(c, 0, 0);
            out->kind = GAL_V_NUM;
            out->num = (f32)(v < 0 ? 0 : v);
            return 1;
        }
        p->i = save;
    }
    return gal_plp_(p, GAL_F_NONNEG, out);
}

static b32 gal_pvalign_(gal_vp *p, gal_sval *out)
{
    i32 kw;
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vkwset_(p, GAL_KS_VALIGN, &kw)) {
        if (kw == GAL_VALIGN_LENGTH) return 0;
        out->kind = GAL_V_KW;
        out->kw = (u16)kw;
        return 1;
    }
    return gal_plp_(p, 0, out);
}

static b32 gal_pspacing_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "normal")) { out->kind = GAL_V_KW; out->kw = GAL_L_NORMAL; p->i++; return 1; }
    return gal_plp_(p, 0, out);
}

static b32 gal_ptabsize_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (k && k->type == GAL_T_NUMBER) {
        if (k->num < 0) return 0;
        out->kind = GAL_V_NUM;
        out->num = (f32)k->num;
        p->i++;
        return 1;
    }
    return gal_plp_(p, GAL_F_NONNEG | GAL_F_NOPCT, out);
}

// list-style-type: none, a counter style name, or a string.
static b32 gal_plisttype_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (!k) return 0;
    if (k->type == GAL_T_IDENT) {
        gal_str *s = NEW(p->t, 1, gal_str);
        *s = k->s;
        out->kind = GAL_V_DATA;
        out->p = s;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_STRING) {
        gal_str *s = NEW(p->t, 1, gal_str);
        *s = k->s;
        out->kind = GAL_V_DATA;
        out->num = 1;   // a string
        out->p = s;
        p->i++;
        return 1;
    }
    return 0;
}

static b32 gal_pimage_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    if (k && k->type == GAL_T_URL) {
        gal_str *s = NEW(p->t, 1, gal_str);
        *s = gal_urlres_(p->t, k->s);
        out->kind = GAL_V_DATA;
        out->p = s;
        p->i++;
        return 1;
    }
    if (k && gal_isfn_(k, S("url"))) {
        i32 close = k->match, end = p->end;
        p->i++;
        p->end = close;
        gal_ctok const *a = gal_vpeek_(p);
        b32 ok = a && a->type == GAL_T_STRING;
        gal_str *s = NEW(p->t, 1, gal_str);
        if (ok) { *s = gal_urlres_(p->t, a->s); p->i++; ok = gal_vdone_(p); }
        p->end = end;
        if (!ok) return 0;
        p->i = close + 1;
        out->kind = GAL_V_DATA;
        out->p = s;
        return 1;
    }
    return 0;
}

// The argument tokens of a function at k (between its parens), as a
// sub-parser over them.
static gal_vp gal_vsub_(gal_vp *p, gal_ctok const *k)
{
    gal_vp q = *p;
    q.i = (i32)(k - p->ts->t) + 1;
    q.end = k->match < p->end ? k->match : p->end;
    return q;
}

// content: normal | none | [items]+ [/ alt]
static b32 gal_pcontent_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "normal")) { out->kind = GAL_V_KW; out->kw = GAL_CONTENT_NORMAL; p->i++; return 1; }
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; out->kw = GAL_CONTENT_NONE; p->i++; return 1; }
    gal_content *items = 0;
    i32 n = 0, cap = 0;
    while ((k = gal_vpeek_(p))) {
        if (gal_vdelim_(k, '/')) {   // alternative text: parsed and dropped
            p->i++;
            while ((k = gal_vpeek_(p)) && (k->type == GAL_T_STRING || k->type == GAL_T_FUNCTION)) p->i = gal_cnext_(p->ts, p->i, p->end);
            break;
        }
        gal_content c;
        gal_zero_(&c, (iz)sizeof(c));
        if (k->type == GAL_T_STRING) { c.kind = GAL_CONTENT_STRING; c.s = k->s; p->i++; }
        else if (k->type == GAL_T_URL) { c.kind = GAL_CONTENT_URL; c.s = gal_urlres_(p->t, k->s); p->i++; }
        else if (gal_vident_(k, "open-quote")) { c.kind = GAL_CONTENT_OPEN_QUOTE; p->i++; }
        else if (gal_vident_(k, "close-quote")) { c.kind = GAL_CONTENT_CLOSE_QUOTE; p->i++; }
        else if (gal_vident_(k, "no-open-quote")) { c.kind = GAL_CONTENT_NO_OPEN_QUOTE; p->i++; }
        else if (gal_vident_(k, "no-close-quote")) { c.kind = GAL_CONTENT_NO_CLOSE_QUOTE; p->i++; }
        else if (k->type == GAL_T_FUNCTION) {
            gal_vp q = gal_vsub_(p, k);
            gal_ctok const *a = gal_vpeek_(&q);
            if (gal_isfn_(k, S("attr"))) {
                if (!a || a->type != GAL_T_IDENT) return 0;
                c.kind = GAL_CONTENT_ATTR;
                c.s = a->s;
                q.i++;
                if (!gal_vdone_(&q)) return 0;
            } else if (gal_isfn_(k, S("counter")) || gal_isfn_(k, S("counters"))) {
                b32 many = k->s.len == 8;
                if (!a || a->type != GAL_T_IDENT) return 0;
                c.kind = many ? GAL_CONTENT_COUNTERS : GAL_CONTENT_COUNTER;
                c.s = a->s;
                q.i++;
                if (many) {
                    gal_ctok const *cm = gal_vpeek_(&q);
                    if (!cm || cm->type != GAL_T_COMMA) return 0;
                    q.i++;
                    gal_ctok const *sep = gal_vpeek_(&q);
                    if (!sep || sep->type != GAL_T_STRING) return 0;
                    c.sep = sep->s;
                    q.i++;
                }
                c.style = S("decimal");
                gal_ctok const *cm = gal_vpeek_(&q);
                if (cm) {
                    if (cm->type != GAL_T_COMMA) return 0;
                    q.i++;
                    gal_ctok const *st = gal_vpeek_(&q);
                    if (!st || st->type != GAL_T_IDENT) return 0;
                    c.style = st->s;
                    q.i++;
                }
                if (!gal_vdone_(&q)) return 0;
            } else if (gal_isfn_(k, S("url"))) {
                if (!a || a->type != GAL_T_STRING) return 0;
                c.kind = GAL_CONTENT_URL;
                c.s = gal_urlres_(p->t, a->s);
            } else return 0;
            p->i = k->match + 1;
        } else return 0;
        *PUSH(p->t, items, n, cap) = c;
    }
    if (!n) return 0;
    out->kind = GAL_V_DATA;
    out->num = (f32)n;
    out->p = items;
    return 1;
}

// counter-reset / counter-increment / counter-set.
static b32 gal_pcounters_(gal_vp *p, i32 dflt, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    gal_counter *v = 0;
    i32 n = 0, cap = 0;
    while ((k = gal_vpeek_(p))) {
        gal_counter c;
        gal_zero_(&c, (iz)sizeof(c));
        if (k->type == GAL_T_IDENT) {
            if (gal_vident_(k, "none") || gal_vident_(k, "initial") || gal_vident_(k, "inherit") || gal_vident_(k, "unset")) return 0;
            c.name = k->s;
            p->i++;
        } else if (gal_isfn_(k, S("reversed")) && dflt == 0) {
            gal_vp q = gal_vsub_(p, k);
            gal_ctok const *a = gal_vpeek_(&q);
            if (!a || a->type != GAL_T_IDENT) return 0;
            c.name = a->s;
            c.reversed = 1;
            q.i++;
            if (!gal_vdone_(&q)) return 0;
            p->i = k->match + 1;
        } else return 0;
        c.value = dflt;
        f64 v2;
        gal_ctok const *nk = gal_vpeek_(p);
        if (nk && (nk->type == GAL_T_NUMBER || nk->type == GAL_T_FUNCTION) && gal_pnum_(p, 0, 1, &v2)) {
            c.value = gal_clampi_(v2);
        }
        *PUSH(p->t, v, n, cap) = c;
    }
    if (!n) return 0;
    out->kind = GAL_V_DATA;
    out->num = (f32)n;
    out->p = v;
    return 1;
}

static b32 gal_pquotes_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; out->kw = 0; p->i++; return 1; }
    if (gal_vident_(k, "auto")) { out->kind = GAL_V_KW; out->kw = 1; p->i++; return 1; }
    gal_str *q = 0;
    i32 n = 0, cap = 0;
    while ((k = gal_vpeek_(p))) {
        if (k->type != GAL_T_STRING) return 0;
        *PUSH(p->t, q, n, cap) = k->s;
        p->i++;
    }
    if (!n || (n & 1)) return 0;
    out->kind = GAL_V_DATA;
    out->num = (f32)n;
    out->p = q;
    return 1;
}

// Alignment: [safe|unsafe]? keyword, baselines, legacy.
static b32 gal_palign_(gal_vp *p, i32 which, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_KW;
    if (!k || k->type != GAL_T_IDENT) return 0;
    i32 flags = 0;
    if (gal_vident_(k, "safe")) { flags = GAL_ALIGN_SAFE; p->i++; }
    else if (gal_vident_(k, "unsafe")) { flags = GAL_ALIGN_UNSAFE; p->i++; }
    k = gal_vpeek_(p);
    if (!flags) {
        if (gal_vident_(k, "first") || gal_vident_(k, "last")) {
            b32 last = gal_vident_(k, "last");
            p->i++;
            if (!gal_vident_(gal_vpeek_(p), "baseline")) return 0;
            p->i++;
            if (which == GAL_AL_JCONTENT) return 0;
            out->kw = last ? GAL_ALIGN_LAST_BASELINE : GAL_ALIGN_BASELINE;
            return 1;
        }
        if (gal_vident_(k, "legacy")) {
            if (which != GAL_AL_JITEMS) return 0;
            p->i++;
            i32 v = GAL_ALIGN_LEGACY;
            gal_ctok const *d = gal_vpeek_(p);
            if (gal_vident_(d, "left")) { v = GAL_ALIGN_LEFT | GAL_ALIGN_LEGACYF; p->i++; }
            else if (gal_vident_(d, "right")) { v = GAL_ALIGN_RIGHT | GAL_ALIGN_LEGACYF; p->i++; }
            else if (gal_vident_(d, "center")) { v = GAL_ALIGN_CENTER | GAL_ALIGN_LEGACYF; p->i++; }
            out->kw = (u16)v;
            return 1;
        }
    }
    i32 kw;
    if (!gal_vkwset_(p, GAL_KS_ALIGN, &kw)) return 0;
    if (kw == GAL_ALIGN_LAST_BASELINE || kw == GAL_ALIGN_LEGACY) return 0;
    b32 content = which == GAL_AL_JCONTENT || which == GAL_AL_ACONTENT;
    b32 justify = which == GAL_AL_JCONTENT || which == GAL_AL_JITEMS || which == GAL_AL_JSELF;
    switch (kw) {
    case GAL_ALIGN_AUTO: if (which != GAL_AL_ASELF && which != GAL_AL_JSELF) return 0; break;
    case GAL_ALIGN_SPACE_BETWEEN: case GAL_ALIGN_SPACE_AROUND: case GAL_ALIGN_SPACE_EVENLY:
        if (!content) return 0;
        break;
    case GAL_ALIGN_SELF_START: case GAL_ALIGN_SELF_END: case GAL_ALIGN_ANCHOR_CENTER:
        if (content) return 0;
        break;
    case GAL_ALIGN_LEFT: case GAL_ALIGN_RIGHT:
        if (!justify) return 0;
        break;
    case GAL_ALIGN_BASELINE:
        if (which == GAL_AL_JCONTENT) return 0;
        break;
    }
    if (flags && !(kw == GAL_ALIGN_START || kw == GAL_ALIGN_END || kw == GAL_ALIGN_CENTER ||
                   kw == GAL_ALIGN_FLEX_START || kw == GAL_ALIGN_FLEX_END || kw == GAL_ALIGN_SELF_START ||
                   kw == GAL_ALIGN_SELF_END || kw == GAL_ALIGN_LEFT || kw == GAL_ALIGN_RIGHT)) return 0;
    if (which == GAL_AL_JITEMS && (kw == GAL_ALIGN_LEFT || kw == GAL_ALIGN_RIGHT || kw == GAL_ALIGN_CENTER)) {
        if (gal_vident_(gal_vpeek_(p), "legacy")) { p->i++; kw |= GAL_ALIGN_LEGACYF; }
    }
    out->kw = (u16)(kw | flags);
    return 1;
}

// ---- grid ----

// A parsed track list (specified): sizes as specified values, line
// names as source strings. Computed into gal_tracks.
typedef struct { gal_sval min, max; u8 fit; } gal_strack;
typedef struct {
    gal_strack *t; i32 n;
    gal_str *names; i32 *nameline; i32 nnames;   // name k belongs to line nameline[k]
    i32 rep, nrep, autorep;
    i32 subgrid, none;
    // repeat(n, ...) with an integer count is expanded at parse time
} gal_stracks;

static b32 gal_ptracksize_(gal_vp *p, b32 fixedonly, gal_strack *t)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(t, (iz)sizeof(*t));
    if (!k) return 0;
    if (k->type == GAL_T_DIMENSION && gal_strieq_(k->s, S("fr"))) {
        if (k->num < 0 || fixedonly) return 0;
        t->max.kind = GAL_V_KW;
        t->max.kw = GAL_L_FR;
        t->max.num = (f32)k->num;
        t->min.kind = GAL_V_KW;
        t->min.kw = GAL_L_AUTO;
        p->i++;
        return 1;
    }
    if (gal_isfn_(k, S("minmax"))) {
        gal_vp q = gal_vsub_(p, k);
        gal_strack a, b;
        if (!gal_ptracksize_(&q, 0, &a)) return 0;
        gal_ctok const *c = gal_vpeek_(&q);
        if (!c || c->type != GAL_T_COMMA) return 0;
        q.i++;
        if (!gal_ptracksize_(&q, 0, &b) || !gal_vdone_(&q)) return 0;
        if (a.max.kind == GAL_V_KW && a.max.kw == GAL_L_FR) return 0;   // min cannot be flexible
        t->min = a.max;   // a plain size parses into both min and max
        t->max = b.max;
        p->i = k->match + 1;
        return 1;
    }
    if (gal_isfn_(k, S("fit-content"))) {
        gal_vp q = gal_vsub_(p, k);
        gal_sval v;
        if (!gal_plp_(&q, GAL_F_NONNEG, &v) || !gal_vdone_(&q)) return 0;
        t->min.kind = GAL_V_KW;
        t->min.kw = GAL_L_AUTO;
        t->max = v;
        t->fit = 1;
        p->i = k->match + 1;
        return 1;
    }
    gal_sval v;
    if (!gal_plp_(p, GAL_F_NONNEG | GAL_F_AUTO | GAL_F_SIZEKW, &v)) return 0;
    if (v.kind == GAL_V_KW && (v.kw == GAL_L_FIT_CONTENT || v.kw == GAL_L_STRETCH)) return 0;
    t->min = v;
    t->max = v;
    return 1;
}

// Line names [a b] before line `line`.
static b32 gal_plinenames_(gal_vp *p, gal_stracks *T, i32 line, gal_str **names, i32 **lines, i32 *cap)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || k->type != GAL_T_LBRACKET) return 1;
    gal_vp q = gal_vsub_(p, k);
    gal_ctok const *n;
    while ((n = gal_vpeek_(&q))) {
        if (n->type != GAL_T_IDENT || gal_vident_(n, "span") || gal_vident_(n, "auto")) return 0;
        i32 cap2 = *cap;
        *PUSH(p->t, *names, T->nnames, *cap) = n->s;
        i32 nn = T->nnames;
        T->nnames = nn - 1;
        *PUSH(p->t, *lines, T->nnames, cap2) = line;
        T->nnames = nn;
        q.i++;
    }
    p->i = k->match + 1;
    return 1;
}

static b32 gal_ptracks_(gal_vp *p, b32 autotracks, gal_sval *out)
{
    gal_stracks *T = NEW(p->t, 1, gal_stracks);
    gal_zero_(out, (iz)sizeof(*out));
    gal_ctok const *k = gal_vpeek_(p);
    T->rep = -1;
    if (!autotracks && gal_vident_(k, "none")) { T->none = 1; p->i++; goto done; }
    if (!autotracks && gal_vident_(k, "subgrid")) {
        T->subgrid = 1;   // line names after subgrid are dropped
        p->i++;
        while (gal_vpeek_(p)) p->i = gal_cnext_(p->ts, p->i, p->end);
        goto done;
    }
    i32 cap = 0, ncap = 0;
    gal_str *names = 0;
    i32 *lines = 0;
    for (;;) {
        if (!autotracks && !gal_plinenames_(p, T, T->n, &names, &lines, &ncap)) return 0;
        k = gal_vpeek_(p);
        if (!k) break;
        if (gal_isfn_(k, S("repeat")) && !autotracks) {
            gal_vp q = gal_vsub_(p, k);
            gal_ctok const *c = gal_vpeek_(&q);
            i32 count = 0, autorep = 0;
            if (gal_vident_(c, "auto-fill")) { autorep = 1; q.i++; }
            else if (gal_vident_(c, "auto-fit")) { autorep = 2; q.i++; }
            else {
                f64 v;
                if (!gal_pnum_(&q, 1, 1, &v) || v < 1) return 0;
                count = v > GAL_MAX_TRACKS ? GAL_MAX_TRACKS : (i32)v;
            }
            c = gal_vpeek_(&q);
            if (!c || c->type != GAL_T_COMMA) return 0;
            q.i++;
            if (autorep && T->rep >= 0) return 0;   // one auto repeat only
            // parse the repeated list once, then copy it count times
            i32 first = T->n, nfirst = T->nnames;
            for (;;) {
                if (!gal_plinenames_(&q, T, T->n, &names, &lines, &ncap)) return 0;
                if (!gal_vpeek_(&q)) break;
                gal_strack tr;
                if (!gal_ptracksize_(&q, 0, &tr)) return 0;
                // auto repeats need fixed sizes: a fixed minimum or maximum
                if (autorep && !(tr.min.kind == GAL_V_LEN || tr.min.kind == GAL_V_CALC ||
                                 tr.max.kind == GAL_V_LEN || tr.max.kind == GAL_V_CALC)) return 0;
                if (T->n >= GAL_MAX_TRACKS) return 0;
                *PUSH(p->t, T->t, T->n, cap) = tr;
            }
            i32 len = T->n - first, nlen = T->nnames - nfirst;
            if (len <= 0) return 0;
            if (autorep) {
                T->rep = first;
                T->nrep = len;
                T->autorep = autorep;
            } else {
                for (i32 r = 1; r < count; r++) {
                    if (T->n + len > GAL_MAX_TRACKS) return 0;
                    for (i32 q2 = 0; q2 < len; q2++) {
                        gal_strack tr = T->t[first + q2];
                        *PUSH(p->t, T->t, T->n, cap) = tr;
                    }
                    for (i32 q2 = 0; q2 < nlen; q2++) {
                        gal_str nm = names[nfirst + q2];
                        i32 ln = lines[nfirst + q2] + r * len;
                        i32 cap2 = ncap;
                        *PUSH(p->t, names, T->nnames, ncap) = nm;
                        i32 nn = T->nnames;
                        T->nnames = nn - 1;
                        *PUSH(p->t, lines, T->nnames, cap2) = ln;
                        T->nnames = nn;
                    }
                }
            }
            p->i = k->match + 1;
            continue;
        }
        gal_strack tr;
        if (!gal_ptracksize_(p, 0, &tr)) return 0;
        if (T->n >= GAL_MAX_TRACKS) return 0;
        *PUSH(p->t, T->t, T->n, cap) = tr;
    }
    if (!T->n) return 0;
    T->names = names;
    T->nameline = lines;
done:
    out->kind = GAL_V_DATA;
    out->p = T;
    return 1;
}

// grid-template-areas: strings of names, a rectangle per name.
typedef struct { gal_str *cells; i32 rows, cols; } gal_sareas;

static b32 gal_pareas_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    gal_str *cells = 0;
    i32 n = 0, cap = 0, rows = 0, cols = -1;
    while ((k = gal_vpeek_(p))) {
        if (k->type != GAL_T_STRING) return 0;
        gal_str s = k->s;
        i32 c = 0;
        for (iz i = 0; i < s.len;) {
            u8 ch = (u8)s.data[i];
            if (gal_isspace_(ch)) { i++; continue; }
            iz j = i;
            if (ch == '.') { while (j < s.len && s.data[j] == '.') j++; }
            else {
                while (j < s.len && !gal_isspace_((u8)s.data[j]) && s.data[j] != '.') j++;
            }
            gal_str cell = {s.data + i, j - i};
            if (ch == '.') cell.len = 0;
            if (n >= GAL_MAX_TRACKS * 8) return 0;
            *PUSH(p->t, cells, n, cap) = cell;
            c++;
            i = j;
        }
        if (!c) return 0;
        if (cols >= 0 && c != cols) return 0;
        cols = c;
        rows++;
        if (rows > GAL_MAX_TRACKS) return 0;
        p->i++;
    }
    if (!rows) return 0;
    // every name must form a filled rectangle
    for (i32 a = 0; a < n; a++) {
        if (!cells[a].len) continue;
        b32 seen = 0;
        for (i32 b = 0; b < a && !seen; b++) seen = gal_streq_(cells[a], cells[b]);
        if (seen) continue;
        i32 r0 = rows, c0 = cols, r1 = -1, c1 = -1, cnt = 0;
        for (i32 b = a; b < n; b++) {
            if (!gal_streq_(cells[a], cells[b])) continue;
            i32 r = b / cols, c = b % cols;
            if (r < r0) r0 = r;
            if (c < c0) c0 = c;
            if (r > r1) r1 = r;
            if (c > c1) c1 = c;
            cnt++;
        }
        if (cnt != (r1 - r0 + 1) * (c1 - c0 + 1)) return 0;
        for (i32 r = r0; r <= r1; r++) for (i32 c = c0; c <= c1; c++) {
            if (!gal_streq_(cells[r * cols + c], cells[a])) return 0;
        }
    }
    gal_sareas *A = NEW(p->t, 1, gal_sareas);
    A->cells = cells;
    A->rows = rows;
    A->cols = cols;
    out->kind = GAL_V_DATA;
    out->p = A;
    return 1;
}

static b32 gal_pgridflow_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    i32 dir = -1, dense = 0;
    gal_ctok const *k;
    while ((k = gal_vpeek_(p))) {
        if (gal_vident_(k, "row") && dir < 0) dir = 0;
        else if (gal_vident_(k, "column") && dir < 0) dir = 1;
        else if (gal_vident_(k, "dense") && !dense) dense = 1;
        else break;
        p->i++;
    }
    if (dir < 0 && !dense) return 0;
    if (dir < 0) dir = 0;
    out->kind = GAL_V_KW;
    out->kw = (u16)(dir == 0 ? (dense ? GAL_GRIDFLOW_ROW_DENSE : GAL_GRIDFLOW_ROW)
                             : (dense ? GAL_GRIDFLOW_COLUMN_DENSE : GAL_GRIDFLOW_COLUMN));
    return 1;
}

// A grid line: auto | <ident> | [<integer> && <ident>?] | [span && [<integer> || <ident>]]
// Specified as a gal_sgridline; the name becomes an atom when computed.
typedef struct { i32 kind, n; gal_str name; } gal_sgridline;

static b32 gal_pgridline_(gal_vp *p, gal_sval *out)
{
    gal_sgridline *g = NEW(p->t, 1, gal_sgridline);
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_DATA;
    out->p = g;
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "auto")) { p->i++; return 1; }
    b32 span = 0, haveint = 0;
    i32 n = 0;
    gal_str name = {0, 0};
    while ((k = gal_vpeek_(p))) {
        if (gal_vident_(k, "span")) { if (span) return 0; span = 1; p->i++; continue; }
        if (k->type == GAL_T_IDENT) {
            if (name.data || gal_vident_(k, "auto")) return 0;
            name = k->s;
            p->i++;
            continue;
        }
        f64 v;
        if ((k->type == GAL_T_NUMBER || k->type == GAL_T_FUNCTION) && !haveint && gal_pnum_(p, 0, 1, &v)) {
            if (v == 0) return 0;
            haveint = 1;
            n = v > 10000 ? 10000 : v < -10000 ? -10000 : (i32)v;
            continue;
        }
        return 0;
    }
    if (!haveint && !name.data) return 0;
    if (span && n < 0) return 0;
    g->kind = span ? GAL_GRIDLINE_SPAN : GAL_GRIDLINE_LINE;
    g->n = haveint ? n : (span ? 1 : 0);
    if (name.data) g->name = name;
    return 1;
}

static b32 gal_pbspacing_(gal_vp *p, gal_sval *out)
{
    gal_sval *v = NEW(p->t, 2, gal_sval);
    gal_zero_(out, (iz)sizeof(*out));
    if (!gal_plp_(p, GAL_F_NONNEG | GAL_F_NOPCT, &v[0])) return 0;
    if (!gal_vdone_(p)) { if (!gal_plp_(p, GAL_F_NONNEG | GAL_F_NOPCT, &v[1])) return 0; }
    else v[1] = v[0];
    out->kind = GAL_V_DATA;
    out->p = v;
    return 1;
}

static b32 gal_paspect_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    b32 isauto = 0, ratio = 0;
    f64 a = 0, b = 1;
    gal_ctok const *k;
    while ((k = gal_vpeek_(p))) {
        if (gal_vident_(k, "auto") && !isauto) { isauto = 1; p->i++; continue; }
        if (!ratio && (k->type == GAL_T_NUMBER || k->type == GAL_T_FUNCTION)) {
            if (!gal_pnum_(p, 1, 0, &a)) return 0;
            if (gal_vdelim_(gal_vpeek_(p), '/')) {
                p->i++;
                if (!gal_pnum_(p, 1, 0, &b)) return 0;
            }
            ratio = 1;
            continue;
        }
        return 0;
    }
    if (!isauto && !ratio) return 0;
    out->kind = GAL_V_NUM;
    out->num = ratio && b > 0 && a > 0 ? (f32)(a / b) : 0;
    out->kw = (u16)isauto;
    return 1;
}

static b32 gal_pradius_(gal_vp *p, gal_sval *out)
{
    gal_sval *v = NEW(p->t, 2, gal_sval);
    gal_zero_(out, (iz)sizeof(*out));
    if (!gal_plp_(p, GAL_F_NONNEG, &v[0]) || v[0].kind == GAL_V_KW) return 0;
    if (!gal_vdone_(p)) { if (!gal_plp_(p, GAL_F_NONNEG, &v[1]) || v[1].kind == GAL_V_KW) return 0; }
    else v[1] = v[0];
    out->kind = GAL_V_DATA;
    out->p = v;
    return 1;
}

// display: one keyword, or the multi-keyword forms.
static b32 gal_pdisplay_(gal_vp *p, gal_ctx *cx, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_KW;
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || k->type != GAL_T_IDENT) return 0;
    // custom display types from extensions
    i32 x = gal_ext_displayfind_(cx, k->s);
    if (x >= 0) { out->kw = (u16)(GAL_DISPLAY_CUSTOM + x); p->i++; return 1; }
    i32 outer = -1, inner = -1, list = 0;   // outer: 0 block, 1 inline; inner: 0 flow ...
    gal_str w[3];
    i32 nw = 0;
    while ((k = gal_vpeek_(p)) && k->type == GAL_T_IDENT && nw < 3) { w[nw++] = k->s; p->i++; }
    if (gal_vpeek_(p)) return 0;
    if (nw == 1) {
        static struct { char const *s; i32 v; } const one[] = {
            {"none", GAL_DISPLAY_NONE}, {"block", GAL_DISPLAY_BLOCK}, {"inline", GAL_DISPLAY_INLINE},
            {"inline-block", GAL_DISPLAY_INLINE_BLOCK}, {"flow-root", GAL_DISPLAY_FLOW_ROOT},
            {"list-item", GAL_DISPLAY_LIST_ITEM}, {"flex", GAL_DISPLAY_FLEX}, {"inline-flex", GAL_DISPLAY_INLINE_FLEX},
            {"grid", GAL_DISPLAY_GRID}, {"inline-grid", GAL_DISPLAY_INLINE_GRID}, {"table", GAL_DISPLAY_TABLE},
            {"inline-table", GAL_DISPLAY_INLINE_TABLE}, {"table-row-group", GAL_DISPLAY_TABLE_ROW_GROUP},
            {"table-header-group", GAL_DISPLAY_TABLE_HEADER_GROUP}, {"table-footer-group", GAL_DISPLAY_TABLE_FOOTER_GROUP},
            {"table-row", GAL_DISPLAY_TABLE_ROW}, {"table-cell", GAL_DISPLAY_TABLE_CELL},
            {"table-column-group", GAL_DISPLAY_TABLE_COLUMN_GROUP}, {"table-column", GAL_DISPLAY_TABLE_COLUMN},
            {"table-caption", GAL_DISPLAY_TABLE_CAPTION}, {"contents", GAL_DISPLAY_CONTENTS},
            {"ruby", GAL_DISPLAY_RUBY}, {"ruby-text", GAL_DISPLAY_RUBY_TEXT},
            {"run-in", GAL_DISPLAY_BLOCK}, {"flow", GAL_DISPLAY_BLOCK},
            // (0x100: the legacy -webkit-box, which line-clamp makes a block)
            {"-webkit-box", GAL_DISPLAY_FLEX | 0x100}, {"-webkit-flex", GAL_DISPLAY_FLEX},
            {"-webkit-inline-box", GAL_DISPLAY_INLINE_FLEX | 0x100}, {"-webkit-inline-flex", GAL_DISPLAY_INLINE_FLEX},
            {"ruby-base", GAL_DISPLAY_INLINE}, {"ruby-base-container", GAL_DISPLAY_INLINE},
            {"ruby-text-container", GAL_DISPLAY_RUBY_TEXT},
        };
        for (i32 i = 0; i < countof(one); i++) {
            iz n = 0;
            while (one[i].s[n]) n++;
            gal_str z = {one[i].s, n};
            if (gal_strieq_(w[0], z)) { out->kw = (u16)one[i].v; return 1; }
        }
        return 0;
    }
    for (i32 i = 0; i < nw; i++) {
        if (gal_strieq_(w[i], S("block")) && outer < 0) outer = 0;
        else if (gal_strieq_(w[i], S("inline")) && outer < 0) outer = 1;
        else if (gal_strieq_(w[i], S("run-in")) && outer < 0) outer = 0;
        else if (gal_strieq_(w[i], S("list-item")) && !list) list = 1;
        else if (gal_strieq_(w[i], S("flow")) && inner < 0) inner = 0;
        else if (gal_strieq_(w[i], S("flow-root")) && inner < 0) inner = 1;
        else if (gal_strieq_(w[i], S("flex")) && inner < 0) inner = 2;
        else if (gal_strieq_(w[i], S("grid")) && inner < 0) inner = 3;
        else if (gal_strieq_(w[i], S("table")) && inner < 0) inner = 4;
        else if (gal_strieq_(w[i], S("ruby")) && inner < 0) inner = 5;
        else return 0;
    }
    if (outer < 0) outer = 0;
    if (inner < 0) inner = 0;
    if (list) {
        if (inner > 1) return 0;
        out->kw = outer ? GAL_DISPLAY_INLINE_LIST_ITEM : GAL_DISPLAY_LIST_ITEM;
        return 1;
    }
    static i32 const map[2][6] = {
        {GAL_DISPLAY_BLOCK, GAL_DISPLAY_FLOW_ROOT, GAL_DISPLAY_FLEX, GAL_DISPLAY_GRID, GAL_DISPLAY_TABLE, GAL_DISPLAY_RUBY},
        {GAL_DISPLAY_INLINE, GAL_DISPLAY_INLINE_BLOCK, GAL_DISPLAY_INLINE_FLEX, GAL_DISPLAY_INLINE_GRID, GAL_DISPLAY_INLINE_TABLE, GAL_DISPLAY_RUBY},
    };
    out->kw = (u16)map[outer][inner];
    return 1;
}

// ---- painting values ----

// A position (background-position, gradient centers): 1 to 4 values of
// keywords and lengths, into x and y as lengths (right 10px is
// calc(100% - 10px)).
static b32 gal_pposition_(gal_vp *p, gal_sval *xy)
{
    gal_sval v[4];
    i32 kw[4], n = 0;
    while (n < 4) {
        gal_ctok const *k = gal_vpeek_(p);
        if (!k) break;
        kw[n] = -1;
        if (k->type == GAL_T_IDENT) {
            if (gal_vident_(k, "left")) kw[n] = 0;
            else if (gal_vident_(k, "center")) kw[n] = 1;
            else if (gal_vident_(k, "right")) kw[n] = 2;
            else if (gal_vident_(k, "top")) kw[n] = 3;
            else if (gal_vident_(k, "bottom")) kw[n] = 4;
            else break;
            p->i++;
            gal_zero_(&v[n], (iz)sizeof(gal_sval));
            n++;
            continue;
        }
        i32 save = p->i;
        if (!gal_plp_(p, 0, &v[n]) || v[n].kind == GAL_V_KW) { p->i = save; break; }
        n++;
    }
    if (!n) return 0;
    // resolve: per axis, an edge keyword plus an optional offset
    gal_sval *X = &xy[0], *Y = &xy[1];
    gal_zero_(X, 2 * (iz)sizeof(gal_sval));
    X->kind = Y->kind = GAL_V_LEN;
    X->unit = Y->unit = GAL_U_PCT;
    X->num = Y->num = 50;
    #define PCT_(o, pc) do { (o)->kind = GAL_V_LEN; (o)->unit = GAL_U_PCT; (o)->num = (pc); } while (0)
    if (n == 1) {
        if (kw[0] < 0) { *X = v[0]; }
        else if (kw[0] == 0 || kw[0] == 2) PCT_(X, kw[0] ? 100 : 0);
        else if (kw[0] == 3 || kw[0] == 4) PCT_(Y, kw[0] == 3 ? 0 : 100);
        return 1;
    }
    if (n == 2) {
        b32 swap = (kw[0] == 3 || kw[0] == 4) || (kw[1] == 0 || kw[1] == 2);
        i32 a = swap ? 1 : 0, b = swap ? 0 : 1;
        if (kw[a] < 0) *X = v[a]; else if (kw[a] == 0 || kw[a] == 2) PCT_(X, kw[a] ? 100 : 0); else if (kw[a] != 1) return 0;
        if (kw[b] < 0) *Y = v[b]; else if (kw[b] == 3 || kw[b] == 4) PCT_(Y, kw[b] == 3 ? 0 : 100); else if (kw[b] != 1) return 0;
        if (swap && (kw[a] < 0 || kw[b] < 0)) return 0;   // "top 10px" style needs 3-4 values
        return 1;
    }
    // 3 or 4 values: keyword offset pairs
    for (i32 q = 0; q < n;) {
        if (kw[q] < 0) return 0;
        b32 hasoff = q + 1 < n && kw[q + 1] < 0;
        b32 horiz = kw[q] == 0 || kw[q] == 2;
        gal_sval *o = horiz ? X : Y;
        if (kw[q] == 1) { PCT_(o, 50); q++; continue; }
        b32 far = kw[q] == 2 || kw[q] == 4;
        if (!hasoff) PCT_(o, far ? 100 : 0);
        else if (!far) *o = v[q + 1];
        else {
            // 100% minus the offset, as calc
            gal_sval off = v[q + 1];
            gal_calc *c = NEW(p->t, 1, gal_calc);
            gal_cop *ops = NEW(p->t, 3, gal_cop);
            ops[0].op = GAL_C_LEAF; ops[0].unit = GAL_U_PCT; ops[0].v = 100;
            ops[1].op = GAL_C_LEAF; ops[1].unit = off.unit; ops[1].v = -off.num;
            if (off.kind == GAL_V_CALC) return 0;
            ops[2].op = GAL_C_ADD; ops[2].arity = 2;
            c->op = ops; c->n = 3; c->type = GAL_TY_LENGTH; c->haspct = 1;
            o->kind = GAL_V_CALC;
            o->p = c;
        }
        q += hasoff ? 2 : 1;
    }
    #undef PCT_
    return 1;
}

// A gradient's stops: color [position [position]]?, commas.
typedef struct { gal_scolor c; gal_sval pos; } gal_sstop;
typedef struct {
    u8 kind, repeating, circle, extent;
    gal_str url;
    f32 angle;
    gal_sval size[2], center[2];
    gal_sstop *stops; i32 nstops;
} gal_simage;

static b32 gal_pstops_(gal_vp *p, gal_simage *im, b32 angular)
{
    i32 cap = 0;
    for (;;) {
        gal_ctok const *k = gal_vpeek_(p);
        if (!k) break;
        gal_sstop st;
        gal_zero_(&st, (iz)sizeof(st));
        b32 havecolor = gal_vcolor_(p, &st.c, 0);
        gal_sval pos[2];
        i32 np = 0;
        while (np < 2) {
            gal_ctok const *q = gal_vpeek_(p);
            if (!q || q->type == GAL_T_COMMA) break;
            if (angular && q->type == GAL_T_DIMENSION) {
                i32 u = gal_unitfind_(q->s);
                if (u >= 0 && gal_units_[u].type == GAL_TY_ANGLE) {
                    gal_zero_(&pos[np], (iz)sizeof(gal_sval));
                    pos[np].kind = GAL_V_LEN;
                    pos[np].unit = GAL_U_PCT;
                    pos[np].num = (f32)(gal_tocanon_(q->num, u, 0) / 3.6);
                    p->i++;
                    np++;
                    continue;
                }
            }
            if (!gal_plp_(p, 0, &pos[np]) || pos[np].kind == GAL_V_KW) return 0;
            np++;
        }
        if (!havecolor && !np) return 0;
        if (!havecolor) { gal_ctok const *q = gal_vpeek_(p); if (q && q->type == GAL_T_COMMA) p->i++; continue; }   // a hint: ignored
        st.pos.kind = GAL_V_KW;
        st.pos.kw = GAL_L_AUTO;
        if (np) st.pos = pos[0];
        *PUSH(p->t, im->stops, im->nstops, cap) = st;
        if (np == 2) {
            st.pos = pos[1];
            *PUSH(p->t, im->stops, im->nstops, cap) = st;
        }
        gal_ctok const *c = gal_vpeek_(p);
        if (!c) break;
        if (c->type != GAL_T_COMMA) return 0;
        p->i++;
    }
    return im->nstops >= 2;
}

// One image: none, url(), or a gradient function.
static b32 gal_pimage1_(gal_vp *p, gal_simage *im)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(im, (iz)sizeof(*im));
    if (!k) return 0;
    if (gal_vident_(k, "none")) { p->i++; return 1; }
    if (k->type == GAL_T_URL) { im->kind = GAL_IMAGE_URL; im->url = gal_urlres_(p->t, k->s); p->i++; return 1; }
    if (k->type != GAL_T_FUNCTION) return 0;
    gal_vp q = gal_vsub_(p, k);
    gal_str fn = k->s;
    if (gal_strieq_(fn, S("url")) || gal_strieq_(fn, S("src"))) {
        gal_ctok const *a = gal_vpeek_(&q);
        if (!a || a->type != GAL_T_STRING) return 0;
        im->kind = GAL_IMAGE_URL;
        im->url = gal_urlres_(p->t, a->s);
        q.i++;
        if (!gal_vdone_(&q)) return 0;
        p->i = k->match + 1;
        return 1;
    }
    b32 rep = fn.len > 10 && gal_strieq_((gal_str){fn.data, 10}, S("repeating-"));
    gal_str base = rep ? (gal_str){fn.data + 10, fn.len - 10} : fn;
    b32 prefixed = base.len > 8 && gal_strieq_((gal_str){base.data, 8}, S("-webkit-"));
    if (prefixed) base = (gal_str){base.data + 8, base.len - 8};
    im->repeating = (u8)rep;
    if (gal_strieq_(fn, S("-webkit-gradient"))) {
        // the old WebKit form: -webkit-gradient(linear, <point>, <point>,
        // from(c), to(c), color-stop(f, c)...). Linear only: the direction
        // from the points' keywords and percentages, as an angle.
        if (!gal_vident_(gal_vpeek_(&q), "linear")) return 0;
        q.i++;
        f64 pt[2][2];
        for (i32 r = 0; r < 2; r++) {
            gal_ctok const *c = gal_vpeek_(&q);
            if (!c || c->type != GAL_T_COMMA) return 0;
            q.i++;
            for (i32 ax = 0; ax < 2; ax++) {
                gal_ctok const *z = gal_vpeek_(&q);
                if (!z) return 0;
                if (gal_vident_(z, "left") || gal_vident_(z, "top")) pt[r][ax] = 0;
                else if (gal_vident_(z, "right") || gal_vident_(z, "bottom")) pt[r][ax] = 1;
                else if (gal_vident_(z, "center")) pt[r][ax] = 0.5;
                else if (z->type == GAL_T_PERCENTAGE) pt[r][ax] = z->num / 100;
                else if (z->type == GAL_T_NUMBER) pt[r][ax] = z->num / 100;   // px: a guess on a 100px box
                else return 0;
                q.i++;
            }
        }
        f64 dx = pt[1][0] - pt[0][0], dy = pt[1][1] - pt[0][1];
        if (dx == 0 && dy == 0) dy = 1;
        f64 ang = gal_atan2_(dx, -dy) * 180 / gal_pi_;
        im->kind = GAL_IMAGE_LINEAR;
        im->angle = (f32)(ang < 0 ? ang + 360 : ang);
        i32 cap = 0;
        while (gal_vpeek_(&q)) {
            gal_ctok const *c = gal_vpeek_(&q);
            if (c->type != GAL_T_COMMA) return 0;
            q.i++;
            gal_ctok const *f = gal_vpeek_(&q);
            if (!f || f->type != GAL_T_FUNCTION) return 0;
            gal_vp a2 = gal_vsub_(&q, f);
            gal_sstop st;
            gal_zero_(&st, (iz)sizeof(st));
            st.pos.kind = GAL_V_LEN;
            st.pos.unit = GAL_U_PCT;
            if (gal_strieq_(f->s, S("from"))) st.pos.num = 0;
            else if (gal_strieq_(f->s, S("to"))) st.pos.num = 100;
            else if (gal_strieq_(f->s, S("color-stop"))) {
                gal_ctok const *n = gal_vpeek_(&a2);
                if (!n || (n->type != GAL_T_NUMBER && n->type != GAL_T_PERCENTAGE)) return 0;
                st.pos.num = (f32)(n->type == GAL_T_NUMBER ? n->num * 100 : n->num);
                a2.i++;
                gal_ctok const *cm = gal_vpeek_(&a2);
                if (!cm || cm->type != GAL_T_COMMA) return 0;
                a2.i++;
            } else return 0;
            if (!gal_vcolor_(&a2, &st.c, 0) || !gal_vdone_(&a2)) return 0;
            *PUSH(p->t, im->stops, im->nstops, cap) = st;
            q.i = f->match + 1;
        }
        if (im->nstops < 2) return 0;
        p->i = k->match + 1;
        return 1;
    }
    im->center[0].kind = im->center[1].kind = GAL_V_LEN;
    im->center[0].unit = im->center[1].unit = GAL_U_PCT;
    im->center[0].num = im->center[1].num = 50;
    gal_ctok const *a = gal_vpeek_(&q);
    if (gal_strieq_(base, S("linear-gradient"))) {
        im->kind = GAL_IMAGE_LINEAR;
        im->angle = 180;   // to bottom
        b32 lead = 0;
        if (a && a->type == GAL_T_DIMENSION) {
            i32 u = gal_unitfind_(a->s);
            if (u >= 0 && gal_units_[u].type == GAL_TY_ANGLE) {
                im->angle = (f32)gal_tocanon_(a->num, u, 0);
                // prefixed angles are mathematical: 0deg points right, counterclockwise
                if (prefixed) { f32 g = 90 - im->angle; g = (f32)gal_fmod_(g, 360); im->angle = g < 0 ? g + 360 : g; }
                q.i++;
                lead = 1;
            }
        } else if (a && a->type == GAL_T_NUMBER && a->num == 0) { im->angle = prefixed ? 90 : 0; q.i++; lead = 1; }
        else if (prefixed && a && a->type == GAL_T_IDENT && !gal_vident_(a, "to")) {
            // prefixed sides name where the gradient starts: top is "to bottom"
            i32 h = 0, v = 0;
            for (i32 r = 0; r < 2; r++) {
                gal_ctok const *d2 = gal_vpeek_(&q);
                if (gal_vident_(d2, "left") && !h) { h = 1; q.i++; }
                else if (gal_vident_(d2, "right") && !h) { h = -1; q.i++; }
                else if (gal_vident_(d2, "top") && !v) { v = 1; q.i++; }
                else if (gal_vident_(d2, "bottom") && !v) { v = -1; q.i++; }
                else if (gal_vident_(d2, "center")) q.i++;
            }
            if (!h && !v) return 0;
            if (!h) im->angle = v < 0 ? 0 : 180;
            else if (!v) im->angle = h < 0 ? 270 : 90;
            else im->angle = h > 0 ? (v < 0 ? 45 : 135) : (v < 0 ? 315 : 225);
            lead = 1;
        }
        else if (gal_vident_(a, "to")) {
            q.i++;
            i32 h = 0, v = 0;   // -1 left/top, 1 right/bottom
            for (i32 r = 0; r < 2; r++) {
                gal_ctok const *d2 = gal_vpeek_(&q);
                if (gal_vident_(d2, "left") && !h) { h = -1; q.i++; }
                else if (gal_vident_(d2, "right") && !h) { h = 1; q.i++; }
                else if (gal_vident_(d2, "top") && !v) { v = -1; q.i++; }
                else if (gal_vident_(d2, "bottom") && !v) { v = 1; q.i++; }
            }
            if (!h && !v) return 0;
            // corners: 45-degree approximations (exact angles need the box)
            if (!h) im->angle = v < 0 ? 0 : 180;
            else if (!v) im->angle = h < 0 ? 270 : 90;
            else im->angle = h > 0 ? (v < 0 ? 45 : 135) : (v < 0 ? 315 : 225);
            lead = 1;
        }
        if (lead) {
            gal_ctok const *c = gal_vpeek_(&q);
            if (!c || c->type != GAL_T_COMMA) return 0;
            q.i++;
        }
        if (!gal_pstops_(&q, im, 0)) return 0;
    } else if (gal_strieq_(base, S("radial-gradient"))) {
        im->kind = GAL_IMAGE_RADIAL;
        im->extent = GAL_RADIAL_FARTHEST_CORNER;
        b32 lead = 0, shape = 0;
        i32 nsz = 0;
        for (;;) {
            gal_ctok const *d2 = gal_vpeek_(&q);
            if (!d2) break;
            if (gal_vident_(d2, "circle")) { im->circle = 1; shape = 1; q.i++; lead = 1; continue; }
            if (gal_vident_(d2, "ellipse")) { shape = 1; q.i++; lead = 1; continue; }
            if (gal_vident_(d2, "closest-side")) { im->extent = GAL_RADIAL_CLOSEST_SIDE; q.i++; lead = 1; continue; }
            if (gal_vident_(d2, "closest-corner")) { im->extent = GAL_RADIAL_CLOSEST_CORNER; q.i++; lead = 1; continue; }
            if (gal_vident_(d2, "farthest-side")) { im->extent = GAL_RADIAL_FARTHEST_SIDE; q.i++; lead = 1; continue; }
            if (gal_vident_(d2, "farthest-corner")) { im->extent = GAL_RADIAL_FARTHEST_CORNER; q.i++; lead = 1; continue; }
            if (gal_vident_(d2, "at")) {
                q.i++;
                if (!gal_pposition_(&q, im->center)) return 0;
                lead = 1;
                continue;
            }
            if (nsz < 2 && (d2->type == GAL_T_DIMENSION || d2->type == GAL_T_PERCENTAGE || d2->type == GAL_T_NUMBER)) {
                if (!gal_plp_(&q, GAL_F_NONNEG, &im->size[nsz])) return 0;
                nsz++;
                im->extent = GAL_RADIAL_EXPLICIT;
                lead = 1;
                continue;
            }
            break;
        }
        if (nsz == 1) { im->circle = 1; im->size[1] = im->size[0]; }
        (void)shape;
        if (lead) {
            gal_ctok const *c = gal_vpeek_(&q);
            if (!c || c->type != GAL_T_COMMA) return 0;
            q.i++;
        }
        if (!gal_pstops_(&q, im, 0)) return 0;
    } else if (gal_strieq_(base, S("conic-gradient"))) {
        im->kind = GAL_IMAGE_CONIC;
        b32 lead = 0;
        if (gal_vident_(a, "from")) {
            q.i++;
            gal_ctok const *d2 = gal_vpeek_(&q);
            i32 u = d2 && d2->type == GAL_T_DIMENSION ? gal_unitfind_(d2->s) : -1;
            if (u < 0 || gal_units_[u].type != GAL_TY_ANGLE) return 0;
            im->angle = (f32)gal_tocanon_(d2->num, u, 0);
            q.i++;
            lead = 1;
        }
        if (gal_vident_(gal_vpeek_(&q), "at")) {
            q.i++;
            if (!gal_pposition_(&q, im->center)) return 0;
            lead = 1;
        }
        if (lead) {
            gal_ctok const *c = gal_vpeek_(&q);
            if (!c || c->type != GAL_T_COMMA) return 0;
            q.i++;
        }
        if (!gal_pstops_(&q, im, 1)) return 0;
    } else return 0;
    p->i = k->match + 1;
    return 1;
}

// A comma-separated list: calls one(p, item) for each; items of size sz.
typedef b32 (*gal_poneitem)(gal_vp *p, void *item, i32 arg);

static b32 gal_plist_(gal_vp *p, iz sz, gal_poneitem one, i32 arg, gal_sval *out)
{
    char *v = 0;
    i32 n = 0;
    iz cap = 0;
    for (;;) {
        if (n >= 1024) return 0;
        if ((n + 1) * sz > cap) {
            iz nc = cap ? cap * 2 : sz * 4;
            char *nv = NEWRAW(p->t, nc, char);
            if (n) gal_cpy_(nv, v, n * sz);
            v = nv;
            cap = nc;
        }
        gal_zero_(v + n * sz, sz);
        if (!one(p, v + n * sz, arg)) return 0;
        n++;
        gal_ctok const *k = gal_vpeek_(p);
        if (!k) break;
        if (k->type != GAL_T_COMMA) return 0;
        p->i++;
    }
    out->kind = GAL_V_DATA;
    out->p = v;
    out->num = (f32)n;
    return 1;
}

static b32 gal_pimageitem_(gal_vp *p, void *it, i32 arg) { (void)arg; return gal_pimage1_(p, (gal_simage *)it); }
static b32 gal_pposition1_(gal_vp *p, void *it, i32 arg) { (void)arg; return gal_pposition_(p, (gal_sval *)it); }

// background-size: cover | contain | [<lp> | auto]{1,2}
typedef struct { u8 kind; gal_sval w, h; } gal_sbgsize;
static b32 gal_pbgsize1_(gal_vp *p, void *it, i32 arg)
{
    gal_sbgsize *z = (gal_sbgsize *)it;
    (void)arg;
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "cover")) { z->kind = GAL_BGSIZE_COVER; p->i++; return 1; }
    if (gal_vident_(k, "contain")) { z->kind = GAL_BGSIZE_CONTAIN; p->i++; return 1; }
    if (!gal_plp_(p, GAL_F_AUTO | GAL_F_NONNEG, &z->w)) return 0;
    // the second size is optional (in the background shorthand, other
    // components may follow)
    i32 save = p->i;
    if (!gal_vpeek_(p) || !gal_plp_(p, GAL_F_AUTO | GAL_F_NONNEG, &z->h)) {
        p->i = save;
        gal_zero_(&z->h, (iz)sizeof(z->h));
        z->h.kind = GAL_V_KW;
        z->h.kw = GAL_L_AUTO;
    }
    return 1;
}

// background-repeat: repeat-x | repeat-y | <repeat>{1,2}
static b32 gal_pbgrepeat1_(gal_vp *p, void *it, i32 arg)
{
    u8 *r = (u8 *)it;
    (void)arg;
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "repeat-x")) { r[0] = GAL_BGREPEAT_REPEAT; r[1] = GAL_BGREPEAT_NO_REPEAT; p->i++; return 1; }
    if (gal_vident_(k, "repeat-y")) { r[0] = GAL_BGREPEAT_NO_REPEAT; r[1] = GAL_BGREPEAT_REPEAT; p->i++; return 1; }
    i32 a, b;
    if (!gal_vkwset_(p, GAL_KS_BGREPEAT, &a)) return 0;
    gal_ctok const *n = gal_vpeek_(p);
    if (n && n->type == GAL_T_IDENT && gal_vkwset_(p, GAL_KS_BGREPEAT, &b)) {} else b = a;
    r[0] = (u8)a;
    r[1] = (u8)b;
    return 1;
}

static b32 gal_pkwitem_(gal_vp *p, void *it, i32 arg)
{
    i32 kw;
    if (!gal_vkwset_(p, arg, &kw)) return 0;
    *(u8 *)it = (u8)kw;
    return 1;
}

// A shadow: [inset]? <length>{2,4} [color]? in any order of the groups.
typedef struct { gal_sval len[4]; i32 nlen; gal_scolor color; u8 hascolor, inset; } gal_sshadow;
static b32 gal_pshadow1_(gal_vp *p, void *it, i32 box)
{
    gal_sshadow *sh = (gal_sshadow *)it;
    for (i32 guard = 0; guard < 8; guard++) {
        gal_ctok const *k = gal_vpeek_(p);
        if (!k || k->type == GAL_T_COMMA) break;
        if (box && gal_vident_(k, "inset") && !sh->inset) { sh->inset = 1; p->i++; continue; }
        if (!sh->nlen && (k->type == GAL_T_DIMENSION || k->type == GAL_T_NUMBER || (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)))) {
            while (sh->nlen < (box ? 4 : 3)) {
                gal_ctok const *q = gal_vpeek_(p);
                if (!q || !(q->type == GAL_T_DIMENSION || q->type == GAL_T_NUMBER || (q->type == GAL_T_FUNCTION && gal_isfuncname_math_(q->s)))) break;
                if (!gal_plp_(p, GAL_F_NOPCT, &sh->len[sh->nlen])) return 0;
                sh->nlen++;
            }
            if (sh->nlen < 2) return 0;
            continue;
        }
        if (!sh->hascolor && gal_vcolor_(p, &sh->color, 0)) { sh->hascolor = 1; continue; }
        return 0;
    }
    return sh->nlen >= 2;
}

static b32 gal_pdecoline_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_KW;
    if (gal_vident_(k, "none")) { p->i++; return 1; }
    i32 bits = 0;
    while ((k = gal_vpeek_(p))) {
        i32 b = gal_vident_(k, "underline") ? GAL_DECO_UNDERLINE : gal_vident_(k, "overline") ? GAL_DECO_OVERLINE :
                gal_vident_(k, "line-through") ? GAL_DECO_LINE_THROUGH : gal_vident_(k, "blink") ? GAL_DECO_BLINK : 0;
        if (!b || (bits & b)) break;
        bits |= b;
        p->i++;
    }
    if (!bits) return 0;
    out->kw = (u16)bits;
    return 1;
}

// cursor: [<url> [<x> <y>]?,]* <keyword>; the urls are skipped.
static b32 gal_pcursor_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_KW;
    for (;;) {
        gal_ctok const *k = gal_vpeek_(p);
        if (!k) return 0;
        if (k->type == GAL_T_URL || gal_isfn_(k, S("url")) || gal_isfn_(k, S("image-set"))) {
            p->i = k->type == GAL_T_URL ? p->i + 1 : k->match + 1;
            f64 v;
            if (gal_vpeek_(p) && gal_vpeek_(p)->type == GAL_T_NUMBER) { gal_pnum_(p, 0, 0, &v); gal_pnum_(p, 0, 0, &v); }
            gal_ctok const *c = gal_vpeek_(p);
            if (!c || c->type != GAL_T_COMMA) return 0;
            p->i++;
            continue;
        }
        i32 kw;
        if (gal_vident_(k, "hand")) { out->kw = GAL_CURSOR_POINTER; p->i++; return 1; }
        if (!gal_vkwset_(p, GAL_KS_CURSOR, &kw)) return 0;
        out->kw = (u16)kw;
        return 1;
    }
}


// ---- animations ----

// A time in seconds (arg: negative allowed).
static b32 gal_ptime1_(gal_vp *p, void *it, i32 arg)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k) return 0;
    f64 v;
    if (k->type == GAL_T_DIMENSION) {
        i32 u = gal_unitfind2_(p->cx, k->s);
        if (u < 0 || u >= GAL_U_COUNT || gal_units_[u].type != GAL_TY_TIME) return 0;
        v = gal_tocanon_(k->num, u, 0);
        p->i++;
    } else if (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        gal_calc *c = gal_calcparse_(p, GAL_TY_TIME, -1);
        if (!c) return 0;
        v = gal_calceval_(c, 0, 0);
    } else return 0;
    if (!arg && v < 0) return 0;
    *(f32 *)it = (f32)v;
    return 1;
}

// infinite (-1) or a number >= 0.
static b32 gal_piter1_(gal_vp *p, void *it, i32 arg)
{
    (void)arg;
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "infinite")) { *(f32 *)it = -1; p->i++; return 1; }
    f64 v;
    if (!gal_pnum_(p, 1, 0, &v)) return 0;
    *(f32 *)it = (f32)v;
    return 1;
}

// An animation name: an identifier (none: empty) or a string.
// fill, stroke: none | <color> | <url> [none | <color>]? | context-fill |
// context-stroke
typedef struct { u8 kind, fallback; gal_scolor color; gal_str url; } gal_spaint;
static b32 gal_ppaint_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    gal_spaint *v = NEW(p->t, 1, gal_spaint);
    gal_ctok const *k = gal_vpeek_(p);
    if (!k) return 0;
    if (gal_vident_(k, "none") || gal_vident_(k, "context-fill") || gal_vident_(k, "context-stroke")) {
        p->i++;
        v->kind = GAL_PAINT_NONE;
    } else if (k->type == GAL_T_URL || gal_isfn_(k, S("url"))) {
        gal_sval u;
        if (!gal_pimage_(p, &u) || u.kind != GAL_V_DATA) return 0;
        v->kind = GAL_PAINT_URL;
        v->url = *(gal_str const *)u.p;
        k = gal_vpeek_(p);
        if (gal_vident_(k, "none")) { p->i++; v->fallback = GAL_PAINT_NONE; }
        else if (k) { if (!gal_vcolor_(p, &v->color, 0)) return 0; v->fallback = GAL_PAINT_COLOR; }
    } else {
        if (!gal_vcolor_(p, &v->color, 0)) return 0;
        v->kind = GAL_PAINT_COLOR;
    }
    out->kind = GAL_V_DATA;
    out->p = v;
    return 1;
}

// stroke-dasharray: none | [<length-percentage> | <number>]# (commas or
// spaces; a number is px)
static b32 gal_pdash_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "none")) { p->i++; out->kind = GAL_V_KW; return 1; }
    gal_sval *v = 0;
    i32 n = 0, cap = 0;
    while ((k = gal_vpeek_(p))) {
        if (n && k->type == GAL_T_COMMA) { p->i++; k = gal_vpeek_(p); if (!k) return 0; }
        if (n >= 256) return 0;
        gal_sval e;
        if (k->type == GAL_T_NUMBER) {
            if (k->num < 0) return 0;
            gal_zero_(&e, (iz)sizeof(e));
            e.kind = GAL_V_LEN;
            e.unit = GAL_U_PX;
            e.num = (f32)k->num;
            p->i++;
        } else if (!gal_plp_(p, GAL_F_NONNEG, &e) || e.kind == GAL_V_KW) return 0;
        *PUSH(p->t, v, n, cap) = e;
    }
    if (!n) return 0;
    out->kind = GAL_V_DATA;
    out->p = v;
    out->num = (f32)n;
    return 1;
}

// contain: none | strict | content | [size | inline-size] || layout ||
// style || paint
static b32 gal_pcontain_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_NUM;
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "none")) { p->i++; return 1; }
    if (gal_vident_(k, "strict")) { p->i++; out->num = GAL_CONTAIN_SIZE | GAL_CONTAIN_LAYOUT | GAL_CONTAIN_PAINT | GAL_CONTAIN_STYLE; return 1; }
    if (gal_vident_(k, "content")) { p->i++; out->num = GAL_CONTAIN_LAYOUT | GAL_CONTAIN_PAINT | GAL_CONTAIN_STYLE; return 1; }
    i32 bits = 0;
    while ((k = gal_vpeek_(p))) {
        i32 b = gal_vident_(k, "size") ? GAL_CONTAIN_SIZE : gal_vident_(k, "inline-size") ? GAL_CONTAIN_INLINE_SIZE :
                gal_vident_(k, "layout") ? GAL_CONTAIN_LAYOUT : gal_vident_(k, "style") ? GAL_CONTAIN_STYLE :
                gal_vident_(k, "paint") ? GAL_CONTAIN_PAINT : 0;
        if (!b || (bits & b) || ((bits | b) & 3) == 3) return 0;
        bits |= b;
        p->i++;
    }
    if (!bits) return 0;
    out->num = (f32)bits;
    return 1;
}

// container-name: none | <custom-ident>+ (stops at a '/', for the
// container shorthand)
static b32 gal_pnames_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    gal_ctok const *k = gal_vpeek_(p);
    out->kind = GAL_V_DATA;
    if (gal_vident_(k, "none")) { p->i++; return 1; }
    gal_str *v = 0;
    i32 n = 0, cap = 0;
    while ((k = gal_vpeek_(p)) && !gal_vdelim_(k, '/')) {
        if (k->type != GAL_T_IDENT || gal_vident_(k, "none") || gal_vident_(k, "and") || gal_vident_(k, "or") ||
            gal_vident_(k, "not") || gal_vident_(k, "default") || gal_vident_(k, "initial") || gal_vident_(k, "inherit") ||
            gal_vident_(k, "unset") || n >= 64) return 0;
        *PUSH(p->t, v, n, cap) = k->s;
        p->i++;
    }
    if (!n) return 0;
    out->p = v;
    out->num = (f32)n;
    return 1;
}

static b32 gal_panimname1_(gal_vp *p, void *it, i32 arg)
{
    (void)arg;
    gal_ctok const *k = gal_vpeek_(p);
    if (!k) return 0;
    gal_str *o = (gal_str *)it;
    if (gal_vident_(k, "none")) { o->data = ""; o->len = 0; p->i++; return 1; }
    if (k->type == GAL_T_STRING) { *o = k->s; p->i++; return 1; }
    if (k->type != GAL_T_IDENT || gal_vident_(k, "initial") || gal_vident_(k, "inherit") || gal_vident_(k, "unset") ||
        gal_vident_(k, "default")) return 0;
    *o = k->s;
    p->i++;
    return 1;
}

// A timing function (kept by nobody: galley draws no frames).
static b32 gal_peasing_(gal_vp *p)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k) return 0;
    static char const *const kw[] = {"linear", "ease", "ease-in", "ease-out", "ease-in-out", "step-start", "step-end"};
    for (i32 q = 0; q < (i32)countof(kw); q++) if (gal_vident_(k, kw[q])) { p->i++; return 1; }
    if (k->type == GAL_T_FUNCTION && (gal_strieq_(k->s, S("cubic-bezier")) || gal_strieq_(k->s, S("steps")) ||
                                      gal_strieq_(k->s, S("linear")))) {
        p->i = (k->match > p->i ? k->match : p->end - 1) + 1;
        return 1;
    }
    return 0;
}

// A comma between arguments (when not the first).
static b32 gal_pcomma_(gal_vp *p, i32 i)
{
    if (!i) return 1;
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || k->type != GAL_T_COMMA) return 0;
    p->i++;
    return 1;
}

// ---- clip-path ----

// ---- path() and shape(): flattened to polygons ----

static b32 gal_pangle_(gal_vp *p, b32 zerook, f64 *deg);

// A path-data number: sign, digits, fraction, exponent (already checked).
static f64 gal_pathnum_(gal_str v)
{
    f64 x = 0, sc = 1;
    b32 neg = 0;
    iz i = 0;
    if (i < v.len && (v.data[i] == '-' || v.data[i] == '+')) neg = v.data[i++] == '-';
    for (; i < v.len && gal_isdigit_((u8)v.data[i]); i++) x = x * 10 + (v.data[i] - '0');
    if (i < v.len && v.data[i] == '.') for (i++; i < v.len && gal_isdigit_((u8)v.data[i]); i++) { sc /= 10; x += (v.data[i] - '0') * sc; }
    if (i < v.len && (v.data[i] | 32) == 'e') {
        i++;
        b32 en = 0;
        i32 e = 0;
        if (i < v.len && (v.data[i] == '-' || v.data[i] == '+')) en = v.data[i++] == '-';
        for (; i < v.len && gal_isdigit_((u8)v.data[i]) && e < 400; i++) e = e * 10 + (v.data[i] - '0');
        x *= gal_pow_(10, en ? -e : e);
    }
    return neg ? -x : x;
}

// A point as px plus a percentage of the reference box, per axis: curves
// are flattened as linear combinations, exact for both parts.
typedef struct { f64 px[2], pc[2]; } gal_spt;
typedef struct { gal_t *t; gal_spt *v; i32 n, cap; gal_spt start, cur, ctl; b32 hasctl; b32 bad; } gal_flat;

static void gal_flatpush_(gal_flat *F, gal_spt q)
{
    if (F->n >= 8192) { F->bad = 1; return; }
    *PUSH(F->t, F->v, F->n, F->cap) = q;
    F->cur = q;
}

static gal_spt gal_sptlerp_(gal_spt const *p, f64 const *w, i32 n)
{
    gal_spt r;
    gal_zero_(&r, (iz)sizeof(r));
    for (i32 k = 0; k < n; k++)
        for (i32 a = 0; a < 2; a++) { r.px[a] += w[k] * p[k].px[a]; r.pc[a] += w[k] * p[k].pc[a]; }
    return r;
}

// A cubic (or quadratic, nc 3) Bezier from the current point, 16 segments.
static void gal_flatcurve_(gal_flat *F, gal_spt c1, gal_spt c2, gal_spt e, i32 nc)
{
    gal_spt P[4] = {F->cur, c1, c2, e};
    if (nc == 3) P[2] = e;
    for (i32 s = 1; s <= 16; s++) {
        f64 t = s / 16.0, u = 1 - t, w[4];
        if (nc == 3) { w[0] = u * u; w[1] = 2 * u * t; w[2] = t * t; }
        else { w[0] = u * u * u; w[1] = 3 * u * u * t; w[2] = 3 * u * t * t; w[3] = t * t * t; }
        gal_flatpush_(F, gal_sptlerp_(P, w, nc));
    }
}

// An SVG elliptical arc from the current point to e (px only: radii and
// both ends resolved in px; percentages are dropped).
static void gal_flatarc_(gal_flat *F, f64 rx, f64 ry, f64 rot, b32 large, b32 sweep, gal_spt e)
{
    f64 x1 = F->cur.px[0], y1 = F->cur.px[1], x2 = e.px[0], y2 = e.px[1];
    rx = gal_fabs_(rx); ry = gal_fabs_(ry);
    if (rx == 0 || ry == 0) { gal_flatpush_(F, e); return; }
    f64 ph = rot * gal_pi_ / 180, cp = gal_cos_(ph), sp = gal_sin_(ph);
    f64 dx = (x1 - x2) / 2, dy = (y1 - y2) / 2;
    f64 xp = cp * dx + sp * dy, yp = -sp * dx + cp * dy;
    f64 lam = xp * xp / (rx * rx) + yp * yp / (ry * ry);
    if (lam > 1) { f64 s = gal_sqrt_(lam); rx *= s; ry *= s; }
    f64 num = rx * rx * ry * ry - rx * rx * yp * yp - ry * ry * xp * xp, den = rx * rx * yp * yp + ry * ry * xp * xp;
    f64 co = den > 0 && num > 0 ? gal_sqrt_(num / den) : 0;
    if (large == sweep) co = -co;
    f64 cxp = co * rx * yp / ry, cyp = -co * ry * xp / rx;
    f64 cx = cp * cxp - sp * cyp + (x1 + x2) / 2, cy = sp * cxp + cp * cyp + (y1 + y2) / 2;
    f64 t1 = gal_atan2_((yp - cyp) / ry, (xp - cxp) / rx), t2 = gal_atan2_((-yp - cyp) / ry, (-xp - cxp) / rx);
    f64 dt = t2 - t1;
    if (sweep && dt < 0) dt += 2 * gal_pi_;
    if (!sweep && dt > 0) dt -= 2 * gal_pi_;
    for (i32 s = 1; s <= 24; s++) {
        f64 t = t1 + dt * s / 24, ex = rx * gal_cos_(t), ey = ry * gal_sin_(t);
        gal_spt q;
        gal_zero_(&q, (iz)sizeof(q));
        q.px[0] = cp * ex - sp * ey + cx;
        q.px[1] = sp * ex + cp * ey + cy;
        if (s == 24) q = e;
        gal_flatpush_(F, q);
    }
}

static void gal_flatclose_(gal_flat *F)
{
    // back to the subpath's start; later subpaths join through it
    gal_flatpush_(F, F->start);
}

// SVG path data, in px.
static b32 gal_flatpath_(gal_flat *F, gal_str d)
{
    iz i = 0;
    u8 cmd = 0;
    gal_spt first;
    gal_zero_(&first, (iz)sizeof(first));
    b32 any = 0;
    for (;;) {
        while (i < d.len && (d.data[i] == ' ' || d.data[i] == ',' || d.data[i] == '\t' || d.data[i] == '\n' || d.data[i] == '\r')) i++;
        if (i >= d.len) break;
        u8 ch = (u8)d.data[i];
        if (gal_isalpha_(ch)) { cmd = ch; i++; if (cmd == 'z' || cmd == 'Z') { gal_flatclose_(F); F->cur = F->start; F->hasctl = 0; } continue; }
        if (!cmd || cmd == 'z' || cmd == 'Z') return 0;
        u8 lc = (u8)(cmd | 32);
        b32 rel = cmd == lc;
        i32 want = lc == 'm' || lc == 'l' || lc == 't' ? 2 : lc == 'h' || lc == 'v' ? 1 : lc == 's' || lc == 'q' ? 4 :
                   lc == 'c' ? 6 : lc == 'a' ? 7 : 0;
        if (!want) return 0;
        f64 a[7];
        for (i32 q = 0; q < want; q++) {
            while (i < d.len && (d.data[i] == ' ' || d.data[i] == ',' || d.data[i] == '\t' || d.data[i] == '\n' || d.data[i] == '\r')) i++;
            if (lc == 'a' && (q == 3 || q == 4)) {
                if (i >= d.len || (d.data[i] != '0' && d.data[i] != '1')) return 0;
                a[q] = d.data[i++] - '0';
                continue;
            }
            iz j = i;
            if (j < d.len && (d.data[j] == '-' || d.data[j] == '+')) j++;
            b32 dig = 0;
            while (j < d.len && gal_isdigit_((u8)d.data[j])) { j++; dig = 1; }
            if (j < d.len && d.data[j] == '.') { j++; while (j < d.len && gal_isdigit_((u8)d.data[j])) { j++; dig = 1; } }
            if (!dig) return 0;
            if (j < d.len && (d.data[j] == 'e' || d.data[j] == 'E')) {
                iz k = j + 1;
                if (k < d.len && (d.data[k] == '-' || d.data[k] == '+')) k++;
                if (k < d.len && gal_isdigit_((u8)d.data[k])) { j = k; while (j < d.len && gal_isdigit_((u8)d.data[j])) j++; }
            }
            gal_str ns = {d.data + i, j - i};
            a[q] = gal_pathnum_(ns);
            i = j;
        }
        f64 ox = rel ? F->cur.px[0] : 0, oy = rel ? F->cur.px[1] : 0;
        gal_spt e, c1, c2;
        gal_zero_(&e, (iz)sizeof(e)); gal_zero_(&c1, (iz)sizeof(c1)); gal_zero_(&c2, (iz)sizeof(c2));
        switch (lc) {
        case 'm':
            e.px[0] = ox + a[0]; e.px[1] = oy + a[1];
            if (any) gal_flatpush_(F, first);   // rejoin the first subpath's start
            if (!any) first = e;
            any = 1;
            F->start = e;
            gal_flatpush_(F, e);
            cmd = rel ? 'l' : 'L';
            F->hasctl = 0;
            continue;
        case 'l': e.px[0] = ox + a[0]; e.px[1] = oy + a[1]; gal_flatpush_(F, e); F->hasctl = 0; continue;
        case 'h': e = F->cur; e.px[0] = ox + a[0]; gal_flatpush_(F, e); F->hasctl = 0; continue;
        case 'v': e = F->cur; e.px[1] = oy + a[0]; gal_flatpush_(F, e); F->hasctl = 0; continue;
        case 'c': case 's': case 'q': case 't': {
            i32 k = 0;
            b32 cubic = lc == 'c' || lc == 's';
            if (lc == 'c' || lc == 'q') { c1.px[0] = ox + a[0]; c1.px[1] = oy + a[1]; k = 2; }
            else {
                // the reflection of the last control point, or the current point
                c1 = F->cur;
                if (F->hasctl) for (i32 q = 0; q < 2; q++) c1.px[q] = 2 * F->cur.px[q] - F->ctl.px[q];
            }
            if (lc == 'c') { c2.px[0] = ox + a[2]; c2.px[1] = oy + a[3]; k = 4; }
            if (lc == 's') { c2.px[0] = ox + a[0]; c2.px[1] = oy + a[1]; k = 2; }
            e.px[0] = ox + a[k]; e.px[1] = oy + a[k + 1];
            gal_flatcurve_(F, c1, c2, e, cubic ? 4 : 3);
            F->ctl = cubic ? c2 : c1;
            F->hasctl = 1;
            continue;
        }
        case 'a':
            e.px[0] = ox + a[5]; e.px[1] = oy + a[6];
            gal_flatarc_(F, a[0], a[1], a[2], a[3] != 0, a[4] != 0, e);
            F->hasctl = 0;
            continue;
        }
    }
    if (any) gal_flatpush_(F, first);
    return any && !F->bad;
}

// A <length-percentage> of shape() as px plus percent (relative units at
// 16px: no font is known while parsing).
static b32 gal_pshapelp_(gal_vp *p, f64 *px, f64 *pc)
{
    gal_sval v;
    *px = *pc = 0;
    gal_ctok const *k = gal_vpeek_(p);
    if (k && k->type == GAL_T_NUMBER && k->num == 0) { p->i++; return 1; }
    if (!gal_plp_(p, 0, &v) || v.kind != GAL_V_LEN) return 0;
    if (v.unit == GAL_U_PCT) *pc = v.num;
    else if (v.unit < GAL_U_COUNT && gal_units_[v.unit].rel) *px = v.num * 16;
    else *px = gal_tocanon_(v.num, v.unit, 0);
    return 1;
}

static b32 gal_pshapept_(gal_vp *p, gal_spt *q)
{
    gal_zero_(q, (iz)sizeof(*q));
    return gal_pshapelp_(p, &q->px[0], &q->pc[0]) && gal_pshapelp_(p, &q->px[1], &q->pc[1]);
}

// shape( <fill-rule>? from <position>, <command>#): flattened.
static b32 gal_flatshape_(gal_flat *F, gal_vp *p, u8 *evenodd)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "evenodd") || gal_vident_(k, "nonzero")) { *evenodd = gal_vident_(k, "evenodd"); p->i++; }
    if (!gal_vident_(gal_vpeek_(p), "from")) return 0;
    p->i++;
    gal_spt s;
    if (!gal_pshapept_(p, &s)) return 0;
    F->start = s;
    gal_flatpush_(F, s);
    while (gal_vpeek_(p)) {
        if (!gal_pcomma_(p, 1)) return 0;
        k = gal_vpeek_(p);
        if (!k || k->type != GAL_T_IDENT) return 0;
        p->i++;
        if (gal_vident_(k, "close")) { gal_flatclose_(F); F->cur = F->start; continue; }
        b32 hl = gal_vident_(k, "hline"), vl = gal_vident_(k, "vline");
        b32 mv = gal_vident_(k, "move"), ln = gal_vident_(k, "line"), cu = gal_vident_(k, "curve"),
            sm = gal_vident_(k, "smooth"), ar = gal_vident_(k, "arc");
        if (!(hl || vl || mv || ln || cu || sm || ar)) return 0;
        gal_ctok const *tb = gal_vpeek_(p);
        b32 by = gal_vident_(tb, "by");
        if (!by && !gal_vident_(tb, "to")) return 0;
        p->i++;
        gal_spt e = F->cur, o = F->cur, base;
        gal_zero_(&base, (iz)sizeof(base));
        if (by) base = o;
        if (hl || vl) {
            i32 ax = hl ? 0 : 1;
            f64 px, pc;
            if (!gal_pshapelp_(p, &px, &pc)) return 0;
            e.px[ax] = base.px[ax] + px; e.pc[ax] = base.pc[ax] + pc;
            gal_flatpush_(F, e);
            continue;
        }
        gal_spt d;
        if (!gal_pshapept_(p, &d)) return 0;
        for (i32 a = 0; a < 2; a++) { e.px[a] = base.px[a] + d.px[a]; e.pc[a] = base.pc[a] + d.pc[a]; }
        if (mv) { F->start = e; gal_flatpush_(F, e); continue; }
        if (ln) { gal_flatpush_(F, e); continue; }
        if (cu || sm) {
            gal_spt c1, c2;
            i32 nc = 3;
            if (sm) { c1 = o; if (F->hasctl) for (i32 a = 0; a < 2; a++) { c1.px[a] = 2 * o.px[a] - F->ctl.px[a]; c1.pc[a] = 2 * o.pc[a] - F->ctl.pc[a]; } }
            gal_ctok const *w = gal_vpeek_(p);
            if (gal_vident_(w, "with")) {
                p->i++;
                gal_spt c;
                if (!gal_pshapept_(p, &c)) return 0;
                if (by) for (i32 a = 0; a < 2; a++) { c.px[a] += o.px[a]; c.pc[a] += o.pc[a]; }
                if (sm) { c2 = c; nc = 4; }
                else {
                    c1 = c;
                    if (gal_vdelim_(gal_vpeek_(p), '/')) {
                        p->i++;
                        if (!gal_pshapept_(p, &c2)) return 0;
                        if (by) for (i32 a = 0; a < 2; a++) { c2.px[a] += o.px[a]; c2.pc[a] += o.pc[a]; }
                        nc = 4;
                    } else c2 = e;
                }
            } else if (cu) return 0;
            else c2 = e;
            gal_flatcurve_(F, c1, c2, e, nc);
            F->ctl = nc == 4 ? c2 : c1;
            F->hasctl = 1;
            continue;
        }
        // arc to <pt> of <lp>{1,2} [cw|ccw|large|small|rotate <angle>]*:
        // radii in px (percentages dropped)
        if (!gal_vident_(gal_vpeek_(p), "of")) return 0;
        p->i++;
        f64 rx, ry, pc;
        if (!gal_pshapelp_(p, &rx, &pc)) return 0;
        ry = rx;
        gal_ctok const *z = gal_vpeek_(p);
        if (z && (z->type == GAL_T_DIMENSION || z->type == GAL_T_PERCENTAGE || z->type == GAL_T_NUMBER) && !gal_pshapelp_(p, &ry, &pc)) return 0;
        b32 cw = 0, large = 0;
        f64 rot = 0;
        while ((z = gal_vpeek_(p)) && z->type == GAL_T_IDENT) {
            if (gal_vident_(z, "cw")) cw = 1;
            else if (gal_vident_(z, "large")) large = 1;
            else if (gal_vident_(z, "rotate")) { p->i++; if (!gal_pangle_(p, 1, &rot)) return 0; continue; }
            else if (!gal_vident_(z, "ccw") && !gal_vident_(z, "small")) return 0;
            p->i++;
        }
        gal_flatarc_(F, rx, ry, rot, large, cw, e);
    }
    return !F->bad && F->n >= 3;
}

// The flattened points as polygon coordinates (px, %, or calc() of both).
static gal_sval *gal_flatpts_(gal_flat *F)
{
    gal_sval *v = NEW(F->t, 2 * F->n + 1, gal_sval);
    for (i32 q = 0; q < F->n; q++)
        for (i32 a = 0; a < 2; a++) {
            gal_sval *o = &v[2 * q + a];
            f64 px = F->v[q].px[a], pc = F->v[q].pc[a];
            o->kind = GAL_V_LEN;
            if (pc == 0) { o->unit = GAL_U_PX; o->num = (f32)px; }
            else if (px == 0) { o->unit = GAL_U_PCT; o->num = (f32)pc; }
            else {
                gal_cop *ops = NEW(F->t, 3, gal_cop);
                ops[0].op = GAL_C_LEAF; ops[0].unit = GAL_U_PX; ops[0].v = px;
                ops[1].op = GAL_C_LEAF; ops[1].unit = GAL_U_PCT; ops[1].v = pc;
                ops[2].op = GAL_C_ADD; ops[2].arity = 2;
                gal_calc *c = NEW(F->t, 1, gal_calc);
                c->op = ops;
                c->n = 3;
                c->type = GAL_TY_LENGTH;
                c->haspct = 1;
                o->kind = GAL_V_CALC;
                o->p = c;
            }
        }
    return v;
}

typedef struct {
    u8 kind, box, evenodd, rkind[2];
    gal_sval a[4], radius[4][2], center[2];
    gal_sval *pts; i32 npts;
    gal_str url;
} gal_sclip;

static b32 gal_pclipbox_(gal_vp *p, u8 *box)
{
    static char const *const kw[] = {"border-box", "padding-box", "content-box", "margin-box", "fill-box", "stroke-box", "view-box"};
    gal_ctok const *k = gal_vpeek_(p);
    for (i32 q = 0; q < 7; q++) if (gal_vident_(k, kw[q])) { *box = (u8)q; p->i++; return 1; }
    return 0;
}

// circle and ellipse radii: <lp> | closest-side | farthest-side
static b32 gal_pshaperadius_(gal_vp *p, gal_sval *v, u8 *kind)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "closest-side")) { *kind = GAL_SHAPER_CLOSEST_SIDE; p->i++; return 1; }
    if (gal_vident_(k, "farthest-side")) { *kind = GAL_SHAPER_FARTHEST_SIDE; p->i++; return 1; }
    *kind = GAL_SHAPER_LENGTH;
    return gal_plp_(p, GAL_F_NONNEG, v) && v->kind != GAL_V_KW;
}

static b32 gal_pbasicshape_(gal_vp *p, gal_sclip *c)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || k->type != GAL_T_FUNCTION) return 0;
    gal_str nm = k->s;
    i32 close = k->match, end = p->end;
    p->i++;
    p->end = close;
    b32 ok = 1;
    for (i32 q = 0; q < 2; q++) { c->center[q].kind = GAL_V_LEN; c->center[q].unit = GAL_U_PCT; c->center[q].num = 50; }
    if (gal_strieq_(nm, S("inset"))) {
        c->kind = GAL_CLIP_INSET;
        i32 n = 0;
        while (n < 4 && gal_vpeek_(p) && !gal_vident_(gal_vpeek_(p), "round")) {
            if (!gal_plp_(p, 0, &c->a[n]) || c->a[n].kind == GAL_V_KW) { ok = 0; break; }
            n++;
        }
        if (!n) ok = 0;
        if (ok) {
            if (n == 1) c->a[1] = c->a[0];
            if (n <= 2) c->a[2] = c->a[0];
            if (n <= 3) c->a[3] = c->a[1];
        }
        for (i32 q = 0; q < 4; q++) for (i32 r = 0; r < 2; r++) { c->radius[q][r].kind = GAL_V_LEN; c->radius[q][r].unit = GAL_U_PX; }
        if (ok && gal_vident_(gal_vpeek_(p), "round")) {
            p->i++;
            gal_sval g[2][4];
            i32 ng[2] = {0, 0}, grp = 0;
            while (gal_vpeek_(p) && ok) {
                if (gal_vdelim_(gal_vpeek_(p), '/')) { if (grp || !ng[0]) ok = 0; grp = 1; p->i++; continue; }
                if (ng[grp] == 4 || !gal_plp_(p, GAL_F_NONNEG, &g[grp][ng[grp]]) || g[grp][ng[grp]].kind == GAL_V_KW) ok = 0;
                else ng[grp]++;
            }
            if (!ng[0] || (grp && !ng[1])) ok = 0;
            for (i32 gg = 0; gg < 2 && ok; gg++) {
                i32 kk = ng[gg];
                if (!kk) { for (i32 q = 0; q < 4; q++) g[1][q] = g[0][q]; continue; }
                if (kk == 1) g[gg][1] = g[gg][0];
                if (kk <= 2) g[gg][2] = g[gg][0];
                if (kk <= 3) g[gg][3] = g[gg][1];
            }
            if (ok) for (i32 q = 0; q < 4; q++) { c->radius[q][0] = g[0][q]; c->radius[q][1] = g[1][q]; }
        }
    } else if (gal_strieq_(nm, S("circle")) || gal_strieq_(nm, S("ellipse"))) {
        b32 el = gal_strieq_(nm, S("ellipse"));
        c->kind = el ? GAL_CLIP_ELLIPSE : GAL_CLIP_CIRCLE;
        c->rkind[0] = c->rkind[1] = GAL_SHAPER_CLOSEST_SIDE;
        if (gal_vpeek_(p) && !gal_vident_(gal_vpeek_(p), "at")) {
            ok = gal_pshaperadius_(p, &c->a[0], &c->rkind[0]);
            if (ok && el) ok = gal_pshaperadius_(p, &c->a[1], &c->rkind[1]);
            if (ok && !el && c->a[0].kind == GAL_V_LEN && c->a[0].unit == GAL_U_PCT) ok = 1;
        }
        if (ok && gal_vident_(gal_vpeek_(p), "at")) { p->i++; ok = gal_pposition_(p, c->center); }
    } else if (gal_strieq_(nm, S("path")) || gal_strieq_(nm, S("shape"))) {
        // flattened to a polygon (curves in 16 segments, arcs in 24)
        gal_flat F;
        gal_zero_(&F, (iz)sizeof(F));
        F.t = p->t;
        c->kind = GAL_CLIP_POLYGON;
        if (gal_strieq_(nm, S("path"))) {
            gal_ctok const *f = gal_vpeek_(p);
            if (gal_vident_(f, "evenodd") || gal_vident_(f, "nonzero")) {
                c->evenodd = gal_vident_(f, "evenodd");
                p->i++;
                ok = gal_pcomma_(p, 1);
            }
            f = gal_vpeek_(p);
            ok = ok && f && f->type == GAL_T_STRING;
            if (ok) { p->i++; ok = gal_flatpath_(&F, f->s) && F.n >= 3; }
        } else ok = gal_flatshape_(&F, p, &c->evenodd);
        if (ok) { c->pts = gal_flatpts_(&F); c->npts = F.n; }
    } else if (gal_strieq_(nm, S("polygon"))) {
        c->kind = GAL_CLIP_POLYGON;
        gal_ctok const *f = gal_vpeek_(p);
        if (gal_vident_(f, "evenodd") || gal_vident_(f, "nonzero")) {
            c->evenodd = gal_vident_(f, "evenodd");
            p->i++;
            ok = gal_pcomma_(p, 1);
        }
        gal_sval *v = 0;
        i32 n = 0, cap = 0;
        while (ok) {
            gal_sval x, y;
            if (!gal_plp_(p, 0, &x) || x.kind == GAL_V_KW || !gal_plp_(p, 0, &y) || y.kind == GAL_V_KW) { ok = 0; break; }
            if (n >= 2 * 4096) { ok = 0; break; }
            *PUSH(p->t, v, n, cap) = x;
            *PUSH(p->t, v, n, cap) = y;
            if (!gal_vpeek_(p)) break;
            ok = gal_pcomma_(p, 1);
        }
        c->pts = v;
        c->npts = n / 2;
    } else ok = 0;
    ok = ok && gal_vdone_(p);
    p->end = end;
    p->i = close + 1;
    return ok;
}

// clip-path: none | url() | [<basic-shape> || <geometry-box>]
static b32 gal_pclippath_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    gal_sclip *c = NEW(p->t, 1, gal_sclip);
    gal_sval u;
    if (k && (k->type == GAL_T_URL || gal_isfn_(k, S("url")))) {
        if (!gal_pimage_(p, &u) || u.kind != GAL_V_DATA) return 0;
        c->kind = GAL_CLIP_URL;
        c->url = *(gal_str const *)u.p;
    } else {
        b32 shape = 0, box = 0;
        while (gal_vpeek_(p)) {
            if (!box && gal_pclipbox_(p, &c->box)) { box = 1; continue; }
            if (!shape && gal_pbasicshape_(p, c)) { shape = 1; continue; }
            return 0;
        }
        if (!shape && !box) return 0;
        if (!shape) c->kind = GAL_CLIP_BOX;
    }
    out->kind = GAL_V_DATA;
    out->p = c;
    return 1;
}

// ---- transforms ----

// A transform function as parsed: lengths are kept for computing (em,
// percentages), everything else is numbers (angles in degrees).
enum { GAL_TFP_MATRIX, GAL_TFP_MATRIX3D, GAL_TFP_TRANSLATE, GAL_TFP_SCALE, GAL_TFP_ROTATE, GAL_TFP_ROTATE3D,
       GAL_TFP_SKEW, GAL_TFP_PERSPECTIVE };
typedef struct { u8 fn; gal_sval l[3]; f32 n[16]; } gal_stfn;

// An angle in degrees (a unitless 0 when zerook).
static b32 gal_pangle_(gal_vp *p, b32 zerook, f64 *deg)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k) return 0;
    if (k->type == GAL_T_DIMENSION) {
        i32 u = gal_unitfind2_(p->cx, k->s);
        if (u < 0 || u >= GAL_U_COUNT || gal_units_[u].type != GAL_TY_ANGLE) return 0;
        *deg = gal_tocanon_(k->num, u, 0);
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_NUMBER && k->num == 0 && zerook) { *deg = 0; p->i++; return 1; }
    if (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        gal_calc *c = gal_calcparse_(p, GAL_TY_ANGLE, -1);
        if (!c) return 0;
        *deg = gal_calceval_(c, 0, 0);
        return 1;
    }
    return 0;
}

// A number or a percentage (scale), as a number.
static b32 gal_pnumpct_(gal_vp *p, f64 *v)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (k && k->type == GAL_T_PERCENTAGE) { *v = k->num / 100; p->i++; return 1; }
    return gal_pnum_(p, 0, 0, v);
}

static b32 gal_ptfn_(gal_vp *p, gal_stfn *f)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || k->type != GAL_T_FUNCTION) return 0;
    gal_zero_(f, (iz)sizeof(*f));
    gal_str nm = k->s;
    i32 close = k->match, end = p->end;
    p->i++;
    p->end = close;
    b32 ok = 1;
    f64 v[16];
    i32 n = 0;
#define NM_(z) gal_strieq_(nm, S(z))
    if (NM_("matrix") || NM_("matrix3d")) {
        i32 want = NM_("matrix") ? 6 : 16;
        for (; n < want && ok; n++) ok = gal_pcomma_(p, n) && gal_pnum_(p, 0, 0, &v[n]);
        f->fn = want == 6 ? GAL_TFP_MATRIX : GAL_TFP_MATRIX3D;
        for (i32 q = 0; q < n; q++) f->n[q] = (f32)v[q];
    } else if (NM_("translate") || NM_("translatex") || NM_("translatey") || NM_("translatez") || NM_("translate3d")) {
        f->fn = GAL_TFP_TRANSLATE;
        for (i32 q = 0; q < 3; q++) { f->l[q].kind = GAL_V_LEN; f->l[q].unit = GAL_U_PX; }
        if (NM_("translatez")) ok = gal_plp_(p, GAL_F_NOPCT, &f->l[2]);
        else if (NM_("translatey")) ok = gal_plp_(p, 0, &f->l[1]);
        else {
            ok = gal_plp_(p, 0, &f->l[0]);
            if (ok && NM_("translate3d")) ok = gal_pcomma_(p, 1) && gal_plp_(p, 0, &f->l[1]) && gal_pcomma_(p, 1) && gal_plp_(p, GAL_F_NOPCT, &f->l[2]);
            else if (ok && NM_("translate") && gal_vpeek_(p)) ok = gal_pcomma_(p, 1) && gal_plp_(p, 0, &f->l[1]);
        }
    } else if (NM_("scale") || NM_("scalex") || NM_("scaley") || NM_("scalez") || NM_("scale3d")) {
        f->fn = GAL_TFP_SCALE;
        f->n[0] = f->n[1] = f->n[2] = 1;
        if (NM_("scale3d")) { for (; n < 3 && ok; n++) ok = gal_pcomma_(p, n) && gal_pnumpct_(p, &v[n]); if (ok) for (i32 q = 0; q < 3; q++) f->n[q] = (f32)v[q]; }
        else if (NM_("scale")) {
            ok = gal_pnumpct_(p, &v[0]);
            v[1] = v[0];
            if (ok && gal_vpeek_(p)) ok = gal_pcomma_(p, 1) && gal_pnumpct_(p, &v[1]);
            f->n[0] = (f32)v[0]; f->n[1] = (f32)v[1];
        } else {
            ok = gal_pnumpct_(p, &v[0]);
            f->n[NM_("scalex") ? 0 : NM_("scaley") ? 1 : 2] = (f32)v[0];
        }
    } else if (NM_("rotate") || NM_("rotatez") || NM_("rotatex") || NM_("rotatey")) {
        f->fn = GAL_TFP_ROTATE3D;
        ok = gal_pangle_(p, 1, &v[0]);
        f->n[NM_("rotatex") ? 0 : NM_("rotatey") ? 1 : 2] = 1;
        f->n[3] = (f32)v[0];
    } else if (NM_("rotate3d")) {
        f->fn = GAL_TFP_ROTATE3D;
        for (; n < 3 && ok; n++) ok = gal_pcomma_(p, n) && gal_pnum_(p, 0, 0, &v[n]);
        ok = ok && gal_pcomma_(p, 1) && gal_pangle_(p, 1, &v[3]);
        if (ok) for (i32 q = 0; q < 4; q++) f->n[q] = (f32)v[q];
    } else if (NM_("skew") || NM_("skewx") || NM_("skewy")) {
        f->fn = GAL_TFP_SKEW;
        ok = gal_pangle_(p, 1, &v[0]);
        v[1] = 0;
        if (ok && NM_("skew") && gal_vpeek_(p)) ok = gal_pcomma_(p, 1) && gal_pangle_(p, 1, &v[1]);
        if (NM_("skewy")) { v[1] = v[0]; v[0] = 0; }
        f->n[0] = (f32)v[0]; f->n[1] = (f32)v[1];
    } else if (NM_("perspective")) {
        f->fn = GAL_TFP_PERSPECTIVE;
        gal_ctok const *a = gal_vpeek_(p);
        if (gal_vident_(a, "none")) { p->i++; f->l[0].kind = GAL_V_KW; }
        else ok = gal_plp_(p, GAL_F_NOPCT | GAL_F_NONNEG, &f->l[0]);
    } else ok = 0;
#undef NM_
    ok = ok && gal_vdone_(p);
    p->end = end;
    p->i = close + 1;
    return ok;
}

// ---- filters ----

// A filter function as parsed: blur keeps its length (em), drop-shadow
// its shadow; amounts and angles are numbers.
typedef struct { u8 kind; f32 v; gal_sval len; gal_sshadow sh; gal_str url; } gal_sfilter;

// filter, backdrop-filter: none | [<filter-function> | <url>]+
static b32 gal_pfilter_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    gal_sfilter *v = 0;
    i32 n = 0, cap = 0;
    while ((k = gal_vpeek_(p))) {
        if (n >= 64) return 0;   // a sanity bound
        gal_sfilter f;
        gal_zero_(&f, (iz)sizeof(f));
        if (k->type == GAL_T_URL || gal_isfn_(k, S("url"))) {
            gal_sval u;
            if (!gal_pimage_(p, &u) || u.kind != GAL_V_DATA) return 0;
            f.kind = GAL_FILTER_URL;
            f.url = *(gal_str const *)u.p;
        } else if (k->type == GAL_T_FUNCTION) {
            gal_str nm = k->s;
            i32 close = k->match, end = p->end;
            p->i++;
            p->end = close;
            b32 ok = 1, any = gal_vpeek_(p) != 0;
#define NM_(z) gal_strieq_(nm, S(z))
            if (NM_("blur")) {
                f.kind = GAL_FILTER_BLUR;
                f.len.kind = GAL_V_LEN;
                f.len.unit = GAL_U_PX;
                if (any) ok = gal_plp_(p, GAL_F_NOPCT | GAL_F_NONNEG, &f.len);
            } else if (NM_("hue-rotate")) {
                f64 d = 0;
                f.kind = GAL_FILTER_HUE_ROTATE;
                if (any) ok = gal_pangle_(p, 1, &d);
                f.v = (f32)d;
            } else if (NM_("drop-shadow")) {
                f.kind = GAL_FILTER_DROP_SHADOW;
                ok = gal_pshadow1_(p, &f.sh, 0);
            } else {
                i32 q = NM_("brightness") ? GAL_FILTER_BRIGHTNESS : NM_("contrast") ? GAL_FILTER_CONTRAST :
                        NM_("grayscale") ? GAL_FILTER_GRAYSCALE : NM_("invert") ? GAL_FILTER_INVERT :
                        NM_("opacity") ? GAL_FILTER_OPACITY : NM_("saturate") ? GAL_FILTER_SATURATE :
                        NM_("sepia") ? GAL_FILTER_SEPIA : -1;
                if (q < 0) ok = 0;
                else {
                    f64 a = 1;
                    f.kind = (u8)q;
                    if (any) ok = gal_pnumpct_(p, &a) && a >= 0;
                    f.v = (f32)a;
                }
            }
#undef NM_
            ok = ok && gal_vdone_(p);
            p->end = end;
            p->i = close + 1;
            if (!ok) return 0;
        } else return 0;
        *PUSH(p->t, v, n, cap) = f;
    }
    if (!n) return 0;
    out->kind = GAL_V_DATA;
    out->p = v;
    out->num = (f32)n;
    return 1;
}

// transform: none | <transform-function>+
static b32 gal_ptransform_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    gal_stfn *v = 0;
    i32 n = 0, cap = 0;
    while (gal_vpeek_(p)) {
        if (n >= 256) return 0;   // a sanity bound
        gal_stfn f;
        if (!gal_ptfn_(p, &f)) return 0;
        *PUSH(p->t, v, n, cap) = f;
    }
    if (!n) return 0;
    out->kind = GAL_V_DATA;
    out->p = v;
    out->num = (f32)n;
    return 1;
}

// transform-origin: a position (one or two values, keywords or
// lengths) and an optional z length.
static b32 gal_ptorigin_(gal_vp *p, gal_sval *out)
{
    gal_sval *v = NEW(p->t, 3, gal_sval);
    for (i32 q = 0; q < 3; q++) { v[q].kind = GAL_V_LEN; v[q].unit = GAL_U_PCT; v[q].num = 50; }
    v[2].unit = GAL_U_PX; v[2].num = 0;
    // keywords and lengths, x then y, or y keyword first
    i32 nv = 0;
    b32 sawx = 0, sawy = 0;
    gal_sval xy[2];
    i32 axis[2] = {-1, -1};
    while (nv < 2) {
        gal_ctok const *k = gal_vpeek_(p);
        if (!k) break;
        gal_sval s;
        gal_zero_(&s, (iz)sizeof(s));
        s.kind = GAL_V_LEN;
        s.unit = GAL_U_PCT;
        i32 ax = -1;   // 0 x only, 1 y only, 2 either
        if (gal_vident_(k, "left")) { s.num = 0; ax = 0; }
        else if (gal_vident_(k, "right")) { s.num = 100; ax = 0; }
        else if (gal_vident_(k, "top")) { s.num = 0; ax = 1; }
        else if (gal_vident_(k, "bottom")) { s.num = 100; ax = 1; }
        else if (gal_vident_(k, "center")) { s.num = 50; ax = 2; }
        if (ax >= 0) p->i++;
        else if (gal_plp_(p, 0, &s)) ax = 3;   // a length: by position
        else break;
        xy[nv] = s;
        axis[nv] = ax;
        nv++;
    }
    if (!nv) return 0;
    if (nv == 1) {
        if (axis[0] == 1) { v[1] = xy[0]; sawy = 1; }
        else { v[0] = xy[0]; sawx = 1; }
    } else {
        b32 swap = axis[0] == 1 || axis[1] == 0;
        if (swap && (axis[0] == 3 || axis[1] == 3 || axis[0] == 0 || axis[1] == 1)) return 0;   // "10px top", "left right"
        if (!swap && (axis[0] == 1 || axis[1] == 0)) return 0;
        v[0] = swap ? xy[1] : xy[0];
        v[1] = swap ? xy[0] : xy[1];
        sawx = sawy = 1;
        gal_sval z;
        if (gal_vpeek_(p) && gal_plp_(p, GAL_F_NOPCT, &z)) v[2] = z;
    }
    (void)sawx; (void)sawy;
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_DATA;
    out->p = v;
    return 1;
}

// translate: none | <lp> [<lp> <length>?]?
static b32 gal_ptranslate_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(gal_vpeek_(p), "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    gal_sval *v = NEW(p->t, 3, gal_sval);
    for (i32 q = 0; q < 3; q++) { v[q].kind = GAL_V_LEN; v[q].unit = GAL_U_PX; }
    if (!gal_plp_(p, 0, &v[0])) return 0;
    if (gal_vpeek_(p) && !gal_plp_(p, 0, &v[1])) return 0;
    if (gal_vpeek_(p) && !gal_plp_(p, GAL_F_NOPCT, &v[2])) return 0;
    out->kind = GAL_V_DATA;
    out->p = v;
    return 1;
}

// rotate: none | <angle> | [x | y | z | <number>{3}] && <angle>
static b32 gal_protate_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(gal_vpeek_(p), "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    f32 *v = NEW(p->t, 4, f32);
    v[2] = 1;
    f64 a = 0, n3[3];
    b32 hasa = 0, hasaxis = 0;
    for (i32 round = 0; round < 2; round++) {
        gal_ctok const *k = gal_vpeek_(p);
        if (!k) break;
        if (!hasa && gal_pangle_(p, 0, &a)) { hasa = 1; continue; }
        if (hasaxis) return 0;
        if (gal_vident_(k, "x")) { v[0] = 1; v[1] = v[2] = 0; p->i++; }
        else if (gal_vident_(k, "y")) { v[1] = 1; v[0] = v[2] = 0; p->i++; }
        else if (gal_vident_(k, "z")) { p->i++; }
        else {
            for (i32 q = 0; q < 3; q++) if (!gal_pnum_(p, 0, 0, &n3[q])) return 0;
            for (i32 q = 0; q < 3; q++) v[q] = (f32)n3[q];
        }
        hasaxis = 1;
    }
    if (!hasa) return 0;
    v[3] = (f32)a;
    out->kind = GAL_V_DATA;
    out->p = v;
    return 1;
}

// scale: none | [<number> | <percentage>]{1,3}
static b32 gal_pscale_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(gal_vpeek_(p), "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    f32 *v = NEW(p->t, 3, f32);
    f64 a[3];
    i32 n = 0;
    while (n < 3 && gal_vpeek_(p) && gal_pnumpct_(p, &a[n])) n++;
    if (!n) return 0;
    v[0] = (f32)a[0];
    v[1] = (f32)(n > 1 ? a[1] : a[0]);
    v[2] = (f32)(n > 2 ? a[2] : 1);
    out->kind = GAL_V_DATA;
    out->p = v;
    return 1;
}

// Parse a longhand's value from the parser's tokens; 1 if it is valid
// and uses all of them.
static b32 gal_pvalue_(gal_vp *p, i32 prop, gal_sval *out)
{
    gal_propdef const *d = &gal_props_[prop];
    b32 ok = 0;
    gal_zero_(out, (iz)sizeof(*out));
    switch (d->type) {
    case GAL_PT_KW: {
        i32 kw;
        ok = gal_vkwset_(p, d->arg, &kw);
        if (ok && d->arg == GAL_KS_VALIGN && kw == GAL_VALIGN_LENGTH) ok = 0;
        // keywords valid only in some uses
        if (ok && prop == GAL_P_OVERFLOW_WRAP && kw > GAL_OVERFLOWWRAP_ANYWHERE) ok = 0;
        out->kind = GAL_V_KW;
        out->kw = (u16)(ok ? kw : 0);
        break;
    }
    case GAL_PT_DISPLAY: ok = gal_pdisplay_(p, p->cx, out); break;
    case GAL_PT_LP: ok = gal_plp_(p, d->arg, out); break;
    case GAL_PT_BWIDTH: ok = gal_pbwidth_(p, out); break;
    case GAL_PT_COLOR: ok = gal_pcolor_(p, out); break;
    case GAL_PT_NUM: {
        f64 v;
        ok = gal_pnum_(p, 1, 0, &v);
        out->kind = GAL_V_NUM;
        out->num = (f32)v;
        break;
    }
    case GAL_PT_INT: {
        f64 v;
        ok = gal_pnum_(p, 0, 1, &v);
        out->kind = GAL_V_NUM;
        out->num = (f32)v;
        break;
    }
    case GAL_PT_CLAMP: {
        gal_ctok const *k = gal_vpeek_(p);
        f64 v = 0;
        if (gal_vident_(k, "none")) { p->i++; ok = 1; }
        else ok = gal_pnum_(p, 0, 1, &v) && v >= 1;
        out->kind = GAL_V_NUM;
        out->num = (f32)v;
        break;
    }
    case GAL_PT_COLCOUNT: {
        gal_ctok const *k = gal_vpeek_(p);
        if (gal_vident_(k, "auto")) { out->kind = GAL_V_KW; out->kw = GAL_L_AUTO; p->i++; ok = 1; break; }
        f64 v;
        ok = gal_pnum_(p, 0, 1, &v) && v >= 1;
        out->kind = GAL_V_NUM;
        out->num = (f32)v;
        break;
    }
    case GAL_PT_ZINDEX: {
        gal_ctok const *k = gal_vpeek_(p);
        if (gal_vident_(k, "auto")) { out->kind = GAL_V_KW; out->kw = GAL_L_AUTO; p->i++; ok = 1; }
        else {
            f64 v;
            ok = gal_pnum_(p, 0, 1, &v);
            out->kind = GAL_V_NUM;
            out->num = (f32)v;
        }
        break;
    }
    case GAL_PT_OPACITY: {
        gal_ctok const *k = gal_vpeek_(p);
        f64 v = 0;
        if (k && k->type == GAL_T_PERCENTAGE) { v = k->num / 100; p->i++; ok = 1; }
        else if (k && k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
            gal_calc *c = gal_calcparse_(p, GAL_TY_N, GAL_TY_N);
            ok = c != 0;
            if (ok) v = gal_calceval_(c, 0, 0);
        } else ok = gal_pnum_(p, 0, 0, &v);
        out->kind = GAL_V_NUM;
        out->num = (f32)v;
        break;
    }
    case GAL_PT_ASPECT: ok = gal_paspect_(p, out); break;
    case GAL_PT_FFAMILY: ok = gal_pfamily_(p, out); break;
    case GAL_PT_FSIZE: ok = gal_pfsize_(p, out); break;
    case GAL_PT_FWEIGHT: ok = gal_pfweight_(p, out); break;
    case GAL_PT_FSTYLE: ok = gal_pfstyle_(p, out); break;
    case GAL_PT_FSTRETCH: ok = gal_pfstretch_(p, out); break;
    case GAL_PT_LHEIGHT: ok = gal_plheight_(p, out); break;
    case GAL_PT_VALIGN: ok = gal_pvalign_(p, out); break;
    case GAL_PT_SPACING: ok = gal_pspacing_(p, out); break;
    case GAL_PT_TABSIZE: ok = gal_ptabsize_(p, out); break;
    case GAL_PT_LISTTYPE: ok = gal_plisttype_(p, out); break;
    case GAL_PT_IMAGE: ok = gal_pimage_(p, out); break;
    case GAL_PT_CONTENT: ok = gal_pcontent_(p, out); break;
    case GAL_PT_COUNTERS: ok = gal_pcounters_(p, d->arg, out); break;
    case GAL_PT_QUOTES: ok = gal_pquotes_(p, out); break;
    case GAL_PT_ALIGN: ok = gal_palign_(p, d->arg, out); break;
    case GAL_PT_TRACKS: ok = gal_ptracks_(p, d->arg, out); break;
    case GAL_PT_AREAS: ok = gal_pareas_(p, out); break;
    case GAL_PT_GRIDFLOW: ok = gal_pgridflow_(p, out); break;
    case GAL_PT_GRIDLINE: ok = gal_pgridline_(p, out); break;
    case GAL_PT_BSPACING: ok = gal_pbspacing_(p, out); break;
    case GAL_PT_RADIUS: ok = gal_pradius_(p, out); break;
    case GAL_PT_PXLEN: ok = gal_plp_(p, GAL_F_NOPCT, out) && out->kind != GAL_V_KW; break;
    case GAL_PT_CURSOR: ok = gal_pcursor_(p, out); break;
    case GAL_PT_IMAGES: ok = gal_plist_(p, (iz)sizeof(gal_simage), gal_pimageitem_, 0, out); break;
    case GAL_PT_BGPOS: ok = gal_plist_(p, 2 * (iz)sizeof(gal_sval), gal_pposition1_, 0, out); break;
    case GAL_PT_BGSIZE: ok = gal_plist_(p, (iz)sizeof(gal_sbgsize), gal_pbgsize1_, 0, out); break;
    case GAL_PT_BGREPEAT: ok = gal_plist_(p, 2, gal_pbgrepeat1_, 0, out); break;
    case GAL_PT_KWLIST: ok = gal_plist_(p, 1, gal_pkwitem_, d->arg, out); break;
    case GAL_PT_SHADOW: {
        gal_ctok const *k = gal_vpeek_(p);
        if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; p->i++; ok = 1; break; }
        ok = gal_plist_(p, (iz)sizeof(gal_sshadow), gal_pshadow1_, d->arg, out);
        break;
    }
    case GAL_PT_DECOLINE: ok = gal_pdecoline_(p, out); break;
    case GAL_PT_TRANSFORM: ok = gal_ptransform_(p, out); break;
    case GAL_PT_TORIGIN: ok = gal_ptorigin_(p, out); break;
    case GAL_PT_CLIPRECT: {
        // auto | rect(<top>, <right>, <bottom>, <left>) (commas optional;
        // each a length or auto)
        gal_ctok const *k = gal_vpeek_(p);
        if (gal_vident_(k, "auto")) { p->i++; out->kind = GAL_V_KW; ok = 1; break; }
        if (!gal_isfn_(k, S("rect"))) break;
        gal_vp q = gal_vsub_(p, k);
        gal_sval *v = NEW(p->t, 4, gal_sval);
        ok = 1;
        for (i32 r = 0; r < 4 && ok; r++) {
            if (r && gal_vpeek_(&q) && gal_vpeek_(&q)->type == GAL_T_COMMA) q.i++;
            gal_ctok const *z = gal_vpeek_(&q);
            if (gal_vident_(z, "auto")) { q.i++; v[r].kind = GAL_V_KW; continue; }
            ok = gal_plp_(&q, GAL_F_NOPCT, &v[r]) && v[r].kind != GAL_V_KW;
        }
        ok = ok && gal_vdone_(&q);
        p->i = k->match + 1;
        out->kind = GAL_V_DATA;
        out->p = v;
        break;
    }
    case GAL_PT_POSITION: {
        gal_sval *xy = NEW(p->t, 2, gal_sval);
        ok = gal_pposition_(p, xy);
        out->kind = GAL_V_DATA;
        out->p = xy;
        break;
    }
    case GAL_PT_TRANSLATE: ok = gal_ptranslate_(p, out); break;
    case GAL_PT_ROTATE: ok = gal_protate_(p, out); break;
    case GAL_PT_SCALE: ok = gal_pscale_(p, out); break;
    case GAL_PT_CLIPPATH: ok = gal_pclippath_(p, out); break;
    case GAL_PT_FILTER: ok = gal_pfilter_(p, out); break;
    case GAL_PT_NAMELIST: ok = gal_pnames_(p, out); break;
    case GAL_PT_CONTAIN: ok = gal_pcontain_(p, out); break;
    case GAL_PT_PAINT: ok = gal_ppaint_(p, out); break;
    case GAL_PT_DASH: ok = gal_pdash_(p, out); break;
    case GAL_PT_SVGLEN: {
        gal_ctok const *k = gal_vpeek_(p);
        if (k && k->type == GAL_T_NUMBER) {
            if ((d->arg & GAL_F_NONNEG) && k->num < 0) break;
            out->kind = GAL_V_LEN;
            out->unit = GAL_U_PX;
            out->num = (f32)k->num;
            p->i++;
            ok = 1;
        } else ok = gal_plp_(p, (u32)d->arg, out) && out->kind != GAL_V_KW;
        break;
    }
    case GAL_PT_STRLIST: ok = gal_plist_(p, (iz)sizeof(gal_str), gal_panimname1_, 0, out); break;
    case GAL_PT_TIMELIST: ok = gal_plist_(p, (iz)sizeof(f32), gal_ptime1_, d->arg, out); break;
    case GAL_PT_ITERLIST: ok = gal_plist_(p, (iz)sizeof(f32), gal_piter1_, 0, out); break;
    }
    return ok && gal_vdone_(p);
}

// ---- shorthands ----

// The longhands a shorthand sets, in order; returns the count.
static i32 gal_shlong_(i32 sh, i32 *out)
{
    static i16 const trbl[][4] = {
        {GAL_P_MARGIN_TOP, GAL_P_MARGIN_RIGHT, GAL_P_MARGIN_BOTTOM, GAL_P_MARGIN_LEFT},
        {GAL_P_PADDING_TOP, GAL_P_PADDING_RIGHT, GAL_P_PADDING_BOTTOM, GAL_P_PADDING_LEFT},
        {GAL_P_TOP, GAL_P_RIGHT, GAL_P_BOTTOM, GAL_P_LEFT},
        {GAL_P_BORDER_TOP_WIDTH, GAL_P_BORDER_RIGHT_WIDTH, GAL_P_BORDER_BOTTOM_WIDTH, GAL_P_BORDER_LEFT_WIDTH},
        {GAL_P_BORDER_TOP_STYLE, GAL_P_BORDER_RIGHT_STYLE, GAL_P_BORDER_BOTTOM_STYLE, GAL_P_BORDER_LEFT_STYLE},
        {GAL_P_BORDER_TOP_COLOR, GAL_P_BORDER_RIGHT_COLOR, GAL_P_BORDER_BOTTOM_COLOR, GAL_P_BORDER_LEFT_COLOR},
        {GAL_P_BORDER_TOP_LEFT_RADIUS, GAL_P_BORDER_TOP_RIGHT_RADIUS, GAL_P_BORDER_BOTTOM_RIGHT_RADIUS, GAL_P_BORDER_BOTTOM_LEFT_RADIUS},
    };
    i32 n = 0;
#define L4_(k) for (i32 q = 0; q < 4; q++) out[n++] = trbl[k][q]
#define SIDE_(s) out[n++] = trbl[3][s]; out[n++] = trbl[4][s]; out[n++] = trbl[5][s]
    switch (sh) {
    case GAL_SH_MARGIN: L4_(0); break;
    case GAL_SH_PADDING: L4_(1); break;
    case GAL_SH_INSET: L4_(2); break;
    case GAL_SH_BORDER_WIDTH: L4_(3); break;
    case GAL_SH_BORDER_STYLE: L4_(4); break;
    case GAL_SH_BORDER_COLOR: L4_(5); break;
    case GAL_SH_BORDER_RADIUS: L4_(6); break;
    case GAL_SH_BORDER: for (i32 s = 0; s < 4; s++) { SIDE_(s); } break;
    case GAL_SH_BORDER_TOP: SIDE_(0); break;
    case GAL_SH_BORDER_RIGHT: SIDE_(1); break;
    case GAL_SH_BORDER_BOTTOM: SIDE_(2); break;
    case GAL_SH_BORDER_LEFT: SIDE_(3); break;
    case GAL_SH_BORDER_BLOCK: SIDE_(0); SIDE_(2); break;
    case GAL_SH_BORDER_INLINE: SIDE_(3); SIDE_(1); break;
    case GAL_SH_MARGIN_BLOCK: out[n++] = GAL_P_MARGIN_TOP; out[n++] = GAL_P_MARGIN_BOTTOM; break;
    case GAL_SH_MARGIN_INLINE: out[n++] = GAL_P_MARGIN_LEFT; out[n++] = GAL_P_MARGIN_RIGHT; break;
    case GAL_SH_PADDING_BLOCK: out[n++] = GAL_P_PADDING_TOP; out[n++] = GAL_P_PADDING_BOTTOM; break;
    case GAL_SH_PADDING_INLINE: out[n++] = GAL_P_PADDING_LEFT; out[n++] = GAL_P_PADDING_RIGHT; break;
    case GAL_SH_INSET_BLOCK: out[n++] = GAL_P_TOP; out[n++] = GAL_P_BOTTOM; break;
    case GAL_SH_INSET_INLINE: out[n++] = GAL_P_LEFT; out[n++] = GAL_P_RIGHT; break;
    case GAL_SH_OVERFLOW: out[n++] = GAL_P_OVERFLOW_X; out[n++] = GAL_P_OVERFLOW_Y; break;
    case GAL_SH_FLEX: out[n++] = GAL_P_FLEX_GROW; out[n++] = GAL_P_FLEX_SHRINK; out[n++] = GAL_P_FLEX_BASIS; break;
    case GAL_SH_FLEX_FLOW: out[n++] = GAL_P_FLEX_DIRECTION; out[n++] = GAL_P_FLEX_WRAP; break;
    case GAL_SH_GAP: case GAL_SH_GRID_GAP: out[n++] = GAL_P_ROW_GAP; out[n++] = GAL_P_COLUMN_GAP; break;
    case GAL_SH_GRID_ROW_GAP: out[n++] = GAL_P_ROW_GAP; break;
    case GAL_SH_GRID_COLUMN_GAP: out[n++] = GAL_P_COLUMN_GAP; break;
    case GAL_SH_GRID_ROW: out[n++] = GAL_P_GRID_ROW_START; out[n++] = GAL_P_GRID_ROW_END; break;
    case GAL_SH_GRID_COLUMN: out[n++] = GAL_P_GRID_COLUMN_START; out[n++] = GAL_P_GRID_COLUMN_END; break;
    case GAL_SH_GRID_AREA: out[n++] = GAL_P_GRID_ROW_START; out[n++] = GAL_P_GRID_COLUMN_START;
                           out[n++] = GAL_P_GRID_ROW_END; out[n++] = GAL_P_GRID_COLUMN_END; break;
    case GAL_SH_GRID_TEMPLATE: out[n++] = GAL_P_GRID_TEMPLATE_ROWS; out[n++] = GAL_P_GRID_TEMPLATE_COLUMNS;
                               out[n++] = GAL_P_GRID_TEMPLATE_AREAS; break;
    case GAL_SH_GRID: out[n++] = GAL_P_GRID_TEMPLATE_ROWS; out[n++] = GAL_P_GRID_TEMPLATE_COLUMNS;
                      out[n++] = GAL_P_GRID_TEMPLATE_AREAS; out[n++] = GAL_P_GRID_AUTO_ROWS;
                      out[n++] = GAL_P_GRID_AUTO_COLUMNS; out[n++] = GAL_P_GRID_AUTO_FLOW; break;
    case GAL_SH_PLACE_ITEMS: out[n++] = GAL_P_ALIGN_ITEMS; out[n++] = GAL_P_JUSTIFY_ITEMS; break;
    case GAL_SH_PLACE_CONTENT: out[n++] = GAL_P_ALIGN_CONTENT; out[n++] = GAL_P_JUSTIFY_CONTENT; break;
    case GAL_SH_PLACE_SELF: out[n++] = GAL_P_ALIGN_SELF; out[n++] = GAL_P_JUSTIFY_SELF; break;
    case GAL_SH_FONT: out[n++] = GAL_P_FONT_STYLE; out[n++] = GAL_P_FONT_WEIGHT; out[n++] = GAL_P_FONT_STRETCH;
                      out[n++] = GAL_P_FONT_SIZE; out[n++] = GAL_P_LINE_HEIGHT; out[n++] = GAL_P_FONT_FAMILY;
                      out[n++] = GAL_P_FONT_VARIANT_CAPS; break;
    case GAL_SH_FONT_VARIANT: out[n++] = GAL_P_FONT_VARIANT_CAPS; break;
    case GAL_SH_LIST_STYLE: out[n++] = GAL_P_LIST_STYLE_TYPE; out[n++] = GAL_P_LIST_STYLE_POSITION;
                            out[n++] = GAL_P_LIST_STYLE_IMAGE; break;
    case GAL_SH_WHITE_SPACE: out[n++] = GAL_P_WHITE_SPACE_COLLAPSE; out[n++] = GAL_P_TEXT_WRAP_MODE; break;
    case GAL_SH_TEXT_WRAP: out[n++] = GAL_P_TEXT_WRAP_MODE; break;
    case GAL_SH_BACKGROUND: out[n++] = GAL_P_BACKGROUND_COLOR; out[n++] = GAL_P_BACKGROUND_IMAGE;
                            out[n++] = GAL_P_BACKGROUND_POSITION; out[n++] = GAL_P_BACKGROUND_SIZE;
                            out[n++] = GAL_P_BACKGROUND_REPEAT; out[n++] = GAL_P_BACKGROUND_ORIGIN;
                            out[n++] = GAL_P_BACKGROUND_CLIP; out[n++] = GAL_P_BACKGROUND_ATTACHMENT; break;
    case GAL_SH_MASK: case GAL_SH_WEBKIT_MASK:
                            out[n++] = GAL_P_MASK_IMAGE; out[n++] = GAL_P_MASK_POSITION; out[n++] = GAL_P_MASK_SIZE;
                            out[n++] = GAL_P_MASK_REPEAT; out[n++] = GAL_P_MASK_ORIGIN; out[n++] = GAL_P_MASK_CLIP; break;
    case GAL_SH_CONTAINER: out[n++] = GAL_P_CONTAINER_NAME; out[n++] = GAL_P_CONTAINER_TYPE; break;
    case GAL_SH_ANIMATION: case GAL_SH_WEBKIT_ANIMATION:
        out[n++] = GAL_P_ANIMATION_NAME; out[n++] = GAL_P_ANIMATION_DURATION; out[n++] = GAL_P_ANIMATION_DELAY;
        out[n++] = GAL_P_ANIMATION_ITERATION_COUNT; out[n++] = GAL_P_ANIMATION_DIRECTION; out[n++] = GAL_P_ANIMATION_FILL_MODE;
        break;
    case GAL_SH_COLUMNS: case GAL_SH_WEBKIT_COLUMNS: out[n++] = GAL_P_COLUMN_COUNT; out[n++] = GAL_P_COLUMN_WIDTH; break;
    case GAL_SH_COLUMN_RULE: case GAL_SH_WEBKIT_COLUMN_RULE:
        out[n++] = GAL_P_COLUMN_RULE_WIDTH; out[n++] = GAL_P_COLUMN_RULE_STYLE; out[n++] = GAL_P_COLUMN_RULE_COLOR; break;
    case GAL_SH_OUTLINE: out[n++] = GAL_P_OUTLINE_WIDTH; out[n++] = GAL_P_OUTLINE_STYLE; out[n++] = GAL_P_OUTLINE_COLOR; break;
    case GAL_SH_TEXT_DECORATION: out[n++] = GAL_P_TEXT_DECORATION_LINE; out[n++] = GAL_P_TEXT_DECORATION_STYLE;
                                 out[n++] = GAL_P_TEXT_DECORATION_COLOR; out[n++] = GAL_P_TEXT_DECORATION_THICKNESS; break;
    }
#undef L4_
#undef SIDE_
    return n;
}

typedef struct { gal_decl *v; i32 n, cap; } gal_declv;

static void gal_dpush_(gal_t *t, gal_declv *o, i32 prop, b32 imp, gal_sval v)
{
    gal_decl *d = PUSH(t, o->v, o->n, o->cap);
    d->prop = (u16)prop;
    d->imp = (u8)imp;
    d->v = v;
}

static b32 gal_pvalue_part_(gal_vp *p, i32 prop, gal_sval *out);

// 1 to 4 values in top, right, bottom, left order.
static b32 gal_p4_(gal_vp *p, i32 sh, b32 imp, gal_declv *o)
{
    i32 lh[4];
    gal_shlong_(sh, lh);
    gal_sval v[4];
    i32 n = 0;
    while (!gal_vdone_(p)) {
        if (n == 4 || !gal_pvalue_part_(p, lh[n], &v[n])) return 0;
        n++;
    }
    if (!n) return 0;
    if (n == 1) v[1] = v[0];
    if (n <= 2) v[2] = v[0];
    if (n <= 3) v[3] = v[1];
    for (i32 q = 0; q < 4; q++) gal_dpush_(p->t, o, lh[q], imp, v[q]);
    return 1;
}

// One component of a longhand's value, not necessarily the whole input.
static b32 gal_pvalue_part_(gal_vp *p, i32 prop, gal_sval *out)
{
    // parse with the input cut at the end of one component value run:
    // the value parsers stop at what they do not understand, so try the
    // parser and accept wherever it stops
    i32 end = p->end, save = p->i;
    gal_propdef const *d = &gal_props_[prop];
    b32 ok = 0;
    gal_zero_(out, (iz)sizeof(*out));
    switch (d->type) {
    case GAL_PT_KW: {
        i32 kw;
        ok = gal_vkwset_(p, d->arg, &kw);
        out->kind = GAL_V_KW;
        out->kw = (u16)(ok ? kw : 0);
        break;
    }
    case GAL_PT_LP: ok = gal_plp_(p, d->arg, out); break;
    case GAL_PT_BWIDTH: ok = gal_pbwidth_(p, out); break;
    case GAL_PT_COLOR: ok = gal_pcolor_(p, out); break;
    case GAL_PT_ALIGN: ok = gal_palign_(p, d->arg, out); break;
    default: {
        // whole-input parsers: give them one component value
        if (gal_vdone_(p)) break;
        p->end = gal_cnext_(p->ts, p->i, end);
        ok = gal_pvalue_(p, prop, out);
        p->end = end;
        break;
    }
    }
    if (!ok) p->i = save;
    return ok;
}

// [a || b || c] in any order: each parser tried in turn on each component.
static b32 gal_pany_(gal_vp *p, i32 const *props, i32 n, gal_sval *v, b32 *got)
{
    for (i32 q = 0; q < n; q++) got[q] = 0;
    while (!gal_vdone_(p)) {
        b32 any = 0;
        for (i32 q = 0; q < n && !any; q++) {
            if (got[q]) continue;
            if (gal_pvalue_part_(p, props[q], &v[q])) { got[q] = 1; any = 1; }
        }
        if (!any) return 0;
    }
    for (i32 q = 0; q < n; q++) if (got[q]) return 1;
    return 0;
}

// The initial specified value of a longhand (for omitted shorthand parts).
static gal_sval gal_pinitial_(i32 prop)
{
    gal_sval v;
    gal_zero_(&v, (iz)sizeof(v));
    v.kind = GAL_V_KW;
    v.kw = 0xffff;   // "initial": the computing code copies the initial value
    (void)prop;
    return v;
}
static b32 gal_isinitial_(gal_sval const *v) { return v->kind == GAL_V_KW && v->kw == 0xffff; }

// A grid line component of a slash-separated shorthand: [beg, end).
static b32 gal_pline_range_(gal_vp *p, i32 beg, i32 end, gal_sval *out)
{
    gal_vp q = *p;
    q.i = beg;
    q.end = end;
    return gal_pvalue_(&q, GAL_P_GRID_ROW_START, out);
}

// Split [p->i, p->end) at top-level / delims; returns the count of parts
// and their bounds in b[0..n] (part k is [b[k], b[k+1]-1)).
static i32 gal_slashes_(gal_vp *p, i32 *b, i32 max)
{
    i32 n = 0;
    b[0] = p->i;
    for (i32 i = p->i; i < p->end; i = gal_cnext_(p->ts, i, p->end)) {
        if (gal_vdelim_(&p->ts->t[i], '/')) {
            if (n + 1 >= max) return -1;
            b[++n] = i + 1;
        }
    }
    b[n + 1] = p->end + 1;
    return n + 1;
}

// A grid line from a part; an omitted end copies a custom ident start.
static b32 gal_pgridpair_(gal_vp *p, i32 *lh, i32 nl, b32 imp, gal_declv *o)
{
    i32 b[6];
    i32 n = gal_slashes_(p, b, 5);
    if (n < 1 || n > nl) return 0;
    gal_sval v[4];
    for (i32 k = 0; k < n; k++) {
        if (!gal_pline_range_(p, b[k], b[k+1] - 1, &v[k])) return 0;
    }
    for (i32 k = n; k < nl; k++) {
        // omitted: copy the matching start when it is a lone ident, else auto
        i32 from = k >= 2 ? k - 2 : 0;
        if (nl == 2) from = 0;
        gal_sgridline const *g = (gal_sgridline const *)v[from].p;
        gal_sgridline *c = NEW(p->t, 1, gal_sgridline);
        if (g && g->name.data && g->kind == GAL_GRIDLINE_LINE && g->n == 0) *c = *g;
        v[k].kind = GAL_V_DATA;
        v[k].p = c;
    }
    for (i32 k = 0; k < nl; k++) gal_dpush_(p->t, o, lh[k], imp, v[k]);
    p->i = p->end;
    return 1;
}

// grid-template: none | rows / columns | [names? string size? names?]+ [/ columns]?
static b32 gal_pgridtemplate_(gal_vp *p, b32 imp, gal_declv *o)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_sval none;
    gal_zero_(&none, (iz)sizeof(none));
    if (gal_vident_(k, "none")) {
        p->i++;
        if (!gal_vdone_(p)) return 0;
        gal_stracks *T = NEW(p->t, 1, gal_stracks);
        T->none = 1;
        T->rep = -1;
        gal_sval v = {GAL_V_DATA, 0, 0, 0, T};
        gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_ROWS, imp, v);
        gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_COLUMNS, imp, v);
        none.kind = GAL_V_KW;
        gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_AREAS, imp, none);
        return 1;
    }
    // is there a string? then the areas form
    b32 strings = 0;
    i32 slash = -1;
    for (i32 i = p->i; i < p->end; i = gal_cnext_(p->ts, i, p->end)) {
        if (p->ts->t[i].type == GAL_T_STRING && slash < 0) strings = 1;
        if (gal_vdelim_(&p->ts->t[i], '/') && slash < 0) slash = i;
    }
    gal_sval rows, cols, areas;
    if (!strings) {
        if (slash < 0) return 0;
        gal_vp q = *p;
        q.end = slash;
        if (!gal_pvalue_(&q, GAL_P_GRID_TEMPLATE_ROWS, &rows)) return 0;
        q = *p;
        q.i = slash + 1;
        if (!gal_pvalue_(&q, GAL_P_GRID_TEMPLATE_COLUMNS, &cols)) return 0;
        areas.kind = GAL_V_KW;
        areas.p = 0;
    } else {
        // rows from the strings: each string is a row, followed by an
        // optional track size (auto by default)
        gal_stracks *T = NEW(p->t, 1, gal_stracks);
        T->rep = -1;
        i32 cap = 0, ncap = 0;
        gal_str *names = 0;
        i32 *lines = 0;
        gal_sareas *A = NEW(p->t, 1, gal_sareas);
        i32 ncell = 0, ccell = 0;
        gal_vp q = *p;
        q.end = slash >= 0 ? slash : p->end;
        for (;;) {
            if (!gal_plinenames_(&q, T, T->n, &names, &lines, &ncap)) return 0;
            gal_ctok const *s = gal_vpeek_(&q);
            if (!s) break;
            if (s->type != GAL_T_STRING) return 0;
            // the string's cells
            i32 i0 = q.i;
            gal_vp one = q;
            one.end = i0 + 1;
            gal_sval av;
            if (!gal_pareas_(&one, &av) || av.kind != GAL_V_DATA) return 0;
            gal_sareas const *sa = (gal_sareas const *)av.p;
            if (A->cols && sa->cols != A->cols) return 0;
            A->cols = sa->cols;
            for (i32 c = 0; c < sa->cols; c++) *PUSH(p->t, A->cells, ncell, ccell) = sa->cells[c];
            A->rows++;
            q.i = i0 + 1;
            gal_strack tr;
            gal_ctok const *nx = gal_vpeek_(&q);
            if (nx && nx->type != GAL_T_STRING && nx->type != GAL_T_LBRACKET) {
                if (!gal_ptracksize_(&q, 0, &tr)) return 0;
            } else {
                gal_zero_(&tr, (iz)sizeof(tr));
                tr.min.kind = tr.max.kind = GAL_V_KW;
                tr.min.kw = tr.max.kw = GAL_L_AUTO;
            }
            *PUSH(p->t, T->t, T->n, cap) = tr;
            if (!gal_plinenames_(&q, T, T->n, &names, &lines, &ncap)) return 0;
        }
        if (!A->rows) return 0;
        T->names = names;
        T->nameline = lines;
        // validate the areas as a whole (rectangles)
        {
            gal_vp chk = *p;
            (void)chk;
        }
        rows.kind = GAL_V_DATA;
        rows.p = T;
        areas.kind = GAL_V_DATA;
        areas.p = A;
        if (slash >= 0) {
            gal_vp c = *p;
            c.i = slash + 1;
            if (!gal_pvalue_(&c, GAL_P_GRID_TEMPLATE_COLUMNS, &cols)) return 0;
        } else {
            gal_stracks *N = NEW(p->t, 1, gal_stracks);
            N->none = 1;
            N->rep = -1;
            cols.kind = GAL_V_DATA;
            cols.p = N;
        }
    }
    gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_ROWS, imp, rows);
    gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_COLUMNS, imp, cols);
    gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_AREAS, imp, areas);
    p->i = p->end;
    return 1;
}

// grid: a grid-template, or auto-flow on one side.
static b32 gal_pgrid_(gal_vp *p, b32 imp, gal_declv *o)
{
    i32 slash = -1;
    b32 af = 0;
    for (i32 i = p->i; i < p->end; i = gal_cnext_(p->ts, i, p->end)) {
        if (gal_vdelim_(&p->ts->t[i], '/') && slash < 0) slash = i;
        if (gal_vident_(&p->ts->t[i], "auto-flow")) af = 1;
    }
    gal_sval init = gal_pinitial_(0);
    if (!af) {
        if (!gal_pgridtemplate_(p, imp, o)) return 0;
        gal_dpush_(p->t, o, GAL_P_GRID_AUTO_ROWS, imp, init);
        gal_dpush_(p->t, o, GAL_P_GRID_AUTO_COLUMNS, imp, init);
        gal_dpush_(p->t, o, GAL_P_GRID_AUTO_FLOW, imp, init);
        return 1;
    }
    if (slash < 0) return 0;
    // which side has auto-flow?
    b32 left = 0;
    for (i32 i = p->i; i < slash; i++) if (gal_vident_(&p->ts->t[i], "auto-flow")) left = 1;
    gal_vp a = *p, b = *p;
    a.end = slash;
    b.i = slash + 1;
    gal_vp *flow = left ? &a : &b, *tmpl = left ? &b : &a;
    b32 dense = 0;
    gal_ctok const *k;
    i32 seen = 0;
    while ((k = gal_vpeek_(flow)) && (gal_vident_(k, "auto-flow") || gal_vident_(k, "dense"))) {
        if (gal_vident_(k, "dense")) dense = 1;
        seen++;
        flow->i++;
    }
    if (!seen) return 0;
    gal_sval autotr, tr, none, fl;
    if (gal_vdone_(flow)) autotr = init;
    else if (!gal_pvalue_(flow, left ? GAL_P_GRID_AUTO_ROWS : GAL_P_GRID_AUTO_COLUMNS, &autotr)) return 0;
    if (!gal_pvalue_(tmpl, left ? GAL_P_GRID_TEMPLATE_COLUMNS : GAL_P_GRID_TEMPLATE_ROWS, &tr)) return 0;
    gal_zero_(&none, (iz)sizeof(none));
    none.kind = GAL_V_KW;
    gal_zero_(&fl, (iz)sizeof(fl));
    fl.kind = GAL_V_KW;
    fl.kw = (u16)(left ? (dense ? GAL_GRIDFLOW_ROW_DENSE : GAL_GRIDFLOW_ROW)
                       : (dense ? GAL_GRIDFLOW_COLUMN_DENSE : GAL_GRIDFLOW_COLUMN));
    gal_dpush_(p->t, o, left ? GAL_P_GRID_TEMPLATE_COLUMNS : GAL_P_GRID_TEMPLATE_ROWS, imp, tr);
    gal_dpush_(p->t, o, left ? GAL_P_GRID_TEMPLATE_ROWS : GAL_P_GRID_TEMPLATE_COLUMNS, imp, init);
    gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_AREAS, imp, none);
    gal_dpush_(p->t, o, left ? GAL_P_GRID_AUTO_ROWS : GAL_P_GRID_AUTO_COLUMNS, imp, autotr);
    gal_dpush_(p->t, o, left ? GAL_P_GRID_AUTO_COLUMNS : GAL_P_GRID_AUTO_ROWS, imp, init);
    gal_dpush_(p->t, o, GAL_P_GRID_AUTO_FLOW, imp, fl);
    p->i = p->end;
    return 1;
}

static b32 gal_pfont_(gal_vp *p, b32 imp, gal_declv *o)
{
    gal_sval v[6];
    for (i32 q = 0; q < 6; q++) v[q] = gal_pinitial_(0);
    gal_ctok const *k = gal_vpeek_(p);
    // system fonts: the initial values (the host may style them by UA rules)
    static char const *const sys[] = {"caption", "icon", "menu", "message-box", "small-caption", "status-bar"};
    for (i32 q = 0; q < countof(sys); q++) {
        if (gal_vident_(k, sys[q])) {
            p->i++;
            if (!gal_vdone_(p)) return 0;
            for (i32 r = 0; r < 6; r++) {
                static i32 const lh[6] = {GAL_P_FONT_STYLE, GAL_P_FONT_WEIGHT, GAL_P_FONT_STRETCH, GAL_P_FONT_SIZE, GAL_P_LINE_HEIGHT, GAL_P_FONT_FAMILY};
                gal_dpush_(p->t, o, lh[r], imp, v[r]);
            }
            gal_dpush_(p->t, o, GAL_P_FONT_VARIANT_CAPS, imp, gal_pinitial_(GAL_P_FONT_VARIANT_CAPS));
            return 1;
        }
    }
    // [style || variant || weight || stretch]? size [/ line-height]? family
    i32 seen = 0;
    b32 caps = 0;
    for (i32 guard = 0; guard < 5; guard++) {
        k = gal_vpeek_(p);
        if (!k) return 0;
        if (gal_vident_(k, "normal")) { p->i++; seen++; continue; }
        if (!(seen & 1) && gal_pvalue_part_(p, GAL_P_FONT_STYLE, &v[0])) { seen |= 1; continue; }
        if (gal_vident_(k, "small-caps")) { p->i++; caps = 1; continue; }
        if (k->type != GAL_T_DIMENSION && k->type != GAL_T_PERCENTAGE) {
            i32 save = p->i;
            gal_sval w;
            if (gal_pvalue_part_(p, GAL_P_FONT_WEIGHT, &w)) { v[1] = w; continue; }
            p->i = save;
            if (gal_pvalue_part_(p, GAL_P_FONT_STRETCH, &w) && k->type == GAL_T_IDENT) { v[2] = w; continue; }
            p->i = save;
        }
        break;
    }
    if (!gal_pvalue_part_(p, GAL_P_FONT_SIZE, &v[3])) return 0;
    k = gal_vpeek_(p);
    if (gal_vdelim_(k, '/')) {
        p->i++;
        if (!gal_pvalue_part_(p, GAL_P_LINE_HEIGHT, &v[4])) return 0;
    }
    if (!gal_pvalue_(p, GAL_P_FONT_FAMILY, &v[5])) return 0;
    static i32 const lh[6] = {GAL_P_FONT_STYLE, GAL_P_FONT_WEIGHT, GAL_P_FONT_STRETCH, GAL_P_FONT_SIZE, GAL_P_LINE_HEIGHT, GAL_P_FONT_FAMILY};
    for (i32 q = 0; q < 6; q++) gal_dpush_(p->t, o, lh[q], imp, v[q]);
    gal_sval cv = gal_pinitial_(GAL_P_FONT_VARIANT_CAPS);
    if (caps) { gal_zero_(&cv, (iz)sizeof(cv)); cv.kind = GAL_V_KW; cv.kw = GAL_FONTCAPS_SMALL_CAPS; }
    gal_dpush_(p->t, o, GAL_P_FONT_VARIANT_CAPS, imp, cv);
    return 1;
}

// animation: a comma list of [<time> || <easing> || <time> || <count> ||
// <direction> || <fill> || <play-state> || <name>].
static b32 gal_panimation_(gal_vp *p, b32 imp, gal_declv *o)
{
    i32 nl = 1;
    for (i32 i = p->i; i < p->end; i = gal_cnext_(p->ts, i, p->end)) if (p->ts->t[i].type == GAL_T_COMMA) nl++;
    if (nl > 1024) return 0;
    gal_str *name = NEW(p->t, nl, gal_str);
    f32 *dur = NEW(p->t, nl, f32), *del = NEW(p->t, nl, f32), *cnt = NEW(p->t, nl, f32);
    u8 *dir = NEW(p->t, nl, u8), *fill = NEW(p->t, nl, u8);
    for (i32 l = 0; l < nl; l++) {
        b32 gname = 0, gdur = 0, gdel = 0, gcnt = 0, gdir = 0, gfill = 0, gease = 0, gplay = 0;
        name[l].data = "";
        cnt[l] = 1;
        for (;;) {
            gal_ctok const *k = gal_vpeek_(p);
            if (!k || k->type == GAL_T_COMMA) break;
            i32 save = p->i, kw;
            if (!gdel && gal_ptime1_(p, gdur ? (void *)&del[l] : (void *)&dur[l], gdur)) { if (gdur) gdel = 1; else gdur = 1; continue; }
            p->i = save;
            if (!gease && gal_peasing_(p)) { gease = 1; continue; }
            p->i = save;
            if (!gcnt && gal_piter1_(p, &cnt[l], 0)) { gcnt = 1; continue; }
            p->i = save;
            if (!gdir && gal_vkwset_(p, GAL_KS_ANIMDIR, &kw)) { dir[l] = (u8)kw; gdir = 1; continue; }
            p->i = save;
            if (!gfill && gal_vkwset_(p, GAL_KS_ANIMFILL, &kw)) { fill[l] = (u8)kw; gfill = 1; continue; }
            p->i = save;
            if (!gplay && (gal_vident_(k, "running") || gal_vident_(k, "paused"))) { p->i++; gplay = 1; continue; }
            if (!gname && gal_panimname1_(p, &name[l], 0)) { gname = 1; continue; }
            return 0;
        }
        gal_ctok const *c = gal_vpeek_(p);
        if (c && c->type == GAL_T_COMMA) p->i++;
    }
    gal_sval v;
    gal_zero_(&v, (iz)sizeof(v));
    v.kind = GAL_V_DATA;
    v.num = (f32)nl;
    v.p = name; gal_dpush_(p->t, o, GAL_P_ANIMATION_NAME, imp, v);
    v.p = dur; gal_dpush_(p->t, o, GAL_P_ANIMATION_DURATION, imp, v);
    v.p = del; gal_dpush_(p->t, o, GAL_P_ANIMATION_DELAY, imp, v);
    v.p = cnt; gal_dpush_(p->t, o, GAL_P_ANIMATION_ITERATION_COUNT, imp, v);
    v.p = dir; gal_dpush_(p->t, o, GAL_P_ANIMATION_DIRECTION, imp, v);
    v.p = fill; gal_dpush_(p->t, o, GAL_P_ANIMATION_FILL_MODE, imp, v);
    p->i = p->end;
    return 1;
}

// background: layers separated by commas, each [image || position [/
// size]? || repeat || attachment || box || box], the last also a color.
static b32 gal_pbackground_(gal_vp *p, b32 imp, gal_declv *o, b32 mask)
{
    i32 nl = 1;
    for (i32 i = p->i; i < p->end; i = gal_cnext_(p->ts, i, p->end)) if (p->ts->t[i].type == GAL_T_COMMA) nl++;
    if (nl > 1024) return 0;
    gal_simage *img = NEW(p->t, nl, gal_simage);
    gal_sval *pos = NEW(p->t, 2 * nl, gal_sval);
    gal_sbgsize *sz = NEW(p->t, nl, gal_sbgsize);
    u8 *rep = NEW(p->t, 2 * nl, u8), *org = NEW(p->t, nl, u8), *clip = NEW(p->t, nl, u8), *att = NEW(p->t, nl, u8);
    gal_sval color;
    gal_zero_(&color, (iz)sizeof(color));
    b32 hascolor = 0;
    for (i32 l = 0; l < nl; l++) {
        b32 gi = 0, gp = 0, gr = 0, ga = 0;
        i32 nbox = 0;
        pos[2*l].kind = pos[2*l+1].kind = GAL_V_LEN;
        pos[2*l].unit = pos[2*l+1].unit = GAL_U_PCT;
        sz[l].w.kind = sz[l].h.kind = GAL_V_KW;
        sz[l].w.kw = sz[l].h.kw = GAL_L_AUTO;
        org[l] = GAL_BGBOX_PADDING_BOX;
        clip[l] = GAL_BGBOX_BORDER_BOX;
        for (;;) {
            gal_ctok const *k = gal_vpeek_(p);
            if (!k || k->type == GAL_T_COMMA) break;
            i32 save = p->i, kw;
            if (!gi && gal_pimage1_(p, &img[l])) { gi = 1; continue; }
            p->i = save;
            if (!gp && gal_pposition_(p, &pos[2*l])) {
                gp = 1;
                if (gal_vdelim_(gal_vpeek_(p), '/')) {
                    p->i++;
                    if (!gal_pbgsize1_(p, &sz[l], 0)) return 0;
                }
                continue;
            }
            p->i = save;
            if (!gr && gal_pbgrepeat1_(p, &rep[2*l], 0)) { gr = 1; continue; }
            p->i = save;
            if (!mask && !ga && gal_vkwset_(p, GAL_KS_BGATTACH, &kw)) { att[l] = (u8)kw; ga = 1; continue; }
            p->i = save;
            if (mask && gal_vident_(gal_vpeek_(p), "no-clip")) { p->i++; clip[l] = GAL_BGBOX_BORDER_BOX; continue; }
            p->i = save;
            if (nbox < 2 && gal_vkwset_(p, GAL_KS_BGBOX, &kw)) {
                if (!nbox) org[l] = clip[l] = (u8)kw; else clip[l] = (u8)kw;
                nbox++;
                continue;
            }
            p->i = save;
            if (!mask && l == nl - 1 && !hascolor) {
                gal_scolor *c = NEW(p->t, 1, gal_scolor);
                if (gal_vcolor_(p, c, 0)) { color.kind = GAL_V_COLOR; color.p = c; hascolor = 1; continue; }
                p->i = save;
            }
            return 0;
        }
        gal_ctok const *c = gal_vpeek_(p);
        if (c && c->type == GAL_T_COMMA) p->i++;
    }
    if (!hascolor) {
        gal_scolor *tr = NEW(p->t, 1, gal_scolor);
        tr->legacy = 1;
        color.kind = GAL_V_COLOR;
        color.p = tr;
    }
    gal_sval v;
    gal_zero_(&v, (iz)sizeof(v)); v.kind = GAL_V_DATA; v.num = (f32)nl;
    if (mask) {
        // mask: border-box origin by default, like its longhand
        for (i32 l = 0; l < nl; l++) if (org[l] == GAL_BGBOX_PADDING_BOX && clip[l] == GAL_BGBOX_BORDER_BOX) org[l] = GAL_BGBOX_BORDER_BOX;
        v.p = img; gal_dpush_(p->t, o, GAL_P_MASK_IMAGE, imp, v);
        v.p = pos; gal_dpush_(p->t, o, GAL_P_MASK_POSITION, imp, v);
        v.p = sz; gal_dpush_(p->t, o, GAL_P_MASK_SIZE, imp, v);
        v.p = rep; gal_dpush_(p->t, o, GAL_P_MASK_REPEAT, imp, v);
        v.p = org; gal_dpush_(p->t, o, GAL_P_MASK_ORIGIN, imp, v);
        v.p = clip; gal_dpush_(p->t, o, GAL_P_MASK_CLIP, imp, v);
        p->i = p->end;
        return 1;
    }
    gal_dpush_(p->t, o, GAL_P_BACKGROUND_COLOR, imp, color);
    v.p = img; gal_dpush_(p->t, o, GAL_P_BACKGROUND_IMAGE, imp, v);
    v.p = pos; gal_dpush_(p->t, o, GAL_P_BACKGROUND_POSITION, imp, v);
    v.p = sz; gal_dpush_(p->t, o, GAL_P_BACKGROUND_SIZE, imp, v);
    v.p = rep; gal_dpush_(p->t, o, GAL_P_BACKGROUND_REPEAT, imp, v);
    v.p = org; gal_dpush_(p->t, o, GAL_P_BACKGROUND_ORIGIN, imp, v);
    v.p = clip; gal_dpush_(p->t, o, GAL_P_BACKGROUND_CLIP, imp, v);
    v.p = att; gal_dpush_(p->t, o, GAL_P_BACKGROUND_ATTACHMENT, imp, v);
    p->i = p->end;
    return 1;
}

// Parse a shorthand's value into longhand declarations; 1 if valid.
static b32 gal_pshorthand_(gal_vp *p, i32 sh, b32 imp, gal_declv *o)
{
    i32 lh[24];
    i32 nl = gal_shlong_(sh, lh);
    i32 n0 = o->n;
    b32 ok = 0;
    gal_sval v[8];
    b32 got[8];
    switch (sh) {
    case GAL_SH_MARGIN: case GAL_SH_PADDING: case GAL_SH_INSET: case GAL_SH_BORDER_WIDTH:
    case GAL_SH_BORDER_STYLE: case GAL_SH_BORDER_COLOR:
        ok = gal_p4_(p, sh, imp, o);
        break;
    case GAL_SH_BORDER_RADIUS: {
        i32 b[4];
        i32 n = gal_slashes_(p, b, 3);
        if (n < 1 || n > 2) break;
        gal_sval g[2][4];
        b32 good = 1;
        for (i32 grp = 0; grp < n && good; grp++) {
            gal_vp q = *p;
            q.i = b[grp];
            q.end = b[grp + 1] - 1;
            i32 k = 0;
            while (!gal_vdone_(&q) && good) {
                if (k == 4 || !gal_plp_(&q, GAL_F_NONNEG, &g[grp][k]) || g[grp][k].kind == GAL_V_KW) good = 0;
                else k++;
            }
            if (!k) good = 0;
            if (!good) break;
            if (k == 1) g[grp][1] = g[grp][0];
            if (k <= 2) g[grp][2] = g[grp][0];
            if (k <= 3) g[grp][3] = g[grp][1];
        }
        if (!good) break;
        if (n == 1) for (i32 k = 0; k < 4; k++) g[1][k] = g[0][k];
        for (i32 k = 0; k < 4; k++) {
            gal_sval *pair = NEW(p->t, 2, gal_sval);
            pair[0] = g[0][k];
            pair[1] = g[1][k];
            gal_sval v;
            gal_zero_(&v, (iz)sizeof(v));
            v.kind = GAL_V_DATA;
            v.p = pair;
            gal_dpush_(p->t, o, lh[k], imp, v);
        }
        p->i = p->end;
        ok = 1;
        break;
    }
    case GAL_SH_COLUMNS: case GAL_SH_WEBKIT_COLUMNS:
        // [column-count || column-width]: a lone auto is the count's
        if (!gal_pany_(p, lh, 2, v, got)) break;
        for (i32 q = 0; q < 2; q++) gal_dpush_(p->t, o, lh[q], imp, got[q] ? v[q] : gal_pinitial_(lh[q]));
        ok = 1;
        break;
    case GAL_SH_OUTLINE: case GAL_SH_COLUMN_RULE: case GAL_SH_WEBKIT_COLUMN_RULE: {
        if (!gal_pany_(p, lh, 3, v, got)) break;
        for (i32 q = 0; q < 3; q++) gal_dpush_(p->t, o, lh[q], imp, got[q] ? v[q] : gal_pinitial_(lh[q]));
        ok = 1;
        break;
    }
    case GAL_SH_TEXT_DECORATION: {
        if (!gal_pany_(p, lh, 4, v, got)) break;
        for (i32 q = 0; q < 4; q++) gal_dpush_(p->t, o, lh[q], imp, got[q] ? v[q] : gal_pinitial_(lh[q]));
        ok = 1;
        break;
    }
    case GAL_SH_MARGIN_BLOCK: case GAL_SH_MARGIN_INLINE: case GAL_SH_PADDING_BLOCK:
    case GAL_SH_PADDING_INLINE: case GAL_SH_INSET_BLOCK: case GAL_SH_INSET_INLINE:
    case GAL_SH_GAP: case GAL_SH_GRID_GAP: {
        if (!gal_pvalue_part_(p, lh[0], &v[0])) break;
        if (!gal_vdone_(p)) { if (!gal_pvalue_part_(p, lh[1], &v[1])) break; }
        else v[1] = v[0];
        gal_dpush_(p->t, o, lh[0], imp, v[0]);
        gal_dpush_(p->t, o, lh[1], imp, v[1]);
        ok = 1;
        break;
    }
    case GAL_SH_GRID_ROW_GAP: case GAL_SH_GRID_COLUMN_GAP:
        if (gal_pvalue_part_(p, lh[0], &v[0])) { gal_dpush_(p->t, o, lh[0], imp, v[0]); ok = 1; }
        break;
    case GAL_SH_BORDER: case GAL_SH_BORDER_TOP: case GAL_SH_BORDER_RIGHT: case GAL_SH_BORDER_BOTTOM:
    case GAL_SH_BORDER_LEFT: case GAL_SH_BORDER_BLOCK: case GAL_SH_BORDER_INLINE: {
        i32 three[3] = {lh[0], lh[1], lh[2]};
        if (!gal_pany_(p, three, 3, v, got)) break;
        for (i32 q = 0; q < 3; q++) if (!got[q]) v[q] = gal_pinitial_(three[q]);
        for (i32 q = 0; q < nl; q++) gal_dpush_(p->t, o, lh[q], imp, v[q % 3]);
        ok = 1;
        break;
    }
    case GAL_SH_OVERFLOW:
        if (!gal_pvalue_part_(p, lh[0], &v[0])) break;
        if (!gal_vdone_(p)) { if (!gal_pvalue_part_(p, lh[1], &v[1])) break; }
        else v[1] = v[0];
        gal_dpush_(p->t, o, lh[0], imp, v[0]);
        gal_dpush_(p->t, o, lh[1], imp, v[1]);
        ok = 1;
        break;
    case GAL_SH_FLEX: {
        gal_ctok const *k = gal_vpeek_(p);
        gal_sval g, s, b;
        gal_zero_(&g, (iz)sizeof(g)); g.kind = GAL_V_NUM;
        gal_zero_(&s, (iz)sizeof(s)); s.kind = GAL_V_NUM;
        gal_zero_(&b, (iz)sizeof(b));
        if (gal_vident_(k, "none") || gal_vident_(k, "auto")) {
            b32 none = gal_vident_(k, "none");
            p->i++;
            if (!gal_vdone_(p)) break;
            g.num = s.num = none ? 0 : 1;
            b.kind = GAL_V_KW;
            b.kw = GAL_L_AUTO;
        } else {
            b32 hg = 0, hs = 0, hb = 0;
            while (!gal_vdone_(p)) {
                k = gal_vpeek_(p);
                f64 x;
                if (!hg && (k->type == GAL_T_NUMBER || k->type == GAL_T_FUNCTION) && !(k->type == GAL_T_NUMBER && k->num == 0 && hg)) {
                    i32 save = p->i;
                    if (gal_pnum_(p, 1, 0, &x)) {
                        g.num = (f32)x;
                        hg = 1;
                        k = gal_vpeek_(p);
                        if (k && (k->type == GAL_T_NUMBER || (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)))) {
                            i32 s2 = p->i;
                            if (gal_pnum_(p, 1, 0, &x)) { s.num = (f32)x; hs = 1; }
                            else p->i = s2;
                        }
                        continue;
                    }
                    p->i = save;
                }
                if (!hb && gal_pvalue_part_(p, GAL_P_FLEX_BASIS, &b)) { hb = 1; continue; }
                goto bad;
            }
            if (!hg && !hb) break;
            if (!hg) g.num = 1;
            if (!hs) s.num = 1;
            if (!hb) { b.kind = GAL_V_LEN; b.unit = GAL_U_PX; b.num = 0; }
        }
        gal_dpush_(p->t, o, GAL_P_FLEX_GROW, imp, g);
        gal_dpush_(p->t, o, GAL_P_FLEX_SHRINK, imp, s);
        gal_dpush_(p->t, o, GAL_P_FLEX_BASIS, imp, b);
        ok = 1;
        break;
    }
    case GAL_SH_FLEX_FLOW:
        if (!gal_pany_(p, lh, 2, v, got)) break;
        for (i32 q = 0; q < 2; q++) gal_dpush_(p->t, o, lh[q], imp, got[q] ? v[q] : gal_pinitial_(lh[q]));
        ok = 1;
        break;
    case GAL_SH_GRID_ROW: case GAL_SH_GRID_COLUMN: case GAL_SH_GRID_AREA:
        ok = gal_pgridpair_(p, lh, nl, imp, o);
        break;
    case GAL_SH_GRID_TEMPLATE: ok = gal_pgridtemplate_(p, imp, o); break;
    case GAL_SH_GRID: ok = gal_pgrid_(p, imp, o); break;
    case GAL_SH_PLACE_ITEMS: case GAL_SH_PLACE_CONTENT: case GAL_SH_PLACE_SELF: {
        if (!gal_pvalue_part_(p, lh[0], &v[0])) break;
        if (!gal_vdone_(p)) { if (!gal_pvalue_part_(p, lh[1], &v[1])) break; }
        else {
            v[1] = v[0];
            // the same keyword must be valid for the justify property too
            gal_ctok const *k = &p->ts->t[p->i - 1];
            if (k->type == GAL_T_IDENT && gal_vident_(k, "baseline") && sh == GAL_SH_PLACE_CONTENT) {
                v[1].kw = GAL_ALIGN_START;
            }
        }
        gal_dpush_(p->t, o, lh[0], imp, v[0]);
        gal_dpush_(p->t, o, lh[1], imp, v[1]);
        ok = 1;
        break;
    }
    case GAL_SH_FONT: ok = gal_pfont_(p, imp, o); break;
    case GAL_SH_LIST_STYLE: {
        gal_ctok const *k;
        b32 none = 0;
        for (i32 q = 0; q < 3; q++) got[q] = 0;
        while ((k = gal_vpeek_(p))) {
            if (gal_vident_(k, "none")) { if (none >= 2) goto bad; none++; p->i++; continue; }
            b32 any = 0;
            for (i32 q = 0; q < 3 && !any; q++) {
                if (got[q]) continue;
                if (gal_pvalue_part_(p, lh[q], &v[q])) { got[q] = 1; any = 1; }
            }
            if (!any) goto bad;
        }
        if (none && got[0] && got[2]) goto bad;
        if (none) {
            gal_sval nonev;
            gal_zero_(&nonev, (iz)sizeof(nonev));
            gal_str *ns = NEW(p->t, 1, gal_str);
            *ns = S("none");
            if (!got[0]) { v[0].kind = GAL_V_DATA; v[0].p = ns; v[0].num = 0; got[0] = 1; }
            else if (!got[2]) { nonev.kind = GAL_V_KW; v[2] = nonev; got[2] = 1; }
        }
        if (!got[0] && !got[1] && !got[2]) goto bad;
        for (i32 q = 0; q < 3; q++) gal_dpush_(p->t, o, lh[q], imp, got[q] ? v[q] : gal_pinitial_(lh[q]));
        ok = 1;
        break;
    }
    case GAL_SH_FONT_VARIANT: {
        // only the caps are kept; the other variants' keywords are valid
        static char const *const other[] = {"common-ligatures", "no-common-ligatures", "discretionary-ligatures",
            "no-discretionary-ligatures", "historical-ligatures", "no-historical-ligatures", "contextual",
            "no-contextual", "lining-nums", "oldstyle-nums", "proportional-nums", "tabular-nums",
            "diagonal-fractions", "stacked-fractions", "ordinal", "slashed-zero", "jis78", "jis83", "jis90",
            "jis04", "simplified", "traditional", "full-width", "proportional-width", "ruby", "historical-forms",
            "sub", "super", "position"};
        i32 caps = GAL_FONTCAPS_NORMAL, nt = 0;
        b32 alone = 0;
        for (gal_ctok const *k = gal_vpeek_(p); k; k = gal_vpeek_(p)) {
            i32 kw;
            nt++;
            if (gal_vident_(k, "normal") || gal_vident_(k, "none")) { p->i++; alone = 1; continue; }
            if (k->type == GAL_T_FUNCTION) { p->i = k->match + 1; continue; }
            if (gal_vkwset_(p, GAL_KS_FONTCAPS, &kw)) { caps = kw; continue; }
            b32 known = 0;
            for (i32 q = 0; q < countof(other) && !known; q++) known = gal_vident_(k, other[q]);
            if (!known) goto bad;
            p->i++;
        }
        if (!nt || (alone && nt > 1)) goto bad;
        v[0].kind = GAL_V_KW;
        v[0].kw = (u16)caps;
        gal_dpush_(p->t, o, GAL_P_FONT_VARIANT_CAPS, imp, v[0]);
        ok = 1;
        break;
    }
    case GAL_SH_WHITE_SPACE: {
        gal_ctok const *k = gal_vpeek_(p);
        static struct { char const *k; i32 c, w; } const ws[] = {
            {"normal", GAL_WSCOLLAPSE_COLLAPSE, GAL_TEXTWRAP_WRAP}, {"pre", GAL_WSCOLLAPSE_PRESERVE, GAL_TEXTWRAP_NOWRAP},
            {"pre-wrap", GAL_WSCOLLAPSE_PRESERVE, GAL_TEXTWRAP_WRAP}, {"pre-line", GAL_WSCOLLAPSE_PRESERVE_BREAKS, GAL_TEXTWRAP_WRAP},
            {"nowrap", GAL_WSCOLLAPSE_COLLAPSE, GAL_TEXTWRAP_NOWRAP}, {"break-spaces", GAL_WSCOLLAPSE_BREAK_SPACES, GAL_TEXTWRAP_WRAP},
        };
        for (i32 q = 0; q < countof(ws); q++) {
            if (gal_vident_(k, ws[q].k)) {
                p->i++;
                if (!gal_vdone_(p)) goto bad;
                gal_sval c, w;
                gal_zero_(&c, (iz)sizeof(c)); c.kind = GAL_V_KW; c.kw = (u16)ws[q].c;
                gal_zero_(&w, (iz)sizeof(w)); w.kind = GAL_V_KW; w.kw = (u16)ws[q].w;
                gal_dpush_(p->t, o, GAL_P_WHITE_SPACE_COLLAPSE, imp, c);
                gal_dpush_(p->t, o, GAL_P_TEXT_WRAP_MODE, imp, w);
                ok = 1;
                break;
            }
        }
        if (ok) break;
        if (!gal_pany_(p, lh, 2, v, got)) break;
        for (i32 q = 0; q < 2; q++) gal_dpush_(p->t, o, lh[q], imp, got[q] ? v[q] : gal_pinitial_(lh[q]));
        ok = 1;
        break;
    }
    case GAL_SH_TEXT_WRAP: {
        i32 kw;
        if (!gal_vkwset_(p, GAL_KS_TEXTWRAP, &kw)) {
            gal_ctok const *k = gal_vpeek_(p);
            if (!(gal_vident_(k, "auto"))) break;
            p->i++;
            kw = GAL_TEXTWRAP_WRAP;
        }
        // balance, pretty and stable are text-wrap-style; wrapping stays on
        if (kw != GAL_TEXTWRAP_NOWRAP) kw = GAL_TEXTWRAP_WRAP;
        k_tw: {
            gal_ctok const *k2 = gal_vpeek_(p);
            if (k2 && k2->type == GAL_T_IDENT) { p->i++; goto k_tw; }
        }
        v[0].kind = GAL_V_KW;
        v[0].kw = (u16)kw;
        gal_dpush_(p->t, o, GAL_P_TEXT_WRAP_MODE, imp, v[0]);
        ok = 1;
        break;
    }
    case GAL_SH_BACKGROUND: ok = gal_pbackground_(p, imp, o, 0); break;
    case GAL_SH_MASK: case GAL_SH_WEBKIT_MASK: ok = gal_pbackground_(p, imp, o, 1); break;
    case GAL_SH_ANIMATION: case GAL_SH_WEBKIT_ANIMATION: ok = gal_panimation_(p, imp, o); break;
    case GAL_SH_CONTAINER: {
        // <'container-name'> [ / <'container-type'> ]?
        if (!gal_pnames_(p, &v[0])) break;
        gal_zero_(&v[1], (iz)sizeof(v[1]));
        v[1] = gal_pinitial_(GAL_P_CONTAINER_TYPE);
        gal_ctok const *k = gal_vpeek_(p);
        if (k && gal_vdelim_(k, '/')) {
            p->i++;
            i32 kw;
            if (!gal_vkwset_(p, GAL_KS_CONTAINERTYPE, &kw)) break;
            v[1].kind = GAL_V_KW;
            v[1].kw = (u16)kw;
        }
        gal_dpush_(p->t, o, GAL_P_CONTAINER_NAME, imp, v[0]);
        gal_dpush_(p->t, o, GAL_P_CONTAINER_TYPE, imp, v[1]);
        ok = 1;
        break;
    }
    }
    if (ok && !gal_vdone_(p)) ok = 0;
bad:
    if (!ok) o->n = n0;
    return ok;
}

// Does a value use var() (or env(), or a custom function)?
static b32 gal_hasvar_(gal_ctoks const *ts, i32 beg, i32 end)
{
    for (i32 i = beg; i < end; i++) {
        gal_ctok const *k = &ts->t[i];
        if (k->type == GAL_T_FUNCTION && (gal_strieq_(k->s, S("var")) || gal_strieq_(k->s, S("env")) ||
                                          (k->s.len > 2 && k->s.data[0] == '-' && k->s.data[1] == '-'))) return 1;
    }
    return 0;
}

static i32 gal_wide_(gal_ctoks const *ts, i32 beg, i32 end)
{
    while (beg < end && ts->t[beg].type == GAL_T_WS) beg++;
    while (end > beg && ts->t[end-1].type == GAL_T_WS) end--;
    if (end - beg != 1 || ts->t[beg].type != GAL_T_IDENT) return 0;
    gal_str s = ts->t[beg].s;
    if (gal_strieq_(s, S("initial"))) return GAL_W_INITIAL;
    if (gal_strieq_(s, S("inherit"))) return GAL_W_INHERIT;
    if (gal_strieq_(s, S("unset"))) return GAL_W_UNSET;
    if (gal_strieq_(s, S("revert"))) return GAL_W_REVERT;
    if (gal_strieq_(s, S("revert-layer"))) return GAL_W_REVERT_LAYER;
    return 0;
}

// Parse one declaration node into longhand declarations. Returns 0 when
// it is invalid or unknown (nothing added).
// Quirks mode: the hashless hex color quirk and the unitless length quirk
// (quirks.spec.whatwg.org), for the properties listed there. 1: colors
// only, 2: lengths, 3: both (shorthands mixing them).
static gal_str gal_qz_(char const *z)
{
    iz n = 0;
    while (z[n]) n++;
    gal_str r = {z, n};
    return r;
}
static i32 gal_quirkprop_(gal_str name)
{
    static char const *const col[] = {"color", "background-color", "border-color", "border-top-color",
        "border-right-color", "border-bottom-color", "border-left-color"};
    static char const *const both[] = {"background", "border", "border-top", "border-right", "border-bottom", "border-left"};
    static char const *const len[] = {"background-position", "border-spacing", "border-width", "border-top-width",
        "border-right-width", "border-bottom-width", "border-left-width", "bottom", "clip", "font-size", "height",
        "left", "letter-spacing", "margin", "margin-top", "margin-right", "margin-bottom", "margin-left",
        "max-height", "max-width", "min-height", "min-width", "padding", "padding-top", "padding-right",
        "padding-bottom", "padding-left", "right", "text-indent", "top", "vertical-align", "width", "word-spacing"};
    for (iz q = 0; q < (iz)(sizeof(col) / sizeof(col[0])); q++) if (gal_strieq_(name, gal_qz_(col[q]))) return 1;
    for (iz q = 0; q < (iz)(sizeof(len) / sizeof(len[0])); q++) if (gal_strieq_(name, gal_qz_(len[q]))) return 2;
    for (iz q = 0; q < (iz)(sizeof(both) / sizeof(both[0])); q++) if (gal_strieq_(name, gal_qz_(both[q]))) return 3;
    return 0;
}

// The declaration's tokens [beg, end) with the quirks applied (top level
// only): a number becomes px; 3 or 6 hex digits written without "#" (an
// ident, a number or a dimension) become a hash. Null: nothing changed.
static gal_ctoks *gal_quirktoks_(gal_t *t, gal_ctoks const *ts, i32 beg, i32 end, i32 kind)
{
    i32 n = end - beg;
    gal_ctoks *q = NEW(t, 1, gal_ctoks);
    q->src = ts->src;
    q->n = n + 1;
    q->t = NEW(t, n + 1, gal_ctok);
    b32 changed = 0;
    i32 depth = 0, close = -1;
    for (i32 k = 0; k < n; k++) {
        gal_ctok z = ts->t[beg + k];
        b32 opener = z.type == GAL_T_FUNCTION || z.type == GAL_T_LPAREN || z.type == GAL_T_LBRACKET || z.type == GAL_T_LBRACE;
        if (opener) z.match -= beg;
        if (depth == 0 && !opener) {
            gal_str raw = {ts->src.data + z.pos, z.len};
            b32 hex = (raw.len == 3 || raw.len == 6);
            for (iz i = 0; i < raw.len && hex; i++) hex = gal_ishex_((u8)raw.data[i]);
            b32 num = z.type == GAL_T_NUMBER;
            if ((kind & 1) && hex && (z.type == GAL_T_IDENT || z.type == GAL_T_DIMENSION || (num && kind == 1))) {
                z.type = GAL_T_HASH;
                z.flags = 0;
                z.s = raw;
                changed = 1;
            } else if ((kind & 2) && num) {
                z.type = GAL_T_DIMENSION;
                z.s = S("px");
                changed = 1;
            }
        }
        if (opener && depth == 0) { depth = 1; close = z.match; }
        else if (depth && k == close) depth = 0;
        q->t[k] = z;
    }
    q->t[n].type = GAL_T_EOF;
    q->t[n].pos = n ? q->t[n - 1].pos + q->t[n - 1].len : 0;
    return changed ? q : 0;
}

static b32 gal_parsedecl1_(gal_t *t, gal_ctx *cx, gal_ctoks const *ts, gal_cssnode const *c, gal_declv *o);
static b32 gal_parsedecl_(gal_t *t, gal_ctx *cx, gal_ctoks const *ts, gal_cssnode const *c, gal_declv *o)
{
    if (gal_parsedecl1_(t, cx, ts, c, o)) return 1;
    if (!t->doc || t->doc->mode != GAL_QUIRKS) return 0;
    i32 kind = gal_quirkprop_(c->name);
    if (!kind) return 0;
    gal_ctoks *q = gal_quirktoks_(t, ts, c->pre, c->pre + c->npre, kind);
    if (!q) return 0;
    gal_cssnode c2 = *c;
    c2.pre = 0;
    return gal_parsedecl1_(t, cx, q, &c2, o);
}

static b32 gal_parsedecl1_(gal_t *t, gal_ctx *cx, gal_ctoks const *ts, gal_cssnode const *c, gal_declv *o)
{
    gal_str name = c->name;
    i32 beg = c->pre, end = c->pre + c->npre;
    b32 imp = c->important;
    if (name.len > 2 && name.data[0] == '-' && name.data[1] == '-') {
        // custom property: the tokens, whitespace trimmed
        while (beg < end && ts->t[beg].type == GAL_T_WS) beg++;
        while (end > beg && ts->t[end-1].type == GAL_T_WS) end--;
        gal_decl *d = PUSH(t, o->v, o->n, o->cap);
        d->prop = GAL_P_CUSTOM;
        d->imp = (u8)imp;
        d->wide = (u8)gal_wide_(ts, beg, end);
        gal_raw *r = NEW(t, 1, gal_raw);
        r->ts = ts;
        r->beg = beg;
        r->end = end;
        r->name = name;
        d->v.kind = GAL_V_DATA;
        d->v.p = r;
        return 1;
    }
    i32 prop = gal_propfind_(name), sh = -1;
    if (prop < 0) {
        sh = gal_shfind_(name);
        if (sh < 0) return 0;
    }
    i32 lh[24], nl = 1;
    if (sh >= 0) nl = gal_shlong_(sh, lh);
    else lh[0] = prop;
    i32 wide = gal_wide_(ts, beg, end);
    if (wide) {
        for (i32 q = 0; q < nl; q++) {
            gal_sval v;
            gal_zero_(&v, (iz)sizeof(v));
            gal_dpush_(t, o, lh[q], imp, v);
            o->v[o->n - 1].wide = (u8)wide;
        }
        return 1;
    }
    if (gal_hasvar_(ts, beg, end)) {
        gal_raw *r = NEW(t, 1, gal_raw);
        r->ts = ts;
        r->beg = beg;
        r->end = end;
        r->name = name;
        for (i32 q = 0; q < nl; q++) {
            gal_sval v;
            gal_zero_(&v, (iz)sizeof(v));
            v.kind = GAL_V_DATA;
            v.p = r;
            gal_dpush_(t, o, lh[q], imp, v);
            o->v[o->n - 1].pending = 1;
            o->v[o->n - 1].sh = (u16)(sh + 1);
        }
        return 1;
    }
    gal_vp p;
    gal_zero_(&p, (iz)sizeof(p));
    p.t = t;
    p.cx = cx;
    p.ts = ts;
    p.i = beg;
    p.end = end;
    if (sh >= 0) return gal_pshorthand_(&p, sh, imp, o);
    gal_sval v;
    if (!gal_pvalue_(&p, prop, &v)) return 0;
    gal_dpush_(t, o, prop, imp, v);
    return 1;
}
