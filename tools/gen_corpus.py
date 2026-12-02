#!/usr/bin/env python3
"""gen_corpus.py: write the focused layout test pages under tests/layout/.

Each page is (area, name, css, body). Pages link ../ahem.css (Ahem at 10px,
line-height normal, which is 1em for Ahem) and otherwise keep the UA
defaults (body margin 8px and so on) unless their css says otherwise.
Pages carry no script. Rerun after editing; it rewrites every generated
page (hand-written and WPT pages live elsewhere and are left alone).
"""

import os

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(REPO, "tests", "layout")

PAGES = []


def page(area, name, css, body, title=None):
    PAGES.append((area, name, css, body, title or name.replace("-", " ")))


B = "background:silver"

# ---------------------------------------------------------------------
# block: the box model, widths, heights, margins, collapsing
# ---------------------------------------------------------------------
A = "block"
page(A, "auto-width", "div{height:20px;background:silver}", "<div></div>")
page(A, "fixed-width", "div{width:200px;height:20px}", "<div></div>")
page(A, "padding-border", "div{width:100px;height:30px;padding:5px 10px 15px 20px;border:3px solid}",
     "<div></div>")
page(A, "padding-border-auto-width", "div{padding:5px 7px;border-width:1px 2px 3px 4px;border-style:solid}",
     "<div>X</div>")
page(A, "border-styles-none", "div{border:5px none;width:50px;height:10px}"
     ".a{border-style:solid none}", "<div></div><div class=a></div>")
page(A, "box-sizing-border", "div{box-sizing:border-box;width:100px;height:50px;padding:10px;border:5px solid}",
     "<div></div>")
page(A, "box-sizing-overconstrained", "div{box-sizing:border-box;width:10px;height:10px;padding:10px;border:5px solid}",
     "<div></div>")
page(A, "margin-auto-center", "div{width:200px;height:10px;margin:0 auto}", "<div></div>")
page(A, "margin-auto-left", "div{width:200px;height:10px;margin-left:auto}", "<div></div>")
page(A, "margin-auto-overconstrained", "div{width:200px;height:10px;margin-left:30px;margin-right:30px}"
     "section{width:100px}", "<section><div></div></section>")
page(A, "negative-margin", "div{height:10px}.a{margin:-5px 20px 0 -8px}",
     "<div class=a></div><div></div>")
page(A, "percent-width", "section{width:400px}div{width:50%;height:10px;padding-left:10%}",
     "<section><div></div></section>")
page(A, "percent-margin-padding", "section{width:300px}div{margin:10% 5%;padding:5% 0;height:10px}",
     "<section><div></div></section>")
page(A, "percent-height-definite", "section{height:200px}div{height:25%}", "<section><div>X</div></section>")
page(A, "percent-height-auto-parent", "div{height:50%}", "<section><div>X</div></section>")
page(A, "min-width", "div{width:50px;min-width:120px;height:10px}", "<div></div>")
page(A, "max-width", "div{max-width:150px;height:10px}", "<div></div>")
page(A, "min-max-width-conflict", "div{width:50px;min-width:200px;max-width:100px;height:10px}", "<div></div>")
page(A, "min-height", "div{min-height:50px}", "<div>X</div>")
page(A, "max-height", "div{max-height:15px}", "<div>X<br>X<br>X</div>")
page(A, "height-content", "", "<div>X<br>XX<br>XXX</div>")
page(A, "nested-padding", "div{padding:10px;border:1px solid}", "<div><div><div>XX</div></div></div>")
page(A, "collapse-siblings", "p{margin:20px 0}", "<p>X</p><p>X</p>")
page(A, "collapse-siblings-neg", ".a{margin-bottom:30px}.b{margin-top:-10px}", "<div class=a>X</div><div class=b>X</div>")
page(A, "collapse-siblings-both-neg", ".a{margin-bottom:-30px}.b{margin-top:-10px}", "<div class=a>X</div><div class=b>X</div>")
page(A, "collapse-parent-first-child", "section{margin-top:10px}div{margin-top:30px}",
     "<section><div>X</div></section>")
page(A, "collapse-parent-last-child", "section{margin-bottom:10px}div{margin-bottom:30px}",
     "<section><div>X</div></section><p>after</p>")
page(A, "no-collapse-border", "section{margin-top:10px;border-top:1px solid}div{margin-top:30px}",
     "<section><div>X</div></section>")
page(A, "no-collapse-padding", "section{margin-top:10px;padding-top:1px}div{margin-top:30px}",
     "<section><div>X</div></section>")
page(A, "collapse-through-empty", ".e{margin:20px 0}", "<div>X</div><div class=e></div><div>X</div>")
page(A, "collapse-through-empty-neg", ".e{margin:20px 0 -15px}", "<div>X</div><div class=e></div><div>X</div>")
page(A, "collapse-empty-with-height", ".e{margin:20px 0;height:5px}", "<div>X</div><div class=e></div><div>X</div>")
page(A, "collapse-body-child", "body{margin:0}div{margin-top:25px}", "<div>X</div>")
page(A, "collapse-chain", "div{margin-top:10px}.c{margin-top:40px}",
     "<div><div><div class=c>X</div></div></div>")
page(A, "collapse-min-height-parent", "section{min-height:50px}div{margin-bottom:30px}",
     "<section><div>X</div></section><div>Y</div>")
page(A, "collapse-height-parent", "section{height:50px}div{margin-bottom:30px}",
     "<section><div>X</div></section><div>Y</div>")
page(A, "bfc-overflow-no-collapse", "section{overflow:hidden;margin-top:10px}div{margin-top:30px}",
     "<section><div>X</div></section>")
page(A, "display-none", ".n{display:none}", "<div>A</div><div class=n>B</div><div>C</div>")
page(A, "anonymous-block", "", "<div>XX<div>YY</div>ZZ</div>")
page(A, "anonymous-block-span", "span{border:1px solid}", "<div><span>XX<div>YY</div>ZZ</span></div>")
page(A, "body-margin-ua", "", "<div>X</div>")
page(A, "html-padding", "html{padding:10px}body{margin:5px}", "<div>X</div>")
page(A, "em-rem-units", "html{font-size:10px}section{font-size:20px}div{width:5em;height:2rem;margin-left:1em}",
     "<section><div></div></section>")
page(A, "vw-vh-units", "div{width:50vw;height:10vh}", "<div></div>")
page(A, "calc-width", "section{width:400px}div{width:calc(50% - 20px);height:calc(1em + 5px)}",
     "<section><div></div></section>")
page(A, "min-max-clamp", "section{width:400px}div{height:10px}.a{width:min(50%,150px)}"
     ".b{width:max(10%,150px)}.c{width:clamp(100px,80%,250px)}",
     "<section><div class=a></div><div class=b></div><div class=c></div></section>")
page(A, "width-fit-content", "div{width:fit-content;border:1px solid}", "<div>XX XXX</div>")
page(A, "width-min-content", "div{width:min-content;border:1px solid}", "<div>XX XXXX X</div>")
page(A, "width-max-content", "section{width:50px}div{width:max-content;border:1px solid}",
     "<section><div>XX XXXX X</div></section>")
page(A, "overflow-content-taller", "div{height:20px;overflow:hidden}p{height:100px}",
     "<div><p></p></div><div>after</div>")
page(A, "hr-ua", "", "<div>X</div><hr><div>X</div>")
page(A, "nested-auto-margins", "section{width:300px;margin:0 auto}div{width:100px;margin-left:auto}",
     "<section><div>X</div></section>")
page(A, "inline-block-in-block", "span{display:inline-block;width:50px;height:30px}",
     "<div><span></span></div>")

# ---------------------------------------------------------------------
# inline: line boxes, breaking, white-space, alignment
# ---------------------------------------------------------------------
A = "inline"
page(A, "single-line", "", "<div>XX XXX X</div>")
page(A, "wrap-words", "div{width:100px}", "<div>XXX XXX XXX XXX XXX XXX</div>")
page(A, "wrap-exact-fit", "div{width:70px}", "<div>XXX XXX XXX XXX</div>")
page(A, "wrap-long-word", "div{width:50px}", "<div>XX XXXXXXXXX XX</div>")
page(A, "overflow-wrap-anywhere", "div{width:50px;overflow-wrap:anywhere}", "<div>XX XXXXXXXXX XX</div>")
page(A, "word-break-all", "div{width:50px;word-break:break-all}", "<div>XX XXXXXXXXX XX</div>")
page(A, "spaces-collapse", "", "<div>XX     XX \n\n  XX</div>")
page(A, "leading-trailing-space", "div{border:1px solid}", "<div>   XX XX   </div>")
page(A, "white-space-pre", "div{white-space:pre}", "<div>XX   XX\n  X\n\nXXX</div>")
page(A, "white-space-pre-wrap", "div{white-space:pre-wrap;width:60px}", "<div>XX   XX  XXXX\nX  X</div>")
page(A, "white-space-pre-line", "div{white-space:pre-line;width:60px}", "<div>XX   XX  XXXX\nX     X</div>")
page(A, "white-space-nowrap", "div{white-space:nowrap;width:50px}", "<div>XX XX XX XX</div>")
page(A, "br", "", "<div>XX<br>X<br><br>XXX</div>")
page(A, "text-align-center", "div{text-align:center;width:200px}", "<div>XX XX<br>X</div>")
page(A, "text-align-right", "div{text-align:right;width:200px}", "<div>XX XX<br>X</div>")
page(A, "text-align-justify", "div{text-align:justify;width:105px}", "<div>XX X XXX XX X XX XXXX X</div>")
page(A, "text-align-end", "div{text-align:end;width:150px}", "<div>XXX</div>")
page(A, "text-indent", "div{text-indent:30px;width:100px}", "<div>XX XX XX XX XX XX</div>")
page(A, "text-indent-percent", "div{text-indent:10%;width:200px}", "<div>XX XX</div>")
page(A, "span-in-line", "span{color:blue}", "<div>XX <span>YY ZZ</span> WW</div>")
page(A, "span-padding-border", "span{padding:5px;border:2px solid;margin:0 7px}",
     "<div>XX <span>YY</span> ZZ</div>")
page(A, "span-split-lines", "div{width:60px}span{border:1px solid;padding:0 3px}",
     "<div>XX <span>YY ZZ WW VV</span> UU</div>")
page(A, "nested-spans", "b{padding-left:5px}i{padding-right:5px}", "<div>A<b>B<i>C</i>D</b>E</div>")
page(A, "line-height-px", "div{line-height:30px}", "<div>XX<br>XX</div>")
page(A, "line-height-number", "div{line-height:2.5}", "<div>XX<br>XX</div>")
page(A, "line-height-percent", "div{line-height:150%;font-size:20px}", "<div>XX<br>XX</div>")
page(A, "line-height-small", "div{line-height:4px}", "<div>XX<br>XX</div>")
page(A, "mixed-font-sizes", "span{font-size:30px}", "<div>XX<span>YY</span>XX</div>")
page(A, "mixed-font-sizes-lh", "div{line-height:1}span{font-size:30px}", "<div>XX<span>YY</span>XX</div>")
page(A, "vertical-align-top", "span{font-size:30px}b{vertical-align:top}",
     "<div>X<span>Y</span><b>Z</b></div>")
page(A, "vertical-align-bottom", "span{font-size:30px}b{vertical-align:bottom}",
     "<div>X<span>Y</span><b>Z</b></div>")
page(A, "vertical-align-middle", "span{font-size:30px}b{vertical-align:middle}",
     "<div>X<span>Y</span><b>Z</b></div>")
page(A, "vertical-align-length", "b{vertical-align:7px}", "<div>XX<b>Y</b>XX</div>")
page(A, "vertical-align-sub-super", "", "<div>XX<sub>Y</sub>XX<sup>Z</sup></div>")
page(A, "vertical-align-text-top", "span{font-size:30px}b{vertical-align:text-top}",
     "<div><span>X<b>Z</b></span></div>")
page(A, "inline-block-baseline", "span{display:inline-block;width:40px;border:1px solid}",
     "<div>XX<span>Y<br>Y</span>XX</div>")
page(A, "inline-block-empty-baseline", "span{display:inline-block;width:40px;height:30px;background:silver}",
     "<div>XX<span></span>XX</div>")
page(A, "inline-block-margins", "span{display:inline-block;margin:10px 5px;padding:3px}",
     "<div>XX<span>Y</span>XX</div>")
page(A, "inline-block-wrap", "div{width:100px}span{display:inline-block;width:40px;height:10px}",
     "<div><span></span> <span></span> <span></span> <span></span></div>")
page(A, "inline-block-shrink", "span{display:inline-block;border:1px solid}", "<div><span>XX XXX</span></div>")
page(A, "letter-spacing", "div{letter-spacing:3px}", "<div>XXX XX</div>")
page(A, "word-spacing", "div{word-spacing:10px}", "<div>XX XX XX</div>")
page(A, "empty-span", "span{padding:0 5px;border:1px solid}", "<div>X<span></span>X</div>")
page(A, "empty-line-box", "", "<div><span></span></div><div>X</div>")
page(A, "tab-pre", "div{white-space:pre;tab-size:4}", "<div>X\tY\n\tZ</div>")
page(A, "font-size-keywords", "", "<div style='font-size:small'>X</div><div style='font-size:large'>X</div>"
     "<div style='font-size:xx-large'>X</div><div style='font-size:smaller'>X</div>")
page(A, "hyphen-break", "div{width:50px}", "<div>XXX-XXX-XXX</div>")
page(A, "nbsp-no-break", "div{width:50px}", "<div>XX&nbsp;XX&nbsp;XX XX</div>")
page(A, "text-transform", "div{text-transform:uppercase}", "<div>xx xxx</div>")
page(A, "inline-padding-vertical", "span{padding:10px 0;border:1px solid}", "<div>XX<span>YY</span></div><div>after</div>")

# ---------------------------------------------------------------------
# float
# ---------------------------------------------------------------------
A = "float"
FL = ".f{float:left;width:50px;height:50px}.r{float:right;width:50px;height:50px}"
page(A, "left", FL, "<div class=f></div><div>XX XX</div>")
page(A, "right", FL, "<div class=r></div><div>XX XX</div>")
page(A, "left-right", FL, "<div class=f></div><div class=r></div><div>XX XX</div>")
page(A, "two-left", FL, "<div class=f></div><div class=f></div><div>XX</div>")
page(A, "stack-wrap", "section{width:120px}" + FL,
     "<section><div class=f></div><div class=f></div><div class=f></div></section>")
page(A, "clear-left", FL + ".c{clear:left}", "<div class=f></div><div class=c>XX</div>")
page(A, "clear-right", FL + ".c{clear:right}", "<div class=r></div><div class=f style='height:20px'></div><div class=c>XX</div>")
page(A, "clear-both", FL + ".c{clear:both}", "<div class=f></div><div class=r style='height:80px'></div><div class=c>XX</div>")
page(A, "clear-margin", FL + ".c{clear:left;margin-top:20px}", "<div class=f></div><div class=c>XX</div>")
page(A, "clear-margin-large", FL + ".c{clear:left;margin-top:80px}", "<div class=f></div><div class=c>XX</div>")
page(A, "text-wrap-around", "section{width:150px}" + FL,
     "<section><div class=f></div>XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX</section>")
page(A, "text-wrap-around-right", "section{width:150px}" + FL,
     "<section><div class=r></div>XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX</section>")
page(A, "text-wrap-both", "section{width:200px}" + FL,
     "<section><div class=f></div><div class=r></div>XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX</section>")
page(A, "shrink-to-fit", ".f{float:left;border:1px solid}", "<div class=f>XX XXX</div>")
page(A, "shrink-to-fit-wrap", "section{width:100px}.f{float:left;border:1px solid}",
     "<section><div class=f>XX XXX XXXX XX X</div></section>")
page(A, "float-margins", ".f{float:left;width:50px;height:50px;margin:10px 20px}",
     "<div class=f></div><div class=f></div><div>X</div>")
page(A, "float-negative-margin", ".f{float:left;width:50px;height:50px;margin-right:-30px}",
     "<div class=f></div><div class=f></div>")
page(A, "float-in-inline", FL, "<div>XX <span><div class=f></div>YY</span> ZZ</div>")
page(A, "float-after-text", FL, "<div>XX XX <div class=f></div>YY</div>")
page(A, "float-too-wide-drops", "section{width:150px}.f{float:left;width:100px;height:20px}",
     "<section><div class=f></div><div class=f></div></section>")
page(A, "float-taller-than-parent", FL, "<section><div class=f style='height:100px'></div>X</section><div>after</div>")
page(A, "bfc-avoids-float", FL + ".b{overflow:hidden;border:1px solid}",
     "<div class=f></div><div class=b>XX XX</div>")
page(A, "bfc-avoids-float-width", FL + ".b{overflow:hidden;width:100px;height:20px}",
     "<div class=f></div><div class=b></div>")
page(A, "bfc-flow-root-contains", FL + ".b{display:flow-root;border:1px solid}",
     "<div class=b><div class=f></div>X</div>")
page(A, "block-ignores-float", FL + ".b{border:1px solid}", "<div class=f></div><div class=b>XX</div>")
page(A, "float-ordering-top", ".f{float:left;width:100px;height:30px}.r{float:right;width:100px;height:60px}",
     "<div class=r></div><div class=f></div><div class=f></div>")
page(A, "float-not-higher-than-previous", "section{width:200px}.a{float:left;width:150px;height:50px}"
     ".b{float:right;width:100px;height:20px}.c{float:left;width:40px;height:20px}",
     "<section><div class=a></div><div class=b></div><div class=c></div></section>")
page(A, "float-percent-width", "section{width:400px}.f{float:left;width:25%;height:10px}",
     "<section><div class=f></div><div class=f></div></section>")
page(A, "float-inline-content-flow", "section{width:200px}.f{float:right;width:80px;height:25px}",
     "<section>XXXX XXXX XXXX<div class=f></div> XXXX XXXX XXXX XXXX</section>")
page(A, "float-clear-in-bfc", FL + ".c{clear:both}.b{overflow:hidden}",
     "<div class=f style='height:100px'></div><div class=b><div class=c>X</div></div>")
page(A, "float-margin-collapse-interaction", FL + "p{margin:30px 0}", "<div class=f></div><p>X</p>")
page(A, "float-with-text-inside", ".f{float:left;width:60px}", "<div class=f>XX XX XX XX</div><div>YY</div>")
page(A, "float-right-stack", ".r{float:right;width:60px;height:20px;margin-left:5px}",
     "<div class=r></div><div class=r></div><div class=r></div>")
page(A, "inline-block-next-to-float", FL + "span{display:inline-block;width:80px;height:20px}",
     "<div><div class=f></div><span></span><span></span></div>")
page(A, "float-auto-height-parent-zero", FL, "<section style='border:1px solid'><div class=f></div></section>")
page(A, "float-clear-after-floats-stack", FL + ".c{clear:left;height:10px}",
     "<div class=f></div><div class=f style='height:80px'></div><div class=c></div>")
page(A, "float-line-shortening-multiple", "section{width:200px}.f{float:left;width:50px;height:15px;clear:left}",
     "<section><div class=f></div><div class=f style='width:100px'></div>XX XX XX XX XX XX XX XX XX XX XX</section>")

# ---------------------------------------------------------------------
# position
# ---------------------------------------------------------------------
A = "position"
CB = "section{position:relative;width:300px;height:200px;border:2px solid;padding:10px;margin:20px}"
page(A, "relative-offset", "div{position:relative;left:10px;top:20px}", "<div>X</div><div>Y</div>")
page(A, "relative-right-bottom", "div{position:relative;right:10px;bottom:20px}", "<div>X</div>")
page(A, "relative-conflict", "div{position:relative;left:10px;right:50px;top:5px;bottom:50px}", "<div>X</div>")
page(A, "relative-percent", "section{width:400px;height:100px}div{position:relative;left:10%;top:10%}",
     "<section><div>X</div></section>")
page(A, "relative-inline", "span{position:relative;top:5px;left:5px}", "<div>XX <span>YY</span> ZZ</div>")
page(A, "abs-top-left", CB + "div{position:absolute;top:10px;left:20px;width:50px;height:50px}",
     "<section><div></div></section>")
page(A, "abs-bottom-right", CB + "div{position:absolute;bottom:10px;right:20px;width:50px;height:50px}",
     "<section><div></div></section>")
page(A, "abs-stretch", CB + "div{position:absolute;inset:10px 20px}", "<section><div></div></section>")
page(A, "abs-stretch-margins", CB + "div{position:absolute;inset:10px;margin:5px 15px}",
     "<section><div></div></section>")
page(A, "abs-auto-margins-center", CB + "div{position:absolute;inset:0;width:100px;height:50px;margin:auto}",
     "<section><div></div></section>")
page(A, "abs-auto-margin-left", CB + "div{position:absolute;left:0;right:0;width:100px;height:50px;margin-left:auto}",
     "<section><div></div></section>")
page(A, "abs-shrink-to-fit", CB + "div{position:absolute;top:0;left:0;border:1px solid}",
     "<section><div>XX XXX</div></section>")
page(A, "abs-shrink-to-fit-right", CB + "div{position:absolute;top:0;right:0;border:1px solid}",
     "<section><div>XX XXX</div></section>")
page(A, "abs-shrink-to-fit-wrap", CB + "div{position:absolute;top:0;left:250px}",
     "<section><div>XX XXX XXXX</div></section>")
page(A, "abs-static-position", CB + "div{position:absolute;width:30px;height:30px}",
     "<section>X<div></div>Y<p>para</p></section>")
page(A, "abs-static-position-block", CB + "div{position:absolute;width:30px;height:30px}",
     "<section><p>first</p><div></div><p>second</p></section>")
page(A, "abs-static-left-only-top", CB + "div{position:absolute;top:5px;width:30px;height:30px}",
     "<section><p>first</p><div></div></section>")
page(A, "abs-percent", CB + "div{position:absolute;left:10%;top:10%;width:50%;height:25%}",
     "<section><div></div></section>")
page(A, "abs-height-from-insets", CB + "div{position:absolute;top:10px;bottom:30px;left:0;width:20px}",
     "<section><div></div></section>")
page(A, "abs-overconstrained", CB + "div{position:absolute;left:10px;right:10px;width:50px;height:10px}",
     "<section><div></div></section>")
page(A, "abs-in-relative-inline", "span{position:relative}div{position:absolute;left:0;top:0;width:10px;height:10px}",
     "<p>XX <span>YY<div></div></span></p>")
page(A, "abs-initial-cb", "div{position:absolute;bottom:0;right:0;width:50px;height:50px}",
     "<p>X</p><div></div>")
page(A, "abs-nested", CB + "article{position:absolute;left:30px;top:30px;width:100px;height:100px;padding:5px}"
     "div{position:absolute;right:0;bottom:0;width:10px;height:10px}",
     "<section><article><div></div></article></section>")
page(A, "abs-skips-static-ancestor", CB + "article{margin:30px}div{position:absolute;left:0;top:0;width:10px;height:10px}",
     "<section><article><div></div></article></section>")
page(A, "abs-transform-cb", "section{transform:translate(0);margin:40px;width:200px;height:100px}"
     "div{position:absolute;left:5px;top:5px;width:10px;height:10px}",
     "<section><div></div></section>")
page(A, "abs-min-max", CB + "div{position:absolute;left:0;right:0;max-width:100px;min-height:40px}",
     "<section><div>X</div></section>")
page(A, "abs-box-sizing", CB + "div{position:absolute;left:0;top:0;width:100px;height:50px;padding:10px;border:5px solid;box-sizing:border-box}",
     "<section><div></div></section>")
page(A, "abs-content-height", CB + "div{position:absolute;left:0;top:0;width:50px}",
     "<section><div>XX XX XX XX</div></section>")
page(A, "fixed-viewport", "body{height:2000px}div{position:fixed;right:10px;bottom:10px;width:50px;height:50px}",
     "<div></div>")
page(A, "fixed-ignores-relative", CB + "div{position:fixed;left:0;top:0;width:20px;height:20px}",
     "<section><div></div></section>")
page(A, "fixed-percent", "div{position:fixed;left:25%;top:50%;width:10%;height:10%}", "<div></div>")
page(A, "sticky-as-relative", "div{position:sticky;top:10px}", "<p>X</p><div>sticky</div><p>Y</p>",
     title="sticky: at scroll 0 with the element in view, sticky offsets do nothing")
page(A, "sticky-left", "div{position:sticky;left:30px}", "<div>sticky</div>",
     title="sticky: at scroll 0, left inset applies only if the box would be left of it")
page(A, "abs-z-and-order", CB + "div{position:absolute;width:20px;height:20px}.a{left:0}.b{left:30px;z-index:5}",
     "<section><div class=b></div><div class=a></div></section>")
page(A, "abs-inline-container-split", "span{position:relative;border:1px solid}"
     "div{position:absolute;left:0;top:0;right:0;bottom:0;background:silver}p{width:60px}",
     "<p>XX <span>YY ZZ WW<div></div></span></p>")
page(A, "abs-right-auto-width-overflow", CB + "div{position:absolute;right:0;top:0}",
     "<section><div>XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX</div></section>")
page(A, "relative-on-block-children", "section{position:relative;top:10px}", "<section><div>X</div><div>Y</div></section>")

# ---------------------------------------------------------------------
# flex
# ---------------------------------------------------------------------
A = "flex"
FX = "section{display:flex;width:300px;border:1px solid}"
page(A, "row-basic", FX, "<section><div>XX</div><div>YYY</div><div>Z</div></section>")
page(A, "row-fixed", FX + "div{width:50px;height:30px}", "<section><div></div><div></div></section>")
page(A, "grow-equal", FX + "div{flex:1}", "<section><div>X</div><div>XXX</div></section>")
page(A, "grow-ratio", FX + "div{flex-grow:1;flex-basis:0}.b{flex-grow:2}",
     "<section><div>X</div><div class=b>X</div></section>")
page(A, "grow-from-content", FX + "div{flex-grow:1}", "<section><div>X</div><div>XXXX</div></section>")
page(A, "shrink", FX + "div{width:200px;flex-shrink:1}", "<section><div></div><div></div></section>")
page(A, "shrink-weighted", FX + "div{width:200px}.b{flex-shrink:3}", "<section><div></div><div class=b></div></section>")
page(A, "shrink-zero", FX + "div{width:200px;height:10px;flex-shrink:0}", "<section><div></div><div></div></section>")
page(A, "basis-px", FX + "div{flex:0 0 70px}", "<section><div>X</div><div>X</div></section>")
page(A, "basis-percent", FX + "div{flex:0 0 25%}", "<section><div>X</div><div>X</div></section>")
page(A, "min-width-auto", FX + "div{flex:1 1 0;}", "<section><div>XXXXXXXXXXXXXXXXXXXXX</div><div>X</div></section>")
page(A, "min-width-zero", FX + "div{flex:1 1 0;min-width:0}", "<section><div>XXXXXXXXXXXXXXXXXXXXXXX</div><div>X</div></section>")
page(A, "max-width-clamp", FX + "div{flex:1}.a{max-width:50px}", "<section><div class=a>X</div><div>X</div></section>")
page(A, "min-width-clamp", FX + "div{flex:1 1 0}.a{min-width:200px}", "<section><div class=a>X</div><div>X</div></section>")
page(A, "justify-center", FX + "section{justify-content:center}div{width:50px}", "<section><div>X</div><div>X</div></section>")
page(A, "justify-end", FX + "section{justify-content:flex-end}div{width:50px}", "<section><div>X</div><div>X</div></section>")
page(A, "justify-space-between", FX + "section{justify-content:space-between}div{width:50px}",
     "<section><div>X</div><div>X</div><div>X</div></section>")
page(A, "justify-space-around", FX + "section{justify-content:space-around}div{width:50px}",
     "<section><div>X</div><div>X</div><div>X</div></section>")
page(A, "justify-space-evenly", FX + "section{justify-content:space-evenly}div{width:50px}",
     "<section><div>X</div><div>X</div><div>X</div></section>")
page(A, "align-stretch", FX + "section{height:100px}", "<section><div>X</div><div>XX<br>XX</div></section>")
page(A, "align-center", FX + "section{height:100px;align-items:center}", "<section><div>X</div><div>XX<br>XX</div></section>")
page(A, "align-end", FX + "section{height:100px;align-items:flex-end}", "<section><div>X</div><div>XX<br>XX</div></section>")
page(A, "align-baseline", FX + "section{align-items:baseline}.b{font-size:30px}.c{padding-top:15px}",
     "<section><div>X</div><div class=b>X</div><div class=c>X</div></section>")
page(A, "align-self", FX + "section{height:100px}.a{align-self:center}.b{align-self:flex-end}",
     "<section><div class=a>X</div><div class=b>X</div><div>X</div></section>")
page(A, "align-stretch-fixed-height", FX + "section{height:100px}div{height:30px}", "<section><div>X</div></section>")
page(A, "auto-margins", FX + "div{width:50px;height:20px}.a{margin-left:auto}",
     "<section><div></div><div class=a></div></section>")
page(A, "auto-margins-center", FX + "section{height:100px}div{width:50px;height:20px;margin:auto}",
     "<section><div></div></section>")
page(A, "wrap", FX + "section{flex-wrap:wrap}div{width:120px;height:20px}",
     "<section><div></div><div></div><div></div><div></div><div></div></section>")
page(A, "wrap-reverse", FX + "section{flex-wrap:wrap-reverse}div{width:120px;height:20px}",
     "<section><div></div><div></div><div></div></section>")
page(A, "wrap-align-content", FX + "section{flex-wrap:wrap;height:200px;align-content:center}div{width:120px;height:20px}",
     "<section><div></div><div></div><div></div></section>")
page(A, "wrap-align-content-between", FX + "section{flex-wrap:wrap;height:200px;align-content:space-between}div{width:120px;height:20px}",
     "<section><div></div><div></div><div></div><div></div><div></div></section>")
page(A, "wrap-stretch-lines", FX + "section{flex-wrap:wrap;height:200px}div{width:120px}",
     "<section><div>X</div><div>X</div><div>X</div></section>")
page(A, "wrap-grow", FX + "section{flex-wrap:wrap}div{flex:1 0 120px;height:20px}",
     "<section><div></div><div></div><div></div></section>")
page(A, "gap", FX + "section{gap:10px 20px;flex-wrap:wrap}div{width:80px;height:20px}",
     "<section><div></div><div></div><div></div><div></div></section>")
page(A, "row-reverse", FX + "section{flex-direction:row-reverse}div{width:50px}",
     "<section><div>A</div><div>B</div></section>")
page(A, "column", "section{display:flex;flex-direction:column;width:300px;border:1px solid}",
     "<section><div>XX</div><div>YYY</div></section>")
page(A, "column-grow", "section{display:flex;flex-direction:column;height:200px;width:100px}div{flex:1}.b{flex:3}",
     "<section><div>X</div><div class=b>X</div></section>")
page(A, "column-shrink", "section{display:flex;flex-direction:column;height:100px}div{height:80px}",
     "<section><div>X</div><div>X</div></section>")
page(A, "column-align-center", "section{display:flex;flex-direction:column;align-items:center;width:300px}",
     "<section><div>XX</div><div>YYYY</div></section>")
page(A, "column-reverse", "section{display:flex;flex-direction:column-reverse;height:100px}",
     "<section><div>A</div><div>B</div></section>")
page(A, "column-wrap", "section{display:flex;flex-direction:column;flex-wrap:wrap;height:50px;width:300px}div{height:20px;width:40px}",
     "<section><div></div><div></div><div></div><div></div></section>")
page(A, "order", FX + "div{width:40px}.a{order:2}.b{order:-1}",
     "<section><div class=a>A</div><div>B</div><div class=b>C</div></section>")
page(A, "nested", FX + "article{display:flex;flex:1;flex-direction:column}div{flex:1}",
     "<section><article><div>X</div><div>Y</div></article><div>Z</div></section>")
page(A, "inline-flex", "span{display:inline-flex;border:1px solid}b{padding:0 5px}",
     "<div>XX <span><b>A</b><b>B</b></span> YY</div>")
page(A, "text-items-anonymous", FX, "<section>XX<div>YY</div>ZZ</section>")
page(A, "abspos-child", FX + "section{position:relative;height:50px}.a{position:absolute;right:0;top:0;width:10px;height:10px}",
     "<section><div>X</div><div class=a></div><div>Y</div></section>")
page(A, "percent-height-child", FX + "section{height:100px}div{height:50%}", "<section><div>X</div></section>")
page(A, "flex-item-padding-border", FX + "div{flex:1;padding:0 10px;border-left:5px solid}",
     "<section><div>X</div><div>X</div></section>")
page(A, "flex-basis-content", FX + "div{flex-basis:content;width:200px}", "<section><div>XX</div></section>")
page(A, "flex-none", FX + "div{flex:none;width:400px}", "<section><div>X</div></section>")
page(A, "intrinsic-container", "section{display:flex;float:left;border:1px solid}div{padding:0 5px}",
     "<section><div>XX XX</div><div>YYY</div></section>")
page(A, "column-percent-in-definite", "section{display:flex;flex-direction:column;height:200px}div{flex-basis:25%}",
     "<section><div>X</div><div>Y</div></section>")

# ---------------------------------------------------------------------
# grid
# ---------------------------------------------------------------------
A = "grid"
GD = "section{display:grid;width:400px;border:1px solid}"
page(A, "px-columns", GD + "section{grid-template-columns:100px 50px 150px}",
     "<section><div>A</div><div>B</div><div>C</div><div>D</div></section>")
page(A, "fr-columns", GD + "section{grid-template-columns:1fr 2fr 1fr}",
     "<section><div>A</div><div>B</div><div>C</div></section>")
page(A, "fr-with-fixed", GD + "section{grid-template-columns:100px 1fr 1fr}",
     "<section><div>A</div><div>B</div><div>C</div></section>")
page(A, "percent-columns", GD + "section{grid-template-columns:25% 50%}", "<section><div>A</div><div>B</div></section>")
page(A, "auto-columns-content", GD + "section{grid-template-columns:auto auto}",
     "<section><div>XX</div><div>XXXXXX</div></section>")
page(A, "auto-and-fr", GD + "section{grid-template-columns:auto 1fr}", "<section><div>XXX</div><div>X</div></section>")
page(A, "minmax", GD + "section{grid-template-columns:minmax(100px,200px) 1fr}",
     "<section><div>A</div><div>B</div></section>")
page(A, "minmax-auto", GD + "section{grid-template-columns:minmax(50px,auto) minmax(50px,auto)}",
     "<section><div>XX</div><div>XXXXXXXXX</div></section>")
page(A, "repeat", GD + "section{grid-template-columns:repeat(4,1fr)}",
     "<section><div>A</div><div>B</div><div>C</div><div>D</div><div>E</div></section>")
page(A, "repeat-auto-fill", GD + "section{grid-template-columns:repeat(auto-fill,90px)}",
     "<section><div>A</div><div>B</div><div>C</div><div>D</div><div>E</div></section>")
page(A, "repeat-auto-fit", GD + "section{grid-template-columns:repeat(auto-fit,minmax(90px,1fr))}",
     "<section><div>A</div><div>B</div></section>")
page(A, "rows-explicit", GD + "section{grid-template-columns:1fr 1fr;grid-template-rows:30px 50px}",
     "<section><div>A</div><div>B</div><div>C</div><div>D</div><div>E</div></section>")
page(A, "auto-rows", GD + "section{grid-template-columns:1fr;grid-auto-rows:25px}",
     "<section><div>A</div><div>B</div><div>C</div></section>")
page(A, "rows-fr-definite-height", GD + "section{height:300px;grid-template-rows:1fr 2fr}",
     "<section><div>A</div><div>B</div></section>")
page(A, "gap", GD + "section{grid-template-columns:1fr 1fr 1fr;gap:10px 20px}",
     "<section><div>A</div><div>B</div><div>C</div><div>D</div></section>")
page(A, "place-by-line", GD + "section{grid-template-columns:repeat(3,100px);grid-template-rows:repeat(3,30px)}"
     ".a{grid-column:2;grid-row:3}.b{grid-column:1/3;grid-row:1}",
     "<section><div class=a>A</div><div class=b>B</div><div>C</div></section>")
page(A, "place-span", GD + "section{grid-template-columns:repeat(4,1fr)}.a{grid-column:span 3}.b{grid-row:span 2}",
     "<section><div class=a>A</div><div class=b>B</div><div>C</div><div>D</div><div>E</div></section>")
page(A, "place-negative-lines", GD + "section{grid-template-columns:repeat(3,1fr)}.a{grid-column:1/-1}.b{grid-column:-2}",
     "<section><div class=a>A</div><div class=b>B</div></section>")
page(A, "named-lines", GD + "section{grid-template-columns:[a] 100px [b] 100px [c] 100px [d]}"
     ".x{grid-column:b/d}", "<section><div class=x>X</div><div>Y</div></section>")
page(A, "template-areas", GD + "section{grid-template-columns:100px 1fr;grid-template-rows:30px 50px 20px;"
     "grid-template-areas:'h h' 's m' 'f f'}.h{grid-area:h}.s{grid-area:s}.m{grid-area:m}.f{grid-area:f}",
     "<section><div class=f>F</div><div class=m>M</div><div class=s>S</div><div class=h>H</div></section>")
page(A, "auto-flow-column", GD + "section{grid-auto-flow:column;grid-template-rows:20px 20px}",
     "<section><div>A</div><div>B</div><div>C</div><div>D</div><div>E</div></section>")
page(A, "auto-flow-dense", GD + "section{grid-template-columns:repeat(3,1fr);grid-auto-flow:dense}.w{grid-column:span 2}",
     "<section><div class=w>A</div><div class=w>B</div><div>C</div><div>D</div></section>")
page(A, "auto-flow-sparse", GD + "section{grid-template-columns:repeat(3,1fr)}.w{grid-column:span 2}",
     "<section><div class=w>A</div><div class=w>B</div><div>C</div><div>D</div></section>")
page(A, "implicit-columns", GD + "section{grid-template-columns:100px;grid-auto-columns:50px}.a{grid-column:3}",
     "<section><div>A</div><div class=a>B</div></section>")
page(A, "justify-items-center", GD + "section{grid-template-columns:1fr 1fr;justify-items:center}",
     "<section><div>A</div><div>BBB</div></section>")
page(A, "align-items-end", GD + "section{grid-template-columns:1fr 1fr;grid-template-rows:60px;align-items:end}",
     "<section><div>A</div><div>B</div></section>")
page(A, "self-alignment", GD + "section{grid-template-columns:1fr 1fr;grid-template-rows:60px}"
     ".a{justify-self:end;align-self:center}.b{justify-self:start}",
     "<section><div class=a>A</div><div class=b>B</div></section>")
page(A, "justify-content", GD + "section{grid-template-columns:100px 100px;justify-content:space-between}",
     "<section><div>A</div><div>B</div></section>")
page(A, "align-content", GD + "section{height:200px;grid-template-rows:30px 30px;align-content:center}",
     "<section><div>A</div><div>B</div></section>")
page(A, "intrinsic-rows", GD + "section{grid-template-columns:100px 100px}",
     "<section><div>XX XX XX XX XX</div><div>X</div></section>")
page(A, "min-content-track", GD + "section{grid-template-columns:min-content max-content 1fr}",
     "<section><div>XX XXXX</div><div>YY YY</div><div>Z</div></section>")
page(A, "fit-content-track", GD + "section{grid-template-columns:fit-content(60px) fit-content(300px) 1fr}",
     "<section><div>XX XXXX XX</div><div>YY YY</div><div>Z</div></section>")
page(A, "spanning-intrinsic", GD + "section{grid-template-columns:auto auto}.s{grid-column:span 2}",
     "<section><div>X</div><div>X</div><div class=s>XXXXXXXXXXXXXXXXXXXX</div></section>")
page(A, "item-margins", GD + "section{grid-template-columns:1fr 1fr}div{margin:5px 10px}",
     "<section><div>A</div><div>B</div></section>")
page(A, "item-fixed-size", GD + "section{grid-template-columns:1fr 1fr;grid-template-rows:50px}div{width:40px;height:20px}",
     "<section><div>A</div><div>B</div></section>")
page(A, "inline-grid", "span{display:inline-grid;grid-template-columns:30px 30px;border:1px solid}",
     "<div>XX <span><b>A</b><b>B</b></span> YY</div>")
page(A, "grid-shrink-wrap-float", "section{display:grid;float:left;grid-template-columns:auto auto;border:1px solid}",
     "<section><div>XX</div><div>YYY</div></section>")
page(A, "abspos-in-grid", GD + "section{position:relative;grid-template-columns:100px 100px;grid-template-rows:50px 50px}"
     ".a{position:absolute;grid-column:2;grid-row:2;inset:0}",
     "<section><div>A</div><div class=a></div></section>")
page(A, "overlapping-items", GD + "section{grid-template-columns:repeat(3,50px)}.a{grid-area:1/1/3/3}.b{grid-area:2/2/4/4}",
     "<section><div class=a>A</div><div class=b>B</div></section>")
page(A, "fr-less-than-one", GD + "section{grid-template-columns:0.25fr 0.25fr}",
     "<section><div>A</div><div>B</div></section>")
page(A, "column-gap-percent", GD + "section{grid-template-columns:1fr 1fr;column-gap:10%}",
     "<section><div>A</div><div>B</div></section>")
page(A, "nested-grid", GD + "section{grid-template-columns:1fr 1fr}article{display:grid;grid-template-columns:1fr 1fr}",
     "<section><article><div>A</div><div>B</div></article><div>C</div></section>")

# ---------------------------------------------------------------------
# lists and generated content
# ---------------------------------------------------------------------
A = "generated"
page(A, "before-after", "div::before{content:'XX'}div::after{content:'YY'}", "<div>ZZ</div>")
page(A, "before-block", "div::before{content:'X';display:block;height:20px}", "<div>ZZ</div>")
page(A, "after-inline-block", "div::after{content:'';display:inline-block;width:30px;height:15px}", "<div>ZZ</div>")
page(A, "before-float", "div::before{content:'';float:left;width:20px;height:20px}", "<div>ZZ ZZ</div>")
page(A, "counter", "body{counter-reset:c}div::before{counter-increment:c;content:counter(c) '. '}",
     "<div>A</div><div>B</div><div>C</div>")
page(A, "quotes", "", "<div><q>XX</q></div>")
page(A, "ul-markers", "", "<ul><li>XX</li><li>YY</li></ul>")
page(A, "ol-markers", "", "<ol><li>XX</li><li>YY</li><li>ZZ</li></ol>")
page(A, "list-inside", "ul{list-style-position:inside}", "<ul><li>XX</li><li>YY</li></ul>")
page(A, "list-none", "ul{list-style:none;padding:0}", "<ul><li>XX</li><li>YY</li></ul>")
page(A, "nested-lists", "", "<ul><li>A<ul><li>B</li></ul></li><li>C</li></ul>")
page(A, "ol-start", "", "<ol start=9><li>X</li><li>Y</li><li>Z</li></ol>")
page(A, "attr-content", "div::after{content:attr(title)}", "<div title=TT>X</div>")
page(A, "marker-content", "li::marker{content:'>> '}", "<ul><li>XX</li></ul>")

# ---------------------------------------------------------------------
# tables (basic)
# ---------------------------------------------------------------------
A = "table"
page(A, "basic", "td{border:1px solid}", "<table><tr><td>A</td><td>BB</td></tr><tr><td>CCC</td><td>D</td></tr></table>")
page(A, "fixed-width", "table{width:300px}td{border:1px solid}", "<table><tr><td>A</td><td>B</td></tr></table>")
page(A, "fixed-layout", "table{width:300px;table-layout:fixed}td{border:1px solid}",
     "<table><tr><td style='width:50px'>A</td><td>B</td></tr></table>")
page(A, "colspan", "td{border:1px solid}", "<table><tr><td colspan=2>AAAA</td></tr><tr><td>B</td><td>C</td></tr></table>")
page(A, "rowspan", "td{border:1px solid}", "<table><tr><td rowspan=2>A</td><td>B</td></tr><tr><td>C</td></tr></table>")
page(A, "border-collapse", "table{border-collapse:collapse}td{border:3px solid;padding:2px}",
     "<table><tr><td>A</td><td>B</td></tr></table>")
page(A, "border-spacing", "table{border-spacing:10px 5px}", "<table><tr><td>A</td><td>B</td></tr></table>")
page(A, "caption", "", "<table><caption>CAP</caption><tr><td>A</td></tr></table>")
page(A, "thead-tbody", "", "<table><thead><tr><th>H</th></tr></thead><tbody><tr><td>B</td></tr></tbody></table>")
page(A, "vertical-align-cells", "td{height:40px;border:1px solid}.m{vertical-align:middle}.b{vertical-align:bottom}",
     "<table><tr><td class=m>A</td><td class=b>B</td><td style='vertical-align:top'>C</td></tr></table>")
page(A, "display-table-divs", ".t{display:table}.r{display:table-row}.c{display:table-cell;padding:2px}",
     "<div class=t><div class=r><div class=c>A</div><div class=c>BB</div></div></div>")

# ---------------------------------------------------------------------
# UA defaults
# ---------------------------------------------------------------------
A = "ua"
page(A, "headings", "", "<h1>H1</h1><h2>H2</h2><h3>H3</h3><h4>H4</h4><h5>H5</h5><h6>H6</h6>")
page(A, "paragraphs", "", "<p>X</p><p>Y</p><p>Z</p>")
page(A, "lists", "", "<ul><li>A</li><li>B</li></ul><ol><li>C</li></ol>")
page(A, "blockquote", "", "<blockquote>XX</blockquote><p>Y</p>")
page(A, "pre", "", "<pre>X  X\n  Y</pre><p>Z</p>")
page(A, "hr", "", "<p>A</p><hr><p>B</p>")
page(A, "dl", "", "<dl><dt>T</dt><dd>D</dd></dl>")
page(A, "figure", "", "<figure>F<figcaption>C</figcaption></figure>")
page(A, "inline-elements", "", "<p><b>B</b> <i>I</i> <code>C</code> <small>S</small> <big>G</big></p>")
page(A, "address-center", "", "<address>A</address><center>C</center>")
page(A, "hidden-attribute", "", "<p>X</p><div hidden>hidden</div><p>Y</p>")
page(A, "body-only", "", "")
page(A, "h1-in-section", "", "<section><h1>H</h1></section><article><h1>H</h1></article>")
page(A, "menu-dir", "", "<menu><li>A</li></menu><dir><li>B</li></dir>")


TEMPLATE = """<!doctype html>
<title>{area}/{name}: {title}</title>
<link rel=stylesheet href=../ahem.css>
<style>{css}</style>
{body}
"""


def main():
    seen = set()
    counts = {}
    for area, name, css, body, title in PAGES:
        key = (area, name)
        if key in seen:
            raise SystemExit("duplicate page %s/%s" % key)
        seen.add(key)
        d = os.path.join(OUT, area)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, name + ".html"), "w") as f:
            f.write(TEMPLATE.format(area=area, name=name, title=title, css=css, body=body))
        counts[area] = counts.get(area, 0) + 1
    for a in counts:
        print("%-10s %d" % (a, counts[a]))
    print("total      %d" % sum(counts.values()))


if __name__ == "__main__":
    main()
