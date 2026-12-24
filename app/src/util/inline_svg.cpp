#include "util/inline_svg.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace
{

// Elements an <svg> may have and still be laid out one by one.
const int LARGE_SVG = 300;

bool startsWithTag(const std::string& html, size_t at, const char* tag)
{
    size_t len = std::char_traits<char>::length(tag);
    if (at + 1 + len > html.size() || html[at] != '<')
        return false;
    for (size_t i = 0; i < len; i++)
        if (std::tolower((unsigned char)html[at + 1 + i]) != tag[i])
            return false;
    char next = at + 1 + len < html.size() ? html[at + 1 + len] : '>';
    return std::isspace((unsigned char)next) || next == '>' || next == '/';
}

size_t findCaseless(const std::string& html, const std::string& needle, size_t from)
{
    for (size_t i = from; i + needle.size() <= html.size(); i++)
    {
        size_t k = 0;
        while (k < needle.size() && std::tolower((unsigned char)html[i + k]) == needle[k])
            k++;
        if (k == needle.size())
            return i;
    }
    return std::string::npos;
}

// Attribute of the element whose start tag is `tag` ("<svg a=... >").
std::string attribute(const std::string& tag, const std::string& name)
{
    for (size_t at = findCaseless(tag, name, 0); at != std::string::npos; at = findCaseless(tag, name, at + 1))
    {
        if (at == 0 || !std::isspace((unsigned char)tag[at - 1]))
            continue;
        size_t i = at + name.size();
        while (i < tag.size() && std::isspace((unsigned char)tag[i]))
            i++;
        if (i >= tag.size() || tag[i] != '=')
            continue;
        i++;
        while (i < tag.size() && std::isspace((unsigned char)tag[i]))
            i++;
        char quote = i < tag.size() ? tag[i] : 0;
        if (quote == '"' || quote == '\'')
        {
            size_t end = tag.find(quote, i + 1);
            return end == std::string::npos ? "" : tag.substr(i + 1, end - i - 1);
        }
        size_t end = i;
        while (end < tag.size() && !std::isspace((unsigned char)tag[end]) && tag[end] != '>')
            end++;
        return tag.substr(i, end - i);
    }
    return "";
}

// Text as the payload of a data: URI inside an attribute.
std::string escapeUri(const std::string& s)
{
    std::string out;
    out.reserve(s.size() + s.size() / 4);
    for (char c : s)
    {
        if ((unsigned char)c > ' ' && !std::strchr("%\"'<>&#", c))
        {
            out += c;
            continue;
        }
        char hex[4];
        std::snprintf(hex, sizeof hex, "%%%02X", (unsigned char)c);
        out += hex;
    }
    return out;
}

// <svg src="data:...">, all else about the element as it was.
std::string toPicture(const std::string& svg)
{
    size_t tagEnd    = svg.find('>');
    std::string tag  = svg.substr(0, tagEnd);
    std::string body = svg;
    // lunasvg needs the SVG namespace; inline SVG in HTML may omit it.
    if (findCaseless(tag, "xmlns=", 0) == std::string::npos)
        body.insert(4, " xmlns=\"http://www.w3.org/2000/svg\"");
    bool ink = findCaseless(svg, "currentcolor", 0) != std::string::npos;
    return tag + " src=\"data:image/svg+xml" + (ink ? ";ink," : ",") + escapeUri(body) + "\"></svg>";
}

} // namespace

std::string largeSvgToPictures(const std::string& html)
{
    if (findCaseless(html, "<svg", 0) == std::string::npos)
        return html;
    std::string out;
    size_t i = 0;
    while (i < html.size())
    {
        size_t lt = html.find('<', i);
        if (lt == std::string::npos)
        {
            out.append(html, i, std::string::npos);
            break;
        }
        out.append(html, i, lt - i);
        // Script and style text is copied as is.
        bool raw = startsWithTag(html, lt, "script") || startsWithTag(html, lt, "style");
        if (raw)
        {
            std::string close = startsWithTag(html, lt, "script") ? "</script" : "</style";
            size_t end        = findCaseless(html, close, lt + 1);
            end               = end == std::string::npos ? html.size() : html.find('>', end);
            end               = end == std::string::npos ? html.size() : end + 1;
            out.append(html, lt, end - lt);
            i = end;
            continue;
        }
        if (startsWithTag(html, lt, "svg"))
        {
            // The matching </svg>, allowing nested <svg>.
            int depth  = 0;
            size_t pos = lt;
            size_t end = std::string::npos;
            while (pos < html.size())
            {
                size_t open  = findCaseless(html, "<svg", pos + 1);
                size_t close = findCaseless(html, "</svg", pos + 1);
                if (close == std::string::npos)
                    break;
                if (open != std::string::npos && open < close)
                {
                    depth++;
                    pos = open;
                    continue;
                }
                if (depth == 0)
                {
                    end = html.find('>', close);
                    break;
                }
                depth--;
                pos = close;
            }
            if (end != std::string::npos)
            {
                std::string svg = html.substr(lt, end + 1 - lt);
                bool large      = std::count(svg.begin(), svg.end(), '<') > 2 * LARGE_SVG;
                out += large ? toPicture(svg) : svg;
                i = end + 1;
                continue;
            }
        }
        out += '<';
        i = lt + 1;
    }
    return out;
}

std::string svgInColor(std::string svg, const std::string& color)
{
    // (lunasvg knows the keyword in this case only)
    const std::string keyword = "currentColor";
    for (size_t at = findCaseless(svg, "currentcolor", 0); at != std::string::npos;
         at        = findCaseless(svg, "currentcolor", at + keyword.size()))
        svg.replace(at, keyword.size(), keyword);
    size_t root = findCaseless(svg, "<svg", 0);
    while (root != std::string::npos && !startsWithTag(svg, root, "svg"))
        root = findCaseless(svg, "<svg", root + 1);
    if (root == std::string::npos)
        return svg;
    // (last in the tag: lunasvg takes a tag's attributes from the last one to
    // the first, and what a fill means when it gets there)
    size_t end = svg.find('>', root);
    if (end != std::string::npos && attribute(svg.substr(root, end - root + 1), "color").empty())
        svg.insert(svg[end - 1] == '/' ? end - 1 : end, " color=\"" + color + "\"");
    return svg;
}
