#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "layout/geometry/Geometry.h"

namespace Hummingbird::Layout {

class RenderObject;  // fwd

enum class InlineVerticalAlign {
    Baseline,
    Top,
    Middle,
    Bottom,
};

struct InlineRun {
    RenderObject* owner = nullptr;
    size_t local_index = 0;
    std::string text;
    float width = 0.0f;
    float height = 0.0f;
    float ascent = 0.0f;
    InlineVerticalAlign vertical_align = InlineVerticalAlign::Baseline;
    // No soft wrap opportunity BEFORE this run.
    //
    // `white-space: nowrap` on an inline forbids breaking inside it, and the
    // line builder is the only thing that can honour that — it sees a flat list
    // of runs and, without this, will break between any two of them. The block's
    // own `white-space` was already respected (via the wrap-width sentinel); an
    // INLINE's was not, so a nowrap span's children were split like any others.
    //
    // seznam.cz's headline badge is `<span class="white-space-no-wrap">&nbsp;<div
    // …><button>…</button></div></span>`: the nbsp stayed on the headline's last
    // line and the badge dropped below it. The badge has `opacity: 0`, so what a
    // reader sees is a blank line under some headlines and not others, depending
    // on how the title happened to wrap (T-LAYOUT-INLINE-NOWRAP-1).
    bool no_break_before = false;
    // A break before this run is allowed only to stop its word overflowing the
    // line: `overflow-wrap: break-word` (and its alias `word-wrap`). CSS Text 3
    // §5.5 lets "an otherwise unbreakable sequence of characters" break at an
    // arbitrary point "if there are no otherwise-acceptable break points in
    // the line". A word under that rule arrives as one run per character: the
    // first keeps its ordinary opportunity (the one after the space before
    // it) and every later one carries this flag. The line builder keeps the
    // word together, moves it to a fresh line when it does not fit, and breaks
    // at a flagged run only when the word is wider than a whole line.
    //
    // Before the flag existed each character was an ordinary run, so a line
    // ended wherever it filled: "Bio předp / ověď" in the weather card on
    // search.seznam.cz, where a browser moves the whole word down
    // (T-TEXT-BREAK-WORD-MID-WORD-1).
    bool emergency_break_before = false;
    // A collapsible space: one ` ` token of text whose `white-space` collapses.
    // CSS Text 3 §4.1.3 removes such a space at the start of a line and at the
    // end of one, so the line builder has to know which runs they are; a
    // preserved space (`pre`) is content and is never removed.
    bool collapsible_space = false;
    // A zero-size placeholder records an out-of-flow child's position in the
    // line. It contributes neither ink, width nor baseline metrics.
    bool static_position = false;
    // Set on an ATOMIC inline's run (an inline-block or inline-flex, a replaced
    // element, an inline with padding or a border). `width`, `height` and
    // `ascent` above then describe the box's MARGIN box, which is what takes
    // room on a line (CSS 2.1 §10.8.1: "for replaced elements, inline-block
    // elements ... this is the height of their margin box"; horizontally the
    // margins of every inline-level box take room, §8.3). This is where the
    // BORDER box sits inside it: `x`/`y` are the left and top margins.
    // Built by `InlineLayout::make_atomic_inline_run` and read back by
    // `InlineLayout::atomic_inline_border_box`, nowhere else.
    Rect atomic_border_box{};
};

struct InlineFragment {
    size_t run_index = 0;
    size_t line_index = 0;
    Rect rect;
    float ascent = 0.0f;
};

struct InlineLine {
    float height = 0.0f;
    float ascent = 0.0f;
    float descent = 0.0f;
    std::vector<InlineFragment> fragments;
};

}  // namespace Hummingbird::Layout
