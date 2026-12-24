#pragma once

#include <string>

// An inline <svg> is a picture for litehtml (app/patches/litehtml: el_svg),
// each of its shapes an element that the page's styles reach. That is a lot of
// work for a drawing of thousands of shapes (a map, a chart): those keep their
// own look, and are given to it as pictures ready made (<svg src="data:...">).
// <script> and <style> contents are left alone (templates keep SVG markup in
// script strings, e.g. to insert later).
std::string largeSvgToPictures(const std::string& html);

// The SVG with `color` (a CSS colour) as what its currentColor stands for,
// unless the document sets its own.
std::string svgInColor(std::string svg, const std::string& color);
