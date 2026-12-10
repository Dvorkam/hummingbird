#pragma once

#include <cstddef>
#include <optional>
#include <vector>

namespace Hummingbird {
class IGraphicsContext;
}

namespace Hummingbird::Layout {

struct InlineRun;
struct InlineFragment;

// What the inline formatting context knows about the box its participants sit
// in. Measurement used to receive nothing but the graphics context, which meant
// a replaced participant had no containing block to resolve a percentage
// against and fell back to the bare token magnitude — `max-width: 100%` became
// `max-width: 100px`, so an inline image was a hundred pixels wide while the
// same image as a block was four hundred (T-LAYOUT-REPLACED-MINMAX-1c).
//
// `percent_basis` is the containing block's CONTENT width. It is absent during
// an intrinsic-measurement pass, where the available width is the 100000px
// probe rather than a containing block: absent means indefinite, which is the
// one thing a probe must never be mistaken for.
struct InlineMeasureContext {
    std::optional<float> percent_basis;
    // The containing block's content HEIGHT, when it has a definite one. Absent
    // means indefinite -- the usual answer, since a block's height normally
    // comes from its content (story 10.4.2).
    std::optional<float> percent_height_basis;
    // This pass measures the block's MIN-CONTENT width. `overflow-wrap:
    // break-word` offers no break opportunities to it (CSS Text 3 §5.5: they
    // "are not considered when calculating min-content intrinsic sizes"), so a
    // text box keeps each word whole and the narrowest the block can be is its
    // longest word, not one character.
    bool min_content = false;
};

class IInlineParticipant {
public:
    virtual ~IInlineParticipant() = default;

    virtual void reset_inline_layout() = 0;
    virtual void measure_inline(IGraphicsContext& context, const InlineMeasureContext& measure) = 0;
    virtual void collect_inline_runs(IGraphicsContext& context, std::vector<InlineRun>& runs) = 0;
    virtual void apply_inline_fragment(size_t local_index, const InlineFragment& fragment, const InlineRun& run) = 0;
    virtual void finalize_inline_layout() = 0;
    virtual void offset_inline_layout(float dx, float dy) = 0;
};

}  // namespace Hummingbird::Layout
