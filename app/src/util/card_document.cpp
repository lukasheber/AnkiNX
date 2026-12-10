#include "util/card_document.hpp"

#include <borealis.hpp>

#include "anki/api.hpp"
#include "util/inline_svg.hpp"
#include "util/ruby.hpp"

namespace card_document
{
namespace
{

// Reviewer defaults, close to Anki's own reviewer stylesheet. The note type's
// CSS comes after and can override all of this.
const char* BASE_CSS = R"CSS(
body { margin: 20px; overflow-wrap: break-word; word-wrap: break-word; }
img { max-width: 100%; height: auto; }
hr#answer { border: none; border-top: 1px solid #888888; margin: 16px 0; }
.replay-button { text-decoration: none; color: #3b82f6; padding: 0 4px; }
a.typeans-box { display: block; text-decoration: none; color: inherit; border: 1px solid #888888;
                border-radius: 6px; padding: 8px 12px; margin: 12px auto; max-width: 90%; }
.typeans-prompt { color: #888888; }
#typeans { line-height: 1.75; }
code#typeans { white-space: pre-wrap; }
.typeGood { background: #afa; color: black; }
.typeBad { background: #faa; color: black; }
.typeMissed { background: #ccc; color: black; }
button { display: inline-block; border: 1px solid #999999; border-radius: 6px; padding: 4px 12px;
         margin: 4px; background-color: #e9e9e9; color: #222222; }
rt { font-size: 0.5em; }
mark { background-color: #ffff00; color: #000000; }
small { font-size: smaller; }
big { font-size: larger; }
input[type=checkbox], input[type=radio] { display: inline-block; width: 18px; height: 18px; margin: 0 6px 0 2px;
                                          vertical-align: middle; background-color: #c4c4c4; border-radius: 3px; }
input[type=radio] { border-radius: 9px; }
input[type=checkbox][checked], input[type=radio][checked] { background-color: #1e88e5; }
input[type=text], input[type=search], input[type=number], input[type=email], input[type=url], input:not([type]),
textarea, select { display: inline-block; min-width: 160px; min-height: 1.2em; padding: 4px 6px;
                   border: 1px solid #999999; border-radius: 4px; background-color: #ffffff; }
input, textarea { text-align: left; }
input { white-space: nowrap; overflow: hidden; }
/* litehtml draws no field content: a text field shows its value (the page
   writes typed text into the attribute), or its placeholder in grey. */
input[type=text]::before, input[type=search]::before, input[type=number]::before, input[type=email]::before,
input[type=url]::before, input[type=tel]::before, input:not([type])::before { content: attr(value); }
input[placeholder]:not([value])::before, input[placeholder][value=""]::before { content: attr(placeholder);
                                                                                color: #888888; }
input[type=password][value]::before { content: "••••••"; }
input[type=button], input[type=submit], input[type=reset] { display: inline-block; padding: 4px 12px; margin: 4px;
                                                            border: 1px solid #999999; border-radius: 6px;
                                                            background-color: #e9e9e9; }
.ankinx-ruby { display: inline-block; text-align: center; text-indent: 0; }
.ankinx-ruby > rt { display: block; line-height: 1.2; }
.ankinx-ruby > rb { display: block; }
)CSS";

} // namespace

// The card a few steps lighter than the screen behind it (#2d2d2d), as the
// white card stands on the light grey: a raised surface, its edge visible.
const char* NIGHT_CSS = R"CSS(
.card.nightMode { color: #e6e6e6; background-color: #3a3a3a; }
.nightMode a { color: #8ab4f8; }
.nightMode button { background-color: #4a4a4a; color: #e6e6e6; border-color: #666666; }
.nightMode input[type=checkbox], .nightMode input[type=radio] { background-color: #686868; }
.nightMode input[type=checkbox][checked], .nightMode input[type=radio][checked] { background-color: #42a5f5; }
.nightMode input[type=text], .nightMode input:not([type]), .nightMode textarea, .nightMode select {
    background-color: #4a4a4a; color: #e6e6e6; border-color: #666666; }
)CSS";

bool nightMode() { return brls::Application::getThemeVariant() == brls::ThemeVariant::DARK; }

std::string build(const std::string& body, const std::string& css, const std::string& bodyClass)
{
    std::string html = "<html><head><style>";
    html += BASE_CSS;
    html += "</style><style>";
    html += css;
    html += "</style>";
    if (nightMode())
        html += std::string("<style>") + NIGHT_CSS + "</style>";
    html += "</head><body class=\"" + bodyClass + "\">";
    html += layoutRuby(inlineSvgToImages(body, anki::dataDir() + "/cache/svg"));
    html += "</body></html>";
    return html;
}

} // namespace card_document
