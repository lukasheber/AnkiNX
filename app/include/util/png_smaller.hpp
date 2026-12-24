// Large PNGs read straight into the size they are shown at. Some shared decks'
// logos have 40 megapixels: whole, that is 160 MB, and seconds of work each
// time a card with one comes up.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

// The size of a PNG, false for anything else.
bool pngSize(const std::string& data, int& w, int& h);

// A PNG as RGBA fitted into `longest` pixels each way, a row at a time; w and h
// become its size. Each pixel is the average of those it covers, by their
// opacity, as downscaleRgba() makes it (of the many a very large picture has,
// some are left out). Empty for the kinds not read here (interlaced, 16 bits a
// colour) and for a broken file; one that ends early is empty from there on.
std::vector<uint8_t> readPngSmaller(const std::string& data, int longest, int& w, int& h);
