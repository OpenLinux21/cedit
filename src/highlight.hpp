#pragma once
#include <string>

// ============================================================ C syntax highlighting
// Style chars: A plain B keyword C type D string E char F number G preprocessor H comment
// Same char +8: error line background, +16: warning line background
inline constexpr int STYLE_BASE = 8, STYLE_COUNT = 24;

void lexC(const std::string &text, std::string &styles);
