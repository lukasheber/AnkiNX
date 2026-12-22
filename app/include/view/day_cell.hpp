#pragma once

#include <borealis.hpp>
#include <string>

// One weekday of Easy Days' row: its name, a bar as high as its share of the
// usual reviews, and that share ("50%").
class DayCell : public brls::Box
{
  public:
    explicit DayCell(const std::string& name);

    // 0 to 1.
    void setShare(double share);

  private:
    brls::Box* bar     = nullptr;
    brls::Label* label = nullptr;
};
