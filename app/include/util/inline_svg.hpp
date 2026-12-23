#pragma once

#include <string>

// litehtml draws SVG only as image files (<img src="x.svg">, via lunasvg),
// but card templates often embed icons as inline <svg> elements. Put an <img>
// in each one's place (a data: URI: scripts may change an SVG many times a
// second) with the same size, id, class, style and data-ankinx-node. Those
// that use currentColor are marked data-ankinx-ink: CardView draws them in the
// colour of the text around them.
// <script> and <style> contents are left alone (templates keep SVG markup in
// script strings, e.g. to insert later).
std::string inlineSvgToImages(const std::string& html);

// The SVG with `color` (a CSS colour) as what its currentColor stands for,
// unless the document sets its own.
std::string svgInColor(std::string svg, const std::string& color);
