#include "view/day_cell.hpp"

#include <cmath>

namespace
{

constexpr float BAR_W = 34;
constexpr float BAR_H = 76;

} // namespace

DayCell::DayCell(const std::string& name)
    : brls::Box(brls::Axis::COLUMN)
{
    brls::Theme theme = brls::Application::getTheme();
    setFocusable(true);
    setAlignItems(brls::AlignItems::CENTER);
    setPadding(14, 4, 12, 4);
    setCornerRadius(4);
    setHighlightCornerRadius(6);
    addGestureRecognizer(new brls::TapGestureRecognizer(this));

    auto* day = new brls::Label();
    day->setText(name);
    day->setFontSize(20);
    addView(day);

    auto* track = new brls::Box(brls::Axis::COLUMN);
    track->setDimensions(BAR_W, BAR_H);
    track->setMarginTop(12);
    track->setMarginBottom(10);
    track->setCornerRadius(5);
    track->setBorderThickness(1);
    track->setBorderColor(theme["brls/text_disabled"]);
    track->setJustifyContent(brls::JustifyContent::FLEX_END);
    bar = new brls::Box();
    bar->setWidth(BAR_W);
    bar->setCornerRadius(5);
    bar->setBackgroundColor(theme["brls/list/listItem_value_color"]);
    track->addView(bar);
    addView(track);

    label = new brls::Label();
    label->setFontSize(18);
    addView(label);
}

void DayCell::setShare(double share)
{
    brls::Theme theme = brls::Application::getTheme();
    int percent       = (int)std::lround(share * 100);
    label->setText(std::to_string(percent) + "%");
    label->setTextColor(percent == 0 ? theme["brls/text_disabled"] : theme["brls/list/listItem_value_color"]);
    bar->setHeight(BAR_H * percent / 100);
    bar->setVisibility(percent == 0 ? brls::Visibility::INVISIBLE : brls::Visibility::VISIBLE);
}
