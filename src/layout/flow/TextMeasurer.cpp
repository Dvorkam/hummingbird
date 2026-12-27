#include "layout/flow/TextMeasurer.h"

#include <string>

#include "core/platform_api/IGraphicsContext.h"
#include "core/utils/Utf8Utils.h"

namespace Hummingbird::Layout {

TextMeasurer::TextMeasurer(IGraphicsContext& context, const TextStyle& text_style, float letter_spacing)
    : context_(context), text_style_(text_style), letter_spacing_(letter_spacing) {}

// `letter-spacing` follows EVERY character, the last one of a run and spaces
// included. CSS Text 3 §8.2 describes the spacing as added between adjacent
// characters and says a UA "should not" leave it at a line's edge; Chrome and
// Firefox nevertheless add it after each character, the last on the line too,
// and that is what is matched here. It is also the only rule that composes:
// a word is one run and the space after it another, so spacing only BETWEEN a
// run's characters dropped two spacings at every word gap. seznamzpravy's
// `letter-spacing: 1.8px` author names had a 3px gap where Chrome has 6.6px,
// and "RADEK KEDROŇ" read as one word (T-TEXT-MISSING-SPACES-1).
template <typename Visit>
void TextMeasurer::walk(std::string_view text, Visit&& visit) const {
    size_t index = 0;
    while (index < text.size()) {
        size_t next = Core::Utils::next_codepoint(text, index);
        if (next <= index) {
            break;
        }
        std::string glyph(text.substr(index, next - index));
        if (!visit(next, context_.measure_text(glyph, text_style_).width + letter_spacing_)) {
            break;
        }
        index = next;
    }
}

float TextMeasurer::measure(std::string_view text) const {
    float width = 0.0f;
    walk(text, [&](size_t /*end*/, float advance) {
        width += advance;
        return true;
    });
    return width;
}

size_t TextMeasurer::fit_prefix(std::string_view text, float max_width) const {
    float width = 0.0f;
    size_t fitted = 0;
    walk(text, [&](size_t end, float advance) {
        if (width + advance > max_width) {
            return false;
        }
        width += advance;
        fitted = end;
        return true;
    });
    return fitted;
}

}  // namespace Hummingbird::Layout
