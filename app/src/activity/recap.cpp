#include "activity/recap.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "view/forest_heatmap.hpp"
#include "view/forest_view.hpp"

using namespace brls::literals;

namespace
{

// the forest's frame, twice its scene's pixels, and the words under it
constexpr float FOREST_W = 640, FOREST_H = 360, FOREST_TOP = 56;
constexpr float UNDER    = FOREST_TOP + FOREST_H;
// the cards' progress, across the top
constexpr float BARS_Y = 22, BARS_X = 80, BARS_GAP = 6;
// the margin round a card's words, and the room the hints take at the foot
constexpr float MARGIN = 90, HINTS = 56;
// the animals' chips: two rows at most (recap.js CHIPS_MOST)
constexpr size_t CHIPS_MOST = 10;
// (recap.js: each stat in after the last, the animals one by one, the days filled in)
constexpr float STAT_STEP = 0.65f, FIRST_ANIMAL = 0.6f, FILL_FROM = 0.35f;

float stepFor(size_t n) { return std::min(0.8f, std::max(0.25f, (5.6f - FIRST_ANIMAL) / std::max<size_t>(1, n))); }

NVGcolor ink(float alpha = 1, float dim = 1)
{
    NVGcolor c = brls::Application::getTheme()["brls/text"];
    c.a        = alpha * dim;
    return c;
}

float fade(float t, float at, float over = 0.4f) { return std::clamp((t - at) / over, 0.0f, 1.0f); }

void font(NVGcontext* vg, float size)
{
    nvgFontFaceId(vg, brls::Application::getFont(brls::FONT_REGULAR));
    nvgFontSize(vg, size);
}

void line(NVGcontext* vg, float x, float y, const std::string& s, float size, NVGcolor color,
          int align = NVG_ALIGN_CENTER | NVG_ALIGN_BASELINE)
{
    if (s.empty() || color.a <= 0)
        return;
    font(vg, size);
    nvgFillColor(vg, color);
    nvgTextAlign(vg, align);
    nvgText(vg, x, y, s.c_str(), nullptr);
}

// a few lines, wrapped in `width`, centred on x
void para(NVGcontext* vg, float x, float y, float width, const std::string& s, float size, NVGcolor color)
{
    if (s.empty() || color.a <= 0)
        return;
    font(vg, size);
    nvgFillColor(vg, color);
    nvgTextLineHeight(vg, 1.25f);
    nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP);
    nvgTextBox(vg, x - width / 2, y, width, s.c_str(), nullptr);
}

float widthOf(NVGcontext* vg, const std::string& s, float size)
{
    font(vg, size);
    return nvgTextBounds(vg, 0, 0, s.c_str(), nullptr, nullptr);
}

std::string str(const anki::json& j, const char* key)
{
    return j.is_object() && j.contains(key) && j[key].is_string() ? j[key].get<std::string>() : "";
}

} // namespace

// The cards, drawn: their words, the year's heatmap where it is shown, and
// how far along they are.
class RecapCards : public brls::View
{
  public:
    explicit RecapCards(RecapActivity* recap)
        : recap(recap)
    {
        setFocusable(true);
        setHideHighlight(true);
    }

    void draw(NVGcontext* vg, float x, float y, float width, float height, brls::Style style,
              brls::FrameContext* ctx) override
    {
        const anki::json& T = recap->text;
        if (!T.is_object() || recap->at < 0)
        {
            line(vg, x + width / 2, y + height / 2, "…", 28, ink(0.6f));
            return;
        }
        const auto& order = T["order"];
        std::string k     = order[recap->at].get<std::string>();
        float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - recap->since).count();
        float cx = x + width / 2;

        // how far along: the cards before it whole, this one as it plays
        float span = (width - 2 * BARS_X - BARS_GAP * (float)(order.size() - 1)) / (float)order.size();
        float q    = length(k) > 0 ? std::clamp(t / length(k), 0.0f, 1.0f) : 1.0f;
        for (size_t i = 0; i < order.size(); i++)
        {
            float bx = x + BARS_X + (float)i * (span + BARS_GAP);
            nvgBeginPath(vg);
            nvgRoundedRect(vg, bx, y + BARS_Y, span, 4, 2);
            nvgFillColor(vg, ink(0.18f));
            nvgFill(vg);
            float done = (int)i < recap->at ? 1.0f : (int)i == recap->at ? q : 0.0f;
            if (done > 0)
            {
                nvgBeginPath(vg);
                nvgRoundedRect(vg, bx, y + BARS_Y, span * done, 4, 2);
                nvgFillColor(vg, ink(0.75f));
                nvgFill(vg);
            }
        }

        float under = y + UNDER, wide = width - 2 * MARGIN;
        if (k == "title")
        {
            const auto& c = T["title"];
            line(vg, cx, under + 42, str(c, "kick"), 24, ink(fade(t, 0), 0.65f));
            line(vg, cx, under + 118, str(c, "year"), 76, ink(fade(t, 0.2f)));
            line(vg, cx, under + 168, str(c, "under"), 24, ink(fade(t, 0.5f), 0.75f));
        }
        else if (k == "days")
        {
            const auto& c = T["days"];
            line(vg, cx, y + 150, str(c, "big"), 44, ink(fade(t, 0)));
            float fill = std::clamp((t - FILL_FROM) / fillTime(), 0.0f, 1.0f);
            recap->heatmap->reveal(fill);
            recap->heatmap->draw(vg, x + 60, y + 190, width - 120, 300);
            line(vg, cx, y + 500, str(c, "sub"), 26, ink(fade(t, FILL_FROM + 0.3f), 0.8f));
        }
        else if (k == "best")
        {
            const auto& c = T["best"];
            line(vg, cx, y + 110, str(c, "kick"), 26, ink(fade(t, 0), 0.65f));
            const auto& stats = c["stats"];
            float col = wide / (float)std::max<size_t>(1, stats.size());
            for (size_t i = 0; i < stats.size(); i++)
            {
                float a = fade(t, 0.25f + (float)i * STAT_STEP), sx = x + MARGIN + col * ((float)i + 0.5f);
                line(vg, sx, y + 290, str(stats[i], "value"), 40, ink(a));
                line(vg, sx, y + 336, str(stats[i], "what"), 22, ink(a, 0.65f));
                line(vg, sx, y + 370, str(stats[i], "when"), 20, ink(a, 0.65f));
            }
            para(vg, cx, y + 450, wide, str(c, "finished"), 22,
                 ink(fade(t, 0.25f + (float)stats.size() * STAT_STEP + 0.4f), 0.8f));
        }
        else if (k == "animals")
            animals(vg, cx, under, wide, t);
        else if (k == "label")
        {
            const auto& c = T["label"];
            line(vg, cx, under + 42, str(c, "kick"), 24, ink(fade(t, 0), 0.65f));
            line(vg, cx, under + 104, str(c, "title"), 44, ink(fade(t, 0.2f)));
            para(vg, cx, under + 128, wide, str(c, "line"), 24, ink(fade(t, 0.6f), 0.8f));
        }
        else if (k == "summary")
            summary(vg, x, y, width, cx, wide);
    }

    // how long a card plays, for its progress bar (recap.js PLAY)
    float length(const std::string& k) const
    {
        const anki::json& T = recap->text;
        if (k == "title" || k == "label")
            return 1.2f;
        if (k == "days")
            return FILL_FROM + fillTime();
        if (k == "best")
            return 0.25f + (float)T["best"]["stats"].size() * STAT_STEP + 1.1f;
        if (k == "animals")
        {
            size_t n = T["animals"]["list"].size();
            return FIRST_ANIMAL + (float)n * stepFor(n);
        }
        return 0;
    }

  private:
    // (recap.js: a day studied a step, so a long year takes longer, 1.4 to 4.4 s)
    float fillTime() const
    {
        float n = (float)recap->text["days"].value("n", 0);
        return std::clamp(n * 0.013f, 1.4f, 4.4f);
    }

    void animals(NVGcontext* vg, float cx, float under, float wide, float t)
    {
        const auto& c    = recap->text["animals"];
        const auto& list = c["list"];
        size_t n         = list.size();
        float step       = stepFor(n);
        line(vg, cx, under + 46, str(c, "big"), 34, ink(fade(t, FIRST_ANIMAL)));
        // the chips: each animal's name and day, one after another, in rows centred
        std::vector<std::string> chips;
        bool many = n > CHIPS_MOST;
        for (size_t i = 0; i < (many ? CHIPS_MOST - 1 : n); i++)
            chips.push_back(str(list[i], "name") + "  " + str(list[i], "when"));
        if (many)
            chips.push_back(str(c, "more"));
        constexpr float SIZE = 20, PAD = 14, GAP = 10, ROW = 42;
        std::vector<std::vector<std::pair<size_t, float>>> rows(1);
        float used = 0;
        for (size_t i = 0; i < chips.size(); i++)
        {
            float w = widthOf(vg, chips[i], SIZE) + 2 * PAD;
            if (!rows.back().empty() && used + GAP + w > wide)
            {
                rows.emplace_back();
                used = 0;
            }
            used += (rows.back().empty() ? 0 : GAP) + w;
            rows.back().push_back({ i, w });
        }
        float ry = under + 76;
        for (const auto& row : rows)
        {
            float total = 0;
            for (const auto& [i, w] : row)
                total += w + (total > 0 ? GAP : 0);
            float rx = cx - total / 2;
            for (const auto& [i, w] : row)
            {
                float a = fade(t, FIRST_ANIMAL + (float)std::min(i, n - 1) * step, 0.3f);
                nvgBeginPath(vg);
                nvgRoundedRect(vg, rx, ry, w, ROW - 8, (ROW - 8) / 2);
                nvgFillColor(vg, ink(a, 0.12f));
                nvgFill(vg);
                line(vg, rx + w / 2, ry + (ROW - 8) / 2, chips[i], SIZE, ink(a, 0.9f), NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
                rx += w + GAP;
            }
            ry += ROW;
        }
    }

    // the year in one screen (recap.js picture): the four numbers, the
    // heatmap, the bests
    void summary(NVGcontext* vg, float x, float y, float width, float cx, float wide)
    {
        const auto& c = recap->text["summary"];
        line(vg, cx, y + 92, str(c, "kick"), 32, ink());
        const auto& numbers = c["numbers"];
        float col           = wide / (float)std::max<size_t>(1, numbers.size());
        for (size_t i = 0; i < numbers.size(); i++)
        {
            float sx = x + MARGIN + col * ((float)i + 0.5f);
            line(vg, sx, y + 172, str(numbers[i], "value"), 44, ink());
            line(vg, sx, y + 204, str(numbers[i], "unit"), 20, ink(1, 0.65f));
        }
        recap->heatmap->reveal(1);
        recap->heatmap->draw(vg, x + 60, y + 222, width - 120, 300);
        const auto& bests = c["bests"];
        col               = wide / (float)std::max<size_t>(1, bests.size());
        for (size_t i = 0; i < bests.size(); i++)
        {
            float sx = x + MARGIN + col * ((float)i + 0.5f);
            line(vg, sx, y + 520, str(bests[i], "what"), 19, ink(1, 0.65f));
            line(vg, sx, y + 554, str(bests[i], "value"), 28, ink());
            line(vg, sx, y + 584, str(bests[i], "when"), 19, ink(1, 0.65f));
        }
    }

    RecapActivity* recap;
};

RecapActivity::RecapActivity(std::string data, const ForestView* running)
    : data(std::move(data))
    , running(running)
{
}

RecapActivity::~RecapActivity()
{
    *alive = false;
    delete heatmap;
}

void RecapActivity::answer(int year, bool early, const std::string& how)
{
    brls::async([year, early, how] {
        try
        {
            anki::call("forest_recap", { { "year", year }, { "how", how }, { "early", early } });
        }
        catch (const anki::Error& e)
        {
            brls::Logger::error("forest recap: {}", e.what());
        }
    });
}

brls::View* RecapActivity::createContentView()
{
    root = new brls::Box(brls::Axis::COLUMN);
    root->setWidthPercentage(100);
    root->setHeightPercentage(100);
    root->setBackgroundColor(brls::Application::getTheme()["brls/background"]);

    auto* cards = new RecapCards(this);
    cards->setWidthPercentage(100);
    cards->setHeightPercentage(100);
    root->addView(cards);

    forest = new ForestView(false);
    forest->setPositionType(brls::PositionType::ABSOLUTE);
    forest->setPositionTop(FOREST_TOP);
    forest->setPositionLeft((brls::Application::contentWidth - FOREST_W) / 2);
    forest->setWidth(FOREST_W);
    forest->setHeight(FOREST_H);
    forest->setVisibility(brls::Visibility::INVISIBLE);
    root->addView(forest);
    if (running)
        forest->share(*running);
    else
        forest->show(data);

    auto* hints = new brls::Hints();
    hints->setPositionType(brls::PositionType::ABSOLUTE);
    hints->setPositionBottom(0);
    hints->setPositionRight(0);
    hints->setPadding(10, 40, 14, 40);
    root->addView(hints);

    // (on the cards, which have the focus: the hints are theirs)
    cards->registerAction("ankinx/stats/next"_i18n, brls::BUTTON_A, [this](brls::View*) {
        if (text.is_object() && at + 1 >= (int)text["order"].size())
            brls::Application::popActivity();
        else
            go(at + 1);
        return true;
    });
    cards->registerAction("hints/back"_i18n, brls::BUTTON_B, [](brls::View*) {
        brls::Application::popActivity();
        return true;
    });
    cards->registerAction("", brls::BUTTON_RIGHT, [this](brls::View*) {
        go(at + 1);
        return true;
    }, true, true);
    cards->registerAction("", brls::BUTTON_LEFT, [this](brls::View*) {
        go(at - 1);
        return true;
    }, true, true);
    cards->registerAction("…", brls::BUTTON_X, [this](brls::View*) {
        if (text.is_object())
            go((int)text["order"].size() - 1);
        return true;
    });
    cards->registerAction("…", brls::BUTTON_Y, [this](brls::View*) {
        go(0);
        return true;
    });
    cards->setActionAvailable(brls::BUTTON_X, false);
    cards->setActionAvailable(brls::BUTTON_Y, false);
    // a tap: on, or back on the left third (recap.js: the body's click)
    root->addGestureRecognizer(new brls::TapGestureRecognizer([this](brls::TapGestureStatus status, brls::Sound*) {
        if (status.state != brls::GestureState::END)
            return;
        bool back = at > 0 && status.position.x < brls::Application::contentWidth * 0.3f;
        go(at + (back ? -1 : 1));
    }));

    // the year's heatmap, on a forest thread of its own; its words from the same runner
    heatmap = new ForestHeatmap(true);
    heatmap->setData(data);
    heatmap->query("recap", "{}", [this](const std::string& answer) { words(anki::json::parse(answer, nullptr, false)); });
    return root;
}

void RecapActivity::words(const anki::json& w)
{
    if (!w.is_object() || !w["order"].is_array() || w["order"].empty())
    {
        brls::Logger::error("forest recap: no words");
        return;
    }
    text = w;
    // (opened: its card isn't offered again; in December, until January's, for the whole year)
    answer(text.value("year", 0), text.value("early", false), "opened");
    auto* cards = root->getChildren()[0];
    cards->updateActionHint(brls::BUTTON_X, str(text, "skip"));
    cards->updateActionHint(brls::BUTTON_Y, str(text, "again"));
    go(0);
}

void RecapActivity::go(int i)
{
    if (!text.is_object() || i < 0 || i >= (int)text["order"].size())
        return;
    at    = i;
    since = std::chrono::steady_clock::now();
    std::string k = text["order"][i].get<std::string>();
    forest->setVisibility(k == "title" || k == "animals" || k == "label" ? brls::Visibility::VISIBLE
                                                                         : brls::Visibility::INVISIBLE);
    int last    = (int)text["order"].size() - 1;
    auto* cards = root->getChildren()[0];
    // (no skip on the summary, nor just before it; watch again on the summary)
    cards->setActionAvailable(brls::BUTTON_X, i < last - 1);
    cards->setActionAvailable(brls::BUTTON_Y, i == last);
    cards->updateActionHint(brls::BUTTON_A, i == last ? str(text, "close") : "ankinx/stats/next"_i18n);
    brls::Application::getGlobalHintsUpdateEvent()->fire();
}
