#pragma once

#include <cstddef>
#include <string_view>

namespace Hummingbird {
class IGraphicsContext;
struct TextStyle;
}  // namespace Hummingbird

namespace Hummingbird::Layout {
class TextMeasurer {
public:
    TextMeasurer(IGraphicsContext& context, const TextStyle& text_style, float letter_spacing);
    // The advance of `text`: every character's width plus the letter spacing
    // that follows it (the last character's included).
    float measure(std::string_view text) const;
    // The byte length of the longest prefix of `text`, cut between characters,
    // whose `measure` does not exceed `max_width`. Zero when not even the first
    // character fits. Every "how much of this fits" question goes through here,
    // so cutting and measuring cannot disagree about where the spacing goes.
    size_t fit_prefix(std::string_view text, float max_width) const;

private:
    // Calls `visit(end_offset, advance)` per character until it returns false.
    template <typename Visit>
    void walk(std::string_view text, Visit&& visit) const;

    IGraphicsContext& context_;
    const TextStyle& text_style_;
    float letter_spacing_ = 0.0f;
};
}  // namespace Hummingbird::Layout
