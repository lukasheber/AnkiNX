#include "script/html_parse.hpp"

#include <algorithm>
#include <cctype>
#include <gumbo.h>
#include <unordered_map>
#include <vector>

namespace
{

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

class Writer
{
  public:
    Writer(JSContext* ctx, const std::string& html)
        : ctx(ctx)
        , html(html)
        , out(JS_NewArray(ctx))
    {
    }
    ~Writer()
    {
        for (auto& [name, value] : names)
            JS_FreeValue(ctx, value);
    }

    void children(const GumboVector& nodes, int depth = 0)
    {
        // Deeper than browsers go (512), elements are put side by side.
        if (depth < 512)
        {
            for (unsigned i = 0; i < nodes.length; i++)
                node((const GumboNode*)nodes.data[i], depth);
            return;
        }
        std::vector<const GumboNode*> next;
        auto add = [&](const GumboVector& more) {
            for (unsigned i = more.length; i > 0; i--)
                next.push_back((const GumboNode*)more.data[i - 1]);
        };
        add(nodes);
        while (!next.empty())
        {
            const GumboNode* source = next.back();
            next.pop_back();
            bool more = false; // (text stays in its element)
            if (source->type == GUMBO_NODE_ELEMENT || source->type == GUMBO_NODE_TEMPLATE)
            {
                const GumboVector& inside = source->v.element.children;
                for (unsigned i = 0; i < inside.length && !more; i++)
                {
                    GumboNodeType type = ((const GumboNode*)inside.data[i])->type;
                    more               = type == GUMBO_NODE_ELEMENT || type == GUMBO_NODE_TEMPLATE;
                }
            }
            node(source, more ? -1 : depth);
            if (more)
                add(source->v.element.children);
        }
    }

    void document(const GumboDocument& doc)
    {
        if (doc.has_doctype)
        {
            put(JS_NewInt32(ctx, 10));
            text(doc.name);
            text(doc.public_identifier);
            text(doc.system_identifier);
        }
        children(doc.children);
    }

    JSValue take() { return out; }

  private:
    void put(JSValue value) { JS_SetPropertyUint32(ctx, out, count++, value); }
    void text(const char* s) { put(JS_NewString(ctx, s ? s : "")); }

    // The names of tags and attributes: each made once.
    void name(const std::string& s)
    {
        auto it = names.find(s);
        if (it == names.end())
            it = names.emplace(s, JS_NewStringLen(ctx, s.data(), s.size())).first;
        put(JS_DupValue(ctx, it->second));
    }

    static std::string tagName(const GumboElement& element)
    {
        GumboStringPiece piece = element.original_tag;
        gumbo_tag_from_original_text(&piece);
        // SVG names are case-sensitive: linearGradient, clipPath, foreignObject.
        if (element.tag_namespace == GUMBO_NAMESPACE_SVG && piece.data)
            if (const char* svg = gumbo_normalize_svg_tagname(&piece))
                return svg;
        if (element.tag != GUMBO_TAG_UNKNOWN)
            return gumbo_normalized_tagname(element.tag);
        return lower(std::string(piece.data, piece.length));
    }

    static std::string attributeName(const GumboElement& element, const GumboAttribute& a)
    {
        switch (a.attr_namespace)
        {
            case GUMBO_ATTR_NAMESPACE_XLINK: return std::string("xlink:") + a.name;
            case GUMBO_ATTR_NAMESPACE_XML: return std::string("xml:") + a.name;
            case GUMBO_ATTR_NAMESPACE_XMLNS: return std::string(a.name) == "xmlns" ? "xmlns" : std::string("xmlns:") + a.name;
            default: return element.tag_namespace == GUMBO_NAMESPACE_HTML ? lower(a.name) : std::string(a.name);
        }
    }

    // What is in it is left out at a depth of -1.
    void node(const GumboNode* source, int depth)
    {
        switch (source->type)
        {
            case GUMBO_NODE_ELEMENT:
            case GUMBO_NODE_TEMPLATE:
            {
                const GumboElement& element = source->v.element;
                put(JS_NewInt32(ctx, 1));
                name(tagName(element));
                put(JS_NewInt32(ctx, (int)element.tag_namespace));
                put(JS_NewInt32(ctx, (int)element.attributes.length));
                for (unsigned i = 0; i < element.attributes.length; i++)
                {
                    auto* a = (const GumboAttribute*)element.attributes.data[i];
                    name(attributeName(element, *a));
                    text(a->value);
                }
                // With scripts on, what is in <noscript> is only text.
                size_t from = element.start_pos.offset + element.original_tag.length, to = element.end_pos.offset;
                if (element.tag == GUMBO_TAG_NOSCRIPT && element.original_tag.data && from <= to && to <= html.size())
                {
                    put(JS_NewInt32(ctx, 3));
                    put(JS_NewStringLen(ctx, html.data() + from, to - from));
                }
                else if (depth >= 0)
                    children(element.children, depth + 1);
                put(JS_NewInt32(ctx, 0));
                break;
            }
            case GUMBO_NODE_TEXT:
            case GUMBO_NODE_WHITESPACE:
            case GUMBO_NODE_CDATA:
                put(JS_NewInt32(ctx, 3));
                text(source->v.text.text);
                break;
            case GUMBO_NODE_COMMENT:
                put(JS_NewInt32(ctx, 8));
                text(source->v.text.text);
                break;
            default: break;
        }
    }

    JSContext* ctx;
    const std::string& html;
    JSValue out;
    uint32_t count = 0;
    std::unordered_map<std::string, JSValue> names;
};

} // namespace

JSValue parseHtml(JSContext* ctx, const std::string& html, const std::string& context)
{
    GumboOptions options = kGumboDefaultOptions;
    options.max_errors   = 0;
    if (!context.empty())
    {
        options.fragment_context = gumbo_tag_enum(context.c_str());
        if (options.fragment_context == GUMBO_TAG_UNKNOWN)
            options.fragment_context = GUMBO_TAG_DIV;
    }
    GumboOutput* output = gumbo_parse_with_options(&options, html.data(), html.size());
    Writer writer(ctx, html);
    if (context.empty())
        writer.document(output->document->v.document);
    else
        writer.children(output->root->v.element.children);
    gumbo_destroy_output(&options, output);
    return writer.take();
}
