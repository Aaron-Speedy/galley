// Style tests: selectors, the cascade and computed values. Each case is
// a page, an element (by id), a property and its expected computed value
// as gal_dump_style writes it.
#ifndef GALLEY_NO_IMPL
#define GALLEY_IMPLEMENTATION
#endif
#define GALLEY_HOSTED
#include "../galley.h"
#include <stdio.h>
#include <string.h>

typedef struct { char const *html, *id, *prop, *want; } tcase;

static tcase const cases[] = {
    // found on real pages by the browser
    {"<style>@media screen and (max-width:calc(1120px - 1px)){#t{color:red}}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>@media (min-width:calc(50vw + 10em)){#t{color:red}}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<p>a <code id=t>x</code>", "t", "font-size", "13px"},
    {"<pre><span id=t style='font-family:serif'>x</span></pre>", "t", "font-size", "16px"},
    {"<code style='font-size:20px'><b id=t>x</b></code>", "t", "font-size", "20px"},
    {"<center><table><tr><td id=t>x</table></center>", "t", "text-align", "start"},
    {"<!doctype html><center><table><tr><td id=t>x</table></center>", "t", "text-align", "start"},   // reset on the table in both modes (Chromium measured: tests/layout/inline/text-align-center)
    {"<!doctype html><style>p:-internal-quirks{color:red} p{color:blue}</style><p id=t>", "t", "color", "rgb(0, 0, 255)"},
    // quirks mode: hashless colors and unitless lengths (standards mode: invalid)
    {"<style>p{color:ff0000;width:200}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<p id=t style='border:2 solid 00ff00;margin:0 10'>", "t", "border-top-color", "rgb(0, 255, 0)"},
    {"<p id=t style='border:2 solid 00ff00;margin:0 10'>", "t", "margin-left", "10px"},
    {"<p id=t style='background-color:1e3e3e'>", "t", "background-color", "rgb(30, 62, 62)"},
    {"<!doctype html><style>p{color:ff0000;width:200}</style><p id=t>", "t", "width", "auto"},
    {"<!doctype html><p id=t style='color:ff0000'>", "t", "color", "rgb(0, 0, 0)"},
    {"<!doctype html><div popover id=t>x</div>", "t", "display", "none"},
    {"<!doctype html><div popover id=t>x</div>", "t", "position", "fixed"},
    {"<marquee id=t>x</marquee>", "t", "display", "inline-block"},
    {"<del id=t>x</del>", "t", "text-decoration-line", "line-through"},
    {"<div id=t style='-webkit-line-clamp:3'>x</div>", "t", "line-clamp", "3"},
    {"<div id=t style='line-clamp:0'>x</div>", "t", "line-clamp", "none"},
    {"<div id=t style='display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2'>x</div>", "t", "display", "flow-root"},
    {"<div id=t style='display:-webkit-box;-webkit-box-orient:vertical'>x</div>", "t", "flex-direction", "column"},
    {"<abbr title=a id=t>x</abbr>", "t", "text-decoration-style", "dotted"},
    {"<style>:root,:host{--c:red}:host(.x) p, p{color:var(--c,blue)}</style><p id=t>x", "t", "color", "rgb(255, 0, 0)"},
    {"<style>:host-context(a) p{color:red}</style><p id=t>x", "t", "color", "rgb(0, 0, 0)"},
    // Chromium-only selectors that are valid there: they never match but
    // must not void the list they are in
    {"<style>p:-webkit-autofill,::-webkit-scrollbar-button:vertical:start:decrement,::selection:window-inactive,"
     "::target-text,:-webkit-full-screen p,:state(x),#t{color:red}</style><p id=t>x", "t", "color", "rgb(255, 0, 0)"},
    {"<style>a:-webkit-any-link{color:red}</style><a href=x id=t>x</a>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>::before:vertical,#t{color:red}</style><p id=t>x", "t", "color", "rgb(0, 0, 0)"},
    // sheets that do not apply: inert template contents, non-CSS types
    {"<template><style>#t{color:red}</style></template><style type=text/x-template>#t{color:red}</style>"
     "<style type=TEXT/CSS>#t{width:5px}</style><p id=t>x", "t", "color", "rgb(0, 0, 0)"},
    {"<template><style>#t{color:red}</style></template><style type=TEXT/CSS>#t{width:5px}</style><p id=t>x", "t", "width", "5px"},
    {"<style type=' text/css'>#t{color:red}</style><style title=a>#t{width:5px}</style><style title=b>#t{width:9px}</style>"
     "<style>#t{height:3px}</style><p id=t>x", "t", "width", "5px"},
    {"<style>div:has(.x),div:has(> b),div:has(i + b, b ~ i){color:red}</style><div id=t><template><b class=x></b><i id=u></i></template></div>",
     "t", "color", "rgb(0, 0, 0)"},
    {"<style title=a>#t{width:5px}</style><style title=b>#t{height:9px}</style><style>#t{height:3px}</style><p id=t>x", "t", "height", "3px"},
    // declarative shadow DOM: scoped sheets, :host, ::slotted(), the flat tree
    {"<style>p{color:red}</style><div><template shadowrootmode=open><p id=t>x</p></template></div>", "t", "color", "rgb(0, 0, 0)"},
    {"<div style=color:green><template shadowrootmode=open><style>i{color:red}</style><p id=t>x</p></template><i>y</i></div>",
     "t", "color", "rgb(0, 128, 0)"},
    {"<style>#t{width:5px}</style><div id=t class=x><template shadowrootmode=open><style>:host{width:9px;height:4px}"
     ":host(.x){min-width:2px}</style></template></div>", "t", "width", "5px"},
    {"<div id=t class=x><template shadowrootmode=open><style>:host{width:9px;height:4px}:host(.x){min-width:2px}</style></template></div>",
     "t", "min-width", "2px"},
    {"<div class=x><template shadowrootmode=open><style>:host(.x) p{color:red}</style><p id=t>x</p></template></div>",
     "t", "color", "rgb(255, 0, 0)"},
    {"<div><template shadowrootmode=open><style>b ::slotted(p){width:3px}</style><b style=color:blue><slot></slot></b></template><p id=t>x</p></div>",
     "t", "width", "3px"},
    {"<div><template shadowrootmode=open><b style=color:blue><slot></slot></b></template><p id=t>x</p></div>", "t", "color", "rgb(0, 0, 255)"},
    {"<style>p:first-child{color:red}</style><div><template shadowrootmode=open><slot></slot></template><p id=t>x</p></div>",
     "t", "color", "rgb(255, 0, 0)"},
    {"<ul><template shadowrootmode=open><style>#t{color:red}</style></template><li id=t>x</ul>", "t", "color", "rgb(0, 0, 0)"},
    {"<body link=#800080><a href=x id=t>x</a>", "t", "color", "rgb(128, 0, 128)"},
    {"<table background=\"a b.gif\" id=t>", "t", "background-image", "url(\"a b.gif\")"},
    {"<img width=200 height=100 id=t>", "t", "aspect-ratio", "auto 2 / 1"},
    {"<p id=t style=\"transform:translate(-50%,1em) rotate(.25turn) scaleX(2)\">", "t", "transform", "translate(-50%, 16px) matrix(0, 1, -1, 0, 0, 0) matrix(2, 0, 0, 1, 0, 0)"},
    {"<p id=t style=\"transform:rotate(1px)\">", "t", "transform", "none"},
    {"<p id=t style=\"transform-origin:bottom left 2px\">", "t", "transform-origin", "0% 100% 2px"},
    {"<p id=t style=\"translate:1em;rotate:x 1rad;scale:150%\">", "t", "translate", "16px 0px"},
    {"<p id=t style=\"rotate:45deg 1 1 0\">", "t", "rotate", "1 1 0 45deg"},
    {"<p id=t style=\"scale:2 3\">", "t", "scale", "2 3 1"},
    {"<style>@keyframes f{to{opacity:1;color:green}}h1{opacity:0;color:red;animation:f .5s forwards}</style><h1 id=t>x", "t", "color", "rgb(0, 128, 0)"},
    {"<style>@keyframes f{to{opacity:1}}h1{opacity:0;animation:f .5s forwards}</style><h1 id=t>x", "t", "opacity", "1"},
    {"<style>@keyframes f{to{opacity:1}}h1{opacity:0;animation:f .5s}</style><h1 id=t>x", "t", "opacity", "0"},
    {"<style>@keyframes f{to{opacity:1}}h1{opacity:0;animation:f .5s infinite forwards}</style><h1 id=t>x", "t", "opacity", "0"},
    {"<style>@keyframes g{from{left:5px}to{left:9px}}p{animation:g 1s 2 alternate both}</style><p id=t>", "t", "left", "5px"},
    {"<style>@keyframes g{0%,100%{left:5px}}@keyframes g{to{left:2px}}p{animation:g 1s forwards;left:1px}</style><p id=t>", "t", "left", "2px"},
    {"<style>@keyframes f{to{color:green}}p{color:red!important;animation:f 1s forwards}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<p id=t style=\"animation:x 1s ease-in-out 3 reverse both paused\">", "t", "animation-direction", "reverse"},
    {"<p id=t style=\"clip-path:inset(0 -10px)\">", "t", "clip-path", "inset(0px -10px 0px -10px round 0px 0px 0px 0px / 0px 0px 0px 0px)"},
    {"<p id=t style=\"clip-path:padding-box circle()\">", "t", "clip-path", "circle(closest-side at 50% 50%) padding-box"},
    {"<p id=t style=\"font-size:10px;filter:blur(1em) brightness(150%) grayscale(2) hue-rotate(.5turn) drop-shadow(2px 3px red) url(#f)\">", "t", "filter",
     "blur(10px) brightness(1.5) grayscale(1) hue-rotate(180deg) drop-shadow(rgb(255, 0, 0) 2px 3px 0px) url(\"#f\")"},
    {"<p id=t style=\"-webkit-backdrop-filter:sepia() invert(.5);backdrop-filter:opacity(-1)\">", "t", "backdrop-filter", "sepia(1) invert(0.5)"},
    {"<p id=t style=\"mix-blend-mode:color-dodge;mix-blend-mode:nope\">", "t", "mix-blend-mode", "color-dodge"},
    {"<p id=t style=\"isolation:isolate\">", "t", "isolation", "isolate"},
    {"<style>.f{fill:currentColor}</style><div style=\"color:red\"><svg fill=blue><path id=t class=f fill=green /></svg>", "t", "fill", "rgb(255, 0, 0)"},
    {"<svg fill=blue stroke-width=2><g><path id=t /></g></svg>", "t", "fill", "rgb(0, 0, 255)"},
    {"<svg><path id=t fill=\"url(#g) none\" style=\"stroke-width:3\" /></svg>", "t", "fill", "url(\"#g\")"},
    {"<svg stroke-width=2><path id=t /></svg>", "t", "stroke-width", "2px"},
    {"<svg><path id=t stroke-dasharray=\"4 2,1\" /></svg>", "t", "stroke-dasharray", "4px, 2px, 1px"},
    {"<p id=t>", "t", "stroke", "none"},
    {"<img id=t style=\"object-position:right 10px top\">", "t", "object-position", "calc(100% + -10px) 0%"},
    {"<img id=t>", "t", "object-position", "50% 50%"},
    {"<p id=t style=\"clip:rect(1px 20px auto 2px)\">", "t", "clip", "rect(1px, 20px, auto, 2px)"},
    {"<p id=t style=\"background-image:-webkit-gradient(linear,left top,left bottom,from(red),color-stop(.5,lime),to(blue))\">", "t", "background-image",
     "linear-gradient(180deg, rgb(255, 0, 0) 0%, rgb(0, 255, 0) 50%, rgb(0, 0, 255) 100%)"},
    {"<p id=t style=\"background-image:-webkit-linear-gradient(left, red, blue)\">", "t", "background-image", "linear-gradient(90deg, rgb(255, 0, 0), rgb(0, 0, 255))"},
    {"<p id=t style=\"width:-webkit-calc(100% - 2px)\">", "t", "width", "calc(100% + -2px)"},
    {"<p id=t style=\"color:hsl(from #3366cc calc(h + 180) s l)\">", "t", "color", "rgb(204, 153, 51)"},
    {"<p id=t style=\"color:red;background-color:rgb(from currentColor b r g / calc(alpha / 5))\">", "t", "background-color", "rgba(0, 255, 0, 0.2)"},
    {"<p id=t style=\"color:hwb(from red h 50% b)\">", "t", "color", "rgb(255, 128, 128)"},
    {"<p id=t style=\"clip-path:path('M0 0H10V10z')\">", "t", "clip-path", "polygon(0px 0px, 10px 0px, 10px 10px, 0px 0px, 0px 0px)"},
    {"<p id=t style=\"clip-path:shape(from 0 0, hline to 100%, line by -10px 50%, close)\">", "t", "clip-path", "polygon(0px 0px, 100% 0px, calc(100% + -10px) 50%, 0px 0px)"},
    {"<p id=t style=\"color:color-mix(in srgb, red 50%, blue)\">", "t", "color", "rgb(128, 0, 128)"},
    {"<p id=t style=\"color:color-mix(in oklab, black 50%, transparent)\">", "t", "color", "rgba(0, 0, 0, 0.5)"},
    {"<p id=t style=\"color:green;background-color:color-mix(in srgb, currentcolor 25%, white)\">", "t", "background-color", "rgb(191, 223, 191)"},
    {"<p id=t style=\"color:color-mix(in hsl longer hue, red, blue)\">", "t", "color", "rgb(0, 255, 0)"},
    {"<p id=t style=\"color:green;color:color-mix(in srgb, red 0%, blue 0%)\">", "t", "color", "rgb(0, 128, 0)"},
    {"<p id=t style=\"contain:content;contain:size inline-size\">", "t", "contain", "layout style paint"},
    {"<p id=t style=\"container:card sidebar / size\">", "t", "container-name", "card sidebar"},
    {"<p id=t style=\"container:card / size\">", "t", "container-type", "size"},
    {"<p id=t style=\"container-type:inline-size;container-name:none\">", "t", "container-name", "none"},
    {"<div style=\"width:20vw\"><p id=t style=\"width:10cqw\">", "t", "width", "80px"},
    {"<source id=t>", "t", "display", "none"},
    {"<input id=t>", "t", "font-size", "13.333px"},
    {"<span id=t style='-webkit-mask:url(i.svg) center / 16px no-repeat'>", "t", "mask-size", "16px auto"},
    {"<span id=t style='background:url(i.svg) 50% 50% / 16px no-repeat'>", "t", "background-repeat", "no-repeat no-repeat"},
    {"<span id=t style='-webkit-mask-image:url(i.svg)'>", "t", "mask-image", "url(\"i.svg\")"},
    // selectors
    {"<style>#t{color:red}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>.a.b{color:red}.a{color:blue}</style><p id=t class='a b'>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>div > p{color:red} p{color:blue}</style><div><p id=t></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>div p{color:red}</style><div><span><p id=t></span></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>h1 + p{color:red}</style><h1></h1><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>h1 ~ p{color:red}</style><h1></h1><div></div><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>li:nth-child(2n+1){color:red}</style><ul><li><li><li id=t></ul>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>li:nth-last-child(1){color:red}</style><ul><li><li id=t></ul>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>li:nth-child(2 of .x){color:red}</style><ul><li class=x><li><li class=x id=t></ul>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p:nth-of-type(2){color:red}</style><div><p><span></span><p id=t></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p:not(.x){color:red}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p:not(.x){color:red}</style><p id=t class=x>", "t", "color", "rgb(0, 0, 0)"},
    {"<style>:is(h1, p).x{color:red}</style><p id=t class=x>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>:where(#t){color:red} p{color:blue}</style><p id=t>", "t", "color", "rgb(0, 0, 255)"},
    {"<style>div:has(> p.x){color:red}</style><div id=t><p class=x></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>div:has(.x){color:red}</style><div id=t><span><b class=x></b></span></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>h1:has(+ p){color:red}</style><h1 id=t></h1><p>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>div:has(.y){color:red}</style><div id=t><p class=x></div>", "t", "color", "rgb(0, 0, 0)"},
    {"<style>[data-x]{color:red}</style><p id=t data-x>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>[lang|=en]{color:red}</style><p id=t lang=en-US>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>[class~=b]{color:red}</style><p id=t class='a b c'>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>[href^=http]{color:red}</style><a id=t href=https://x>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>[href$='.pdf' i]{color:red}</style><a id=t href=A.PDF>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>[title*=mid]{color:red}</style><p id=t title=amidst>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>:root{color:red}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p:empty{color:red}</style><p id=t></p>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p:first-child{color:red}</style><div><p id=t><p></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p:only-of-type{color:red}</style><div><span></span><p id=t></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>input:checked{color:red}</style><input id=t type=checkbox checked>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>button:disabled{color:red}</style><fieldset disabled><button id=t></button></fieldset>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>:lang(fr){color:red}</style><div lang=fr-CA><p id=t></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>svg|circle{color:red}</style><svg><circle id=t /></svg>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>foreignObject{color:red}</style><svg><foreignObject id=t /></svg>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>P{color:red}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    // the cascade: specificity, order, importance, layers, origins
    {"<style>p{color:red!important} #t{color:blue}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>#t{color:blue}</style><p id=t style='color:red'>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>#t{color:blue!important}</style><p id=t style='color:red'>", "t", "color", "rgb(0, 0, 255)"},
    {"<style>@layer a{#t{color:red}} p{color:blue}</style><p id=t>", "t", "color", "rgb(0, 0, 255)"},
    {"<style>@layer a, b; @layer b{p{color:blue}} @layer a{#t{color:red}}</style><p id=t>", "t", "color", "rgb(0, 0, 255)"},
    {"<style>@layer a{p{color:red!important}} p{color:blue!important}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p{display:revert}</style><p id=t>", "t", "display", "block"},
    {"<style>p{color:red} p{color:unset}</style><div style='color:blue'><p id=t></div>", "t", "color", "rgb(0, 0, 255)"},
    {"<style>p{margin-top:5px} p{margin-top:initial}</style><p id=t>", "t", "margin-top", "0px"},
    {"<style>div{padding-left:7px} p{padding-left:inherit}</style><div><p id=t></div>", "t", "padding-left", "7px"},
    // conditions
    {"<style>@media (min-width:600px){p{color:red}}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>@media (max-width:600px){p{color:red}}</style><p id=t>", "t", "color", "rgb(0, 0, 0)"},
    {"<style>@media screen and (400px < width <= 900px){p{color:red}}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>@media not print{p{color:red}}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>@media (prefers-color-scheme:dark){p{color:red}}</style><p id=t>", "t", "color", "rgb(0, 0, 0)"},
    {"<style>@supports (display:grid){p{color:red}}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>@supports not (display:frobnicate){p{color:red}}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>@supports selector(:has(a)){p{color:red}}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style media='(max-width:10px)'>p{color:red}</style><p id=t>", "t", "color", "rgb(0, 0, 0)"},
    // values
    {"<style>p{width:calc(50% - 2em)}</style><p id=t>", "t", "width", "calc(50% + -32px)"},
    {"<style>p{width:min(10px, 2em)}</style><p id=t>", "t", "width", "10px"},
    {"<style>p{width:clamp(10px, 50px, 20px)}</style><p id=t>", "t", "width", "20px"},
    {"<style>p{width:calc(2 * 3px + 1rem)}</style><p id=t>", "t", "width", "22px"},
    {"<style>p{width:calc(sin(90deg) * 10px)}</style><p id=t>", "t", "width", "10px"},
    {"<style>p{width:round(up, 13px, 5px)}</style><p id=t>", "t", "width", "15px"},
    {"<style>p{width:calc(10px + 5)}</style><p id=t>", "t", "width", "auto"},
    {"<style>html{font-size:20px} p{margin-top:1.5rem; font-size:10px}</style><p id=t>", "t", "margin-top", "30px"},
    {"<style>p{font-size:2em}</style><div style='font-size:12px'><p id=t></div>", "t", "font-size", "24px"},
    {"<style>p{width:10vw;height:10vh}</style><p id=t>", "t", "width", "80px"},
    {"<style>p{width:1in}</style><p id=t>", "t", "width", "96px"},
    {"<style>p{line-height:1.5;font-size:10px}</style><p id=t>", "t", "line-height", "1.5"},
    {"<style>p{line-height:150%;font-size:10px}</style><p id=t>", "t", "line-height", "15px"},
    {"<style>p{color:hsl(120 100% 25%)}</style><p id=t>", "t", "color", "rgb(0, 128, 0)"},
    {"<style>p{color:#0f08}</style><p id=t>", "t", "color", "rgba(0, 255, 0, 0.533)"},
    {"<style>p{color:oklch(62.8% 0.2577 29.23)}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p{border:2px solid currentColor;color:blue}</style><p id=t>", "t", "border-top-color", "rgb(0, 0, 255)"},
    {"<style>p{font-weight:bolder}</style><div style='font-weight:400'><p id=t></div>", "t", "font-weight", "700"},
    // var()
    {"<style>:root{--c:red} p{color:var(--c)}</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p{color:var(--nope, green)}</style><p id=t>", "t", "color", "rgb(0, 128, 0)"},
    {"<style>p{--a:var(--b);--b:var(--a);color:var(--a, blue)}</style><p id=t>", "t", "color", "rgb(0, 0, 255)"},
    {"<style>p{--w:10px;width:calc(var(--w) * 3)}</style><p id=t>", "t", "width", "30px"},
    {"<style>p{--m:1px 2px 3px 4px;margin:var(--m)}</style><p id=t>", "t", "margin-left", "4px"},
    {"<style>p{--x:5;width:var(--x)px}</style><p id=t>", "t", "width", "auto"},
    {"<style>div{--c:red} p{--c:initial;color:var(--c, blue)}</style><div><p id=t></div>", "t", "color", "rgb(0, 0, 255)"},
    // shorthands
    {"<style>p{margin:1px 2px}</style><p id=t>", "t", "margin-left", "2px"},
    {"<style>p{border:thick dashed}</style><p id=t>", "t", "border-left-width", "5px"},
    {"<style>p{flex:2}</style><p id=t>", "t", "flex-basis", "0px"},
    {"<style>p{flex:none}</style><p id=t>", "t", "flex-shrink", "0"},
    {"<style>p{font:italic bold 12px/2 Ahem, serif}</style><p id=t>", "t", "font-family", "Ahem, serif"},
    {"<style>p{font:italic bold 12px/2 Ahem, serif}</style><p id=t>", "t", "line-height", "2"},
    {"<style>p{white-space:pre-wrap}</style><p id=t>", "t", "white-space-collapse", "preserve"},
    {"<style>p{grid-area:a}</style><p id=t>", "t", "grid-column-end", "a"},
    {"<style>p{grid-template:'a b' 10px / 1fr 2fr}</style><p id=t>", "t", "grid-template-columns", "1fr 2fr"},
    {"<style>p{grid-template-columns:repeat(2, [x] 10px)}</style><p id=t>", "t", "grid-template-columns", "[x] 10px [x] 10px"},
    {"<style>p{place-items:center end}</style><p id=t>", "t", "justify-items", "end"},
    {"<style>p{list-style:none}</style><p id=t>", "t", "list-style-type", "none"},
    {"<style>p{background:url(x.png) no-repeat #123456}</style><p id=t>", "t", "background-color", "rgb(18, 52, 86)"},
    {"<style>p{inset:1px 2px}</style><p id=t>", "t", "left", "2px"},
    // computed-value fixups
    {"<style>span{float:left}</style><span id=t>", "t", "display", "block"},
    {"<style>span{position:absolute;float:left}</style><span id=t>", "t", "float", "none"},
    {"<div style='display:flex'><span id=t>", "t", "display", "block"},
    {"<style>p{overflow-x:hidden}</style><p id=t>", "t", "overflow-y", "auto"},
    {"<style>p{border-width:5px}</style><p id=t>", "t", "border-top-width", "0px"},
    {"<style>p{border:0.5px solid}</style><p id=t>", "t", "border-top-width", "1px"},
    // CSS Nesting
    {"<style>.a { color: blue; p { color: red } }</style><div class=a><p id=t></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>.a { & > p { color: red } }</style><div class=a><p id=t></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p { &.x { color: red } }</style><p id=t class=x>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p { .a & { color: red } }</style><div class=a><p id=t></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>p { @media (min-width: 600px) { color: red } }</style><p id=t>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>.a { .b { .c { color: red } } }</style><div class=a><div class=b><p id=t class=c></div></div>", "t", "color", "rgb(255, 0, 0)"},
    {"<style>.a { > p { color: red } }</style><div class=a><p id=t></div>", "t", "color", "rgb(255, 0, 0)"},
    // presentational hints
    {"<img id=t width=40 height=30>", "t", "width", "40px"},
    {"<table id=t width=50%></table>", "t", "width", "50%"},
    {"<table cellpadding=5><tr><td id=t></table>", "t", "padding-left", "5px"},
    {"<table cellspacing=0 id=t></table>", "t", "border-spacing", "0px 0px"},
    {"<table border=2><tr><td id=t></table>", "t", "border-left-width", "1px"},
    {"<div align=center id=t></div>", "t", "text-align", "-webkit-center"},
    {"<font id=t color=red size=5>", "t", "font-size", "24px"},
    {"<body id=t bgcolor=ff0000>", "t", "background-color", "rgb(255, 0, 0)"},
    {"<style>img{width:10px}</style><img id=t width=40>", "t", "width", "10px"},
    {"<ol type=a><li id=t></ol>", "t", "list-style-type", "lower-alpha"},
    // painting values
    {"<style>p{text-decoration:underline dotted red}</style><p id=t>", "t", "text-decoration-line", "underline"},
    {"<style>p{text-decoration:underline dotted red}</style><p id=t>", "t", "text-decoration-style", "dotted"},
    {"<style>p{color:blue;text-decoration:underline}</style><p id=t>", "t", "text-decoration-color", "rgb(0, 0, 255)"},
    {"<style>p{border:1px solid;color:red}</style><p id=t>", "t", "border-top-color", "rgb(255, 0, 0)"},
    {"<style>p{background:url(a.png) center / cover no-repeat red}</style><p id=t>", "t", "background-size", "cover"},
    {"<style>p{background:url(a.png) right 10px top no-repeat}</style><p id=t>", "t", "background-position", "calc(100% + -10px) 0%"},
    {"<style>p{background-image:linear-gradient(to right, red, blue 80%)}</style><p id=t>", "t", "background-image",
     "linear-gradient(90deg, rgb(255, 0, 0), rgb(0, 0, 255) 80%)"},
    {"<style>p{background-repeat:repeat-x, no-repeat round}</style><p id=t>", "t", "background-repeat", "repeat no-repeat, no-repeat round"},
    {"<style>p{box-shadow:2px 3px 4px red, inset 0 0 1px 2px blue}</style><p id=t>", "t", "box-shadow",
     "rgb(255, 0, 0) 2px 3px 4px 0px, rgb(0, 0, 255) 0px 0px 1px 2px inset"},
    {"<style>p{outline:2px solid green}</style><p id=t>", "t", "outline-width", "2px"},
    {"<style>p{outline-color:red}</style><p id=t>", "t", "outline-width", "0px"},
    // multi-column
    {"<style>p{columns:12em 3}</style><p id=t>", "t", "column-count", "3"},
    {"<style>p{columns:3 12em}</style><p id=t>", "t", "column-width", "192px"},
    {"<style>p{columns:auto;column-count:0}</style><p id=t>", "t", "column-count", "auto"},
    {"<style>p{-webkit-columns:10px}</style><p id=t>", "t", "column-count", "auto"},
    {"<style>p{-webkit-column-count:2;column-span:all;column-fill:auto}</style><p id=t>", "t", "column-count", "2"},
    {"<style>p{column-span:all}</style><p id=t>", "t", "column-span", "all"},
    {"<style>p{color:red;column-rule:dotted 2px}</style><p id=t>", "t", "column-rule-color", "rgb(255, 0, 0)"},
    {"<style>p{column-rule:2px dotted}</style><p id=t>", "t", "column-rule-width", "2px"},
    {"<style>p{column-rule-width:4px}</style><p id=t>", "t", "column-rule-width", "0px"},
    {"<style>p{border-radius:10px / 5px}</style><p id=t>", "t", "border-top-left-radius", "10px 5px"},
    {"<style>p{border-radius:1px 2px 3px 4px / 50%}</style><p id=t>", "t", "border-bottom-right-radius", "3px 50%"},
    {"<style>a{cursor:pointer}</style><a><span id=t></span></a>", "t", "cursor", "pointer"},
    {"<style>p{text-shadow:1px 1px}</style><p><b id=t></b>", "t", "text-shadow", "rgb(0, 0, 0) 1px 1px 0px"},
    // the UA sheet
    {"<h1 id=t>", "t", "font-size", "32px"},
    {"<ul><li id=t></ul>", "t", "display", "list-item"},
    {"<ol><li><ul id=t></ul></ol>", "t", "list-style-type", "circle"},
    {"<p id=t hidden>", "t", "display", "none"},
    {"<b id=t>", "t", "font-weight", "700"},
    {"<table><tr><td id=t></table>", "t", "padding-left", "1px"},
};

int main(void)
{
    int pass = 0, n = (int)(sizeof cases / sizeof *cases);
    static char buf[1 << 16];
    for (int i = 0; i < n; i++) {
        tcase const *c = &cases[i];
        gal_arena a = gal_newarena(1 << 16);
        gal_ctx *cx = gal_new(&a, 0);
        gal_str src = {c->html, (ptrdiff_t)strlen(c->html)};
        gal_doc *d = gal_parse(cx, &a, src);
        gal_media m = gal_screen(800, 600);
        gal_style(d, &m);
        int node = 0;
        gal_atom idatom = GAL_A_id;
        for (int k = 0; k < d->nnodes && !node; k++) {
            gal_str v = gal_attr_get(d, k, idatom);
            if (v.data && v.len == (ptrdiff_t)strlen(c->id) && !memcmp(v.data, c->id, v.len)) node = k;
        }
        char want[256];
        snprintf(want, sizeof want, "\n%s: %s;\n", c->prop, c->want);
        buf[0] = '\n';
        ptrdiff_t len = node ? gal_dump_style(d, node, 1, buf + 1, sizeof buf - 2) : 0;
        buf[len + 1 < (ptrdiff_t)sizeof buf ? len + 1 : (ptrdiff_t)sizeof buf - 1] = 0;
        if (node && strstr(buf, want)) pass++;
        else {
            char const *p = strstr(buf, c->prop);
            char got[128] = "(missing)";
            if (p) { int k = 0; while (p[k] && p[k] != '\n' && k < 127) { got[k] = p[k]; k++; } got[k] = 0; }
            printf("FAIL %d: %s\n  want %s: %s\n  got  %s\n", i, c->html, c->prop, c->want, got);
        }
        gal_freechain(&a);
    }
    printf("style: %d/%d\n", pass, n);
    return pass != n;
}
