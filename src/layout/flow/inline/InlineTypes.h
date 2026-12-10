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
    // A collapsible space: one ` ` token of text whose `white-space` collapses.
    // CSS Text 3 §4.1.3 removes such a space at the start of a line and at the
    // end of one, so the line builder has to know which runs they are; a
    // preserved space (`pre`) is content and is never removed.
    bool collapsible_space = false;
    // A zero-size placeholder records an out-of-flow child's position in the
    // line. It contributes neither ink, width nor baseline metrics.
    bool static_position = false;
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
