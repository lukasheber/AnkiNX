#include "util/card_document.hpp"

#include <algorithm>
#include <cctype>
#include <borealis.hpp>
#include <litehtml.h>
#include <litehtml/master_css.h>

#include "util/inline_svg.hpp"
#include "util/ruby.hpp"

namespace card_document
{
namespace
{

// What browsers do on their own, where litehtml's defaults don't: any rule of
// a template goes before these.
const char* BROWSER_CSS = R"CSS(
[hidden], template, noscript, dialog:not([open]), datalist, audio:not([controls]) { display: none; }
main, address, details, summary, fieldset, legend, dialog, search, optgroup { display: block; }
table { font-size: inherit; font-weight: inherit; font-style: inherit; }
caption { text-align: center; }
fieldset { margin: 0 2px; padding: 0.35em 0.75em 0.625em; border: 2px groove #f0f0f0; }
legend { padding: 0 2px; width: fit-content; }
hr { overflow: hidden; }
svg { display: inline-block; }
address, var, dfn { font-style: italic; }
details > summary:first-of-type { display: list-item; list-style: disclosure-closed inside; }
details[open] > summary:first-of-type { list-style-type: disclosure-open; }
q::before { content: open-quote; }
q::after { content: close-quote; }
mark { background-color: #ffff00; color: #000000; }
small, rt { font-size: smaller; }
rt { font-size: 0.5em; }
big { font-size: larger; }
)CSS";

// Reviewer defaults: Anki's own reviewer.css and webview.css, as far as cards
// meet them. The note type's CSS comes after and can override all of this.
const char* BASE_CSS = R"CSS(
:root { --fg: #020202; --fg-subtle: #737373; --fg-disabled: #858585; --fg-faint: #afafaf; --fg-link: #1d4ed8;
        --canvas: #f5f5f5; --canvas-elevated: white; --canvas-inset: white; --canvas-overlay: #fcfcfc;
        --canvas-code: white; --canvas-glass: rgba(255, 255, 255, 0.4); --border: #c4c4c4; --border-subtle: #e4e4e4;
        --border-strong: #858585; --border-focus: #3b82f6; --button-bg: #fcfcfc; --button-gradient-start: white;
        --button-gradient-end: #fcfcfc; --button-hover-border: #999999; --button-primary-bg: #306bec;
        --button-primary-gradient-start: #3b82f6; --button-primary-gradient-end: #306bec; --shadow: #c4c4c4;
        --shadow-inset: #454545; --shadow-subtle: #737373; --shadow-focus: #6366f1; --accent-card: #60a5fa;
        --accent-note: #22c55e; --accent-danger: #ef4444; --flag-1: #ef4444; --flag-2: #fb923c; --flag-3: #4ade80;
        --flag-4: #3b82f6; --flag-5: #e879f9; --flag-6: #2dd4bf; --flag-7: #a855f7; --state-new: #3b82f6;
        --state-learn: #dc2626; --state-review: #16a34a; --state-buried: #f59e0b; --state-suspended: #facc15;
        --state-marked: #6366f1; --highlight-bg: rgba(37, 99, 235, 0.5); --highlight-fg: black;
        --selected-bg: rgba(214, 214, 214, 0.5); --selected-fg: black; --font-size: 15px; --border-radius: 5px;
        --border-radius-medium: 12px; --border-radius-large: 15px; --transition: 180ms; --transition-medium: 500ms;
        --transition-slow: 1000ms; --blur: 20px; }
body { margin: 20px; overflow-wrap: break-word; word-wrap: break-word; }
hr { background-color: #737373; margin: 1em 0; border: none; height: 1px; }
img { max-width: 100%; max-height: 95vh; }
li { text-align: start; }
pre { text-align: left; }
a { color: #1d4ed8; text-decoration: none; }
h1 { margin-bottom: 0.2em; }
.replay-button { display: inline-flex; vertical-align: middle; margin: 3px; }
.replay-button svg { width: 40px; height: 40px; }
.replay-button svg circle { fill: #fff; stroke: #414141; }
.replay-button svg path { fill: #414141; }
a.typeans-box { display: block; text-decoration: none; color: inherit; border: 1px solid #888888;
                border-radius: 6px; padding: 8px 12px; margin: 12px auto; max-width: 90%; }
.typeans-prompt { color: #888888; }
#typeans { line-height: 1.75; }
code#typeans { white-space: pre-wrap; }
.typeGood { background: #afa; color: black; }
.typeBad { background: #faa; color: black; }
.typeMissed { background: #ccc; color: black; }
button { display: inline-block; border: 1px solid #999999; border-radius: 5px; padding: 8px 10px;
         margin: 1em 0.5em; background-color: var(--button-bg); color: #222222; text-align: center; }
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

// Every <details> open: a tap opens one only where the card has a page.
std::string openDetails(std::string body)
{
    const std::string tag = "<details";
    auto same             = [](char a, char b) { return std::tolower((unsigned char)a) == b; };
    for (auto at = body.begin(); (at = std::search(at, body.end(), tag.begin(), tag.end(), same)) != body.end();)
    {
        at += tag.size();
        if (at != body.end() && (*at == '>' || std::isspace((unsigned char)*at)))
        {
            const std::string open = " open";
            at                     = body.insert(at, open.begin(), open.end()) + open.size();
        }
    }
    return body;
}

} // namespace

// The card a few steps lighter than the screen behind it (#2d2d2d), as the
// white card stands on the light grey: a raised surface, its edge visible.
const char* NIGHT_CSS = R"CSS(
:root { --fg: #fcfcfc; --fg-subtle: #858585; --fg-disabled: #737373; --fg-faint: #545454; --fg-link: #bfdbfe;
        --canvas: #2c2c2c; --canvas-elevated: #363636; --canvas-inset: #2c2c2c; --canvas-overlay: #2c2c2c;
        --canvas-code: #252525; --canvas-glass: rgba(54, 54, 54, 0.4); --border: #202020; --border-subtle: #252525;
        --border-strong: #020202; --button-bg: #404040; --button-gradient-start: #4a4a4a; --button-gradient-end: #404040;
        --button-hover-border: #141414; --button-primary-bg: #2652cf; --button-primary-gradient-start: #2f67e1;
        --button-primary-gradient-end: #2652cf; --shadow: #141414; --shadow-inset: #202020; --shadow-subtle: #363636;
        --accent-card: #93c5fd; --accent-note: #4ade80; --accent-danger: #f87171; --flag-1: #f87171; --flag-2: #fdba74;
        --flag-3: #86efac; --flag-4: #60a5fa; --flag-5: #f0abfc; --flag-6: #5eead4; --flag-7: #c084fc;
        --state-new: #93c5fd; --state-learn: #f87171; --state-review: #22c55e; --state-buried: #92400e;
        --state-suspended: #fef9c3; --state-marked: #a855f7; --highlight-bg: rgba(147, 197, 253, 0.5);
        --highlight-fg: white; --selected-bg: rgba(147, 197, 253, 0.5); --selected-fg: white; }
body.nightMode { color: #e6e6e6; background-color: #3a3a3a; }
a { color: #bfdbfe; }
button { color: #e6e6e6; border-color: #666666; }
input[type=checkbox], input[type=radio] { background-color: #686868; }
input[type=checkbox][checked], input[type=radio][checked] { background-color: #42a5f5; }
input[type=text], input:not([type]), textarea, select {
    background-color: #4a4a4a; color: #e6e6e6; border-color: #666666; }
)CSS";

const std::string& browserCss()
{
    static const std::string css = std::string(litehtml::master_css) + BROWSER_CSS;
    return css;
}

bool nightMode() { return brls::Application::getThemeVariant() == brls::ThemeVariant::DARK; }

std::string build(const std::string& body, const std::string& css, const std::string& page, bool night)
{
    std::string tags  = page;
    const bool noPage = tags.empty() || tags[0] != '<';
    if (noPage)
        tags = std::string("<html dir=\"ltr\" class=\"") + (night ? "night-mode" : "") + "\" data-bs-theme=\"" +
            (night ? "dark" : "light") + "\"><body class=\"" + page + "\">";
    const size_t split = std::min(tags.find("<body"), tags.size());
    std::string html   = tags.substr(0, split) + "<head><style>";
    html += BASE_CSS;
    html += "</style>";
    if (night)
        html += std::string("<style>") + NIGHT_CSS + "</style>";
    html += "<style>";
    html += css;
    html += "</style>";
    html += "</head>" + tags.substr(split);
    html += layoutRuby(largeSvgToPictures(noPage ? openDetails(body) : body));
    html += "</body></html>";
    return html;
}

void revealHint(std::string& body, const std::string& id)
{
    auto replace = [&body](const std::string& from, const std::string& to) {
        size_t at = body.find(from);
        if (at != std::string::npos)
            body.replace(at, from.size(), to);
    };
    replace("href=\"anki-hint:" + id + "\"", "href=\"anki-hint:" + id + "\" style=\"display: none\"");
    replace("id=\"" + id + "\" class=hint style=\"display: none\"", "id=\"" + id + "\" class=hint");
}

std::string revealHintCode(const std::string& id)
{
    return "(function(){var l=document.querySelector('a[href=\"anki-hint:" + id +
           "\"]');if(l)l.style.display='none';var d=document.getElementById('" + id +
           "');if(d)d.style.display='block';})()";
}

} // namespace card_document
