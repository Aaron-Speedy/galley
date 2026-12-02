#!/bin/sh
# Amalgamate src/ into galley.h. The order is the order of the list.
cd "$(dirname "$0")/.." || exit 1
parts="api.h api_html.h api_css.h api_style.h api_layout.h api_end.h core.c doc.c entities.inc html.c css.c values.c ext.c select.c props.c compute.c style.c layout_tree.c layout_text.c layout_block.c layout_multicol.c layout_main.c layout_flex.c layout_grid.c layout_table.c hosted.c tail.c"
out=galley.h.new
: > $out
for p in $parts; do
    [ -f src/$p ] || continue
    cat src/$p >> $out
done
mv $out galley.h
