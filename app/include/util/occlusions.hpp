#pragma once

#include <vector>

#include "anki/api.hpp"
#include "view/card_view.hpp"

// Image Occlusion shapes of one side ("question" or "answer"), from the
// "occlusions" of next_card or preview_card; none for other cards.
std::vector<Occlusion> occlusionsFor(const anki::json& card, const char* side);
