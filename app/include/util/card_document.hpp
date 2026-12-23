#pragma once

#include <string>

// The HTML document a card side is laid out in (reviewer, browser preview):
// AnkiNX's base styles (close to Anki's reviewer), the note type's CSS, night
// mode, and the body with inline SVG and ruby prepared for litehtml.
namespace card_document
{

// Night mode follows the Switch's dark theme.
bool nightMode();

// Night-mode styles, for a body of class nightMode. They go before the note
// type's CSS, as in Anki: `body.nightMode` beats its `.card`, and anything it
// says for night mode itself (`.card.nightMode`) beats these.
extern const char* NIGHT_CSS;

std::string build(const std::string& body, const std::string& css, const std::string& bodyClass,
                  bool night = nightMode());

} // namespace card_document
