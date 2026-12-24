#pragma once

#include <quickjs.h>
#include <string>

// HTML as scripts get it (innerHTML, DOMParser, the card itself): read by
// gumbo, litehtml's HTML5 parser, with all a browser puts right.
//
// `context` is the element the markup goes into ("div", "tr", "template"),
// or empty for a whole page. The answer is one flat array:
//   1, name, namespace (0 HTML, 1 SVG, 2 MathML), n, n x (attribute, value),
//      its children, 0
//   3, text        8, comment        10, doctype name, public id, system id
JSValue parseHtml(JSContext* ctx, const std::string& html, const std::string& context);
