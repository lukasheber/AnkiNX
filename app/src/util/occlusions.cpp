#include "util/occlusions.hpp"

std::vector<Occlusion> occlusionsFor(const anki::json& card, const char* side)
{
    std::vector<Occlusion> out;
    const anki::json& all = card["occlusions"];
    if (!all.is_object() || !all[side].is_array())
        return out;
    for (const auto& j : all[side])
    {
        Occlusion s;
        std::string state = j.value("state", "active");
        s.state = state == "inactive" ? Occlusion::State::Inactive
                  : state == "highlight" ? Occlusion::State::Highlight
                                         : Occlusion::State::Active;
        std::string kind = j.value("shape", "rect");
        s.kind = kind == "ellipse" ? Occlusion::Kind::Ellipse
                 : kind == "polygon" ? Occlusion::Kind::Polygon
                 : kind == "text"    ? Occlusion::Kind::Text
                                     : Occlusion::Kind::Rect;
        s.occludeInactive = j.value("occlude_inactive", false);
        s.left     = j.value("left", 0.0f);
        s.top      = j.value("top", 0.0f);
        s.width    = j.value("width", 0.0f);
        s.height   = j.value("height", 0.0f);
        s.rx       = j.value("rx", 0.0f);
        s.ry       = j.value("ry", 0.0f);
        s.angle    = j.value("angle", 0.0f);
        s.text     = j.value("text", "");
        s.scale    = j.value("scale", 1.0f);
        s.fontSize = j.value("font_size", 0.0f);
        s.fill     = j.value("fill", "");
        for (const auto& p : j.value("points", anki::json::array()))
            s.points.emplace_back(p[0].get<float>(), p[1].get<float>());
        out.push_back(std::move(s));
    }
    return out;
}
