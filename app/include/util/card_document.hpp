#pragma once

#include <string>

// The HTML document a card side is laid out in (reviewer, browser preview):
// AnkiNX's base styles (close to Anki's reviewer), the note type's CSS, night
// mode, and the body with inline SVG and ruby prepared for litehtml.
namespace card_document
{

// Night mode follows the Switch's dark theme.
bool nightMode();

// What a page looks like before any style of its own (litehtml's defaults and
// what they lack), for document::createFromString.
const std::string& browserCss();

// Night-mode styles, for a body of class nightMode. They go before the note
// type's CSS, as in Anki: `body.nightMode` beats its `.card`, and anything it
// says for night mode itself (`.card.nightMode`) beats these.
extern const char* NIGHT_CSS;

// `page`: the classes of the body, or the start tags of a page that scripts ran
// on ("<html ...><body ...>", CardScript::pageTags).
std::string build(const std::string& body, const std::string& css, const std::string& page,
                  bool night = nightMode());

// Shows a hint field (anki_switch_core's native_hints: a link "anki-hint:<id>"
// before its hidden text), as Anki's own code on it does: in the HTML of a side
// without scripts, or as code for its page.
void revealHint(std::string& body, const std::string& id);
std::string revealHintCode(const std::string& id);

} // namespace card_document
