#include "layout/flow/TextOverflowUtils.h"

#include <string>

#include "core/platform_api/IGraphicsContext.h"
#include "layout/flow/TextMeasurer.h"

namespace Hummingbird::Layout::TextOverflowUtils {

std::string ellipsize_text_to_width(IGraphicsContext& context, std::string_view text, const TextStyle& text_style,
                                    float letter_spacing, float max_width) {
    if (max_width <= 0.0f) {
        return "";
    }
    constexpr std::string_view kEllipsis = "...";
    TextMeasurer measurer(context, text_style, letter_spacing);
    float ellipsis_width = measurer.measure(kEllipsis);
    if (ellipsis_width >= max_width) {
        return std::string(kEllipsis);
    }

    std::string out(text.substr(0, measurer.fit_prefix(text, max_width - ellipsis_width)));
    out += kEllipsis;
    return out;
}

}  // namespace Hummingbird::Layout::TextOverflowUtils
