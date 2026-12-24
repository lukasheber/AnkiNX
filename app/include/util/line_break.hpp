#pragma once

#include <functional>
#include <string>

// Where a line of text may end: after the hyphen of "well-known", between two
// characters of Japanese but not before its "。", nowhere in "(word)," – as
// browsers do it (Unicode's line breaking rules, UAX #14, in short). Thai and
// its neighbours, which need a dictionary, break only where they have to.
namespace line_break
{

// Cuts a text at its spaces, handed over one by one, and wherever else a line
// may end. Characters which only say where to break (a zero-width space, a soft
// hyphen) are left out.
void split(const std::string& text, const std::function<void(const char*)>& onWord,
           const std::function<void(const char*)>& onSpace);

// Whether a line may end between two pieces of text, neither of them a space.
// U+FFFC stands for a picture. keepAll: not between two letters of any script
// (word-break: keep-all).
bool allowed(const std::string& before, const std::string& after, bool keepAll = false);

} // namespace line_break
