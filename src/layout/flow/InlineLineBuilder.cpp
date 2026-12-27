#include "layout/flow/InlineLineBuilder.h"

#include <algorithm>
#include <utility>

#include "layout/RenderObject.h"
#include "layout/geometry/Geometry.h"

namespace Hummingbird::Layout {

namespace {
float resolve_run_ascent(const InlineRun& run) {
    if (run.ascent > 0.0f) {
        return std::min(run.ascent, run.height > 0.0f ? run.height : run.ascent);
    }
    return run.height;
}
}  // namespace

void InlineLineBuilder::reset() {
    m_runs.clear();
}

void InlineLineBuilder::add_run(const InlineRun& run) {
    m_runs.push_back(run);
}

bool InlineLineBuilder::should_wrap(float max_width, const LayoutCursor& cursor, float next_width) const {
    return max_width > 0.0f && cursor.x > 0.0f && (cursor.x + next_width) > max_width;
}

// What has to fit after the cursor for there to be no wrap before run `index`.
//
// For most runs that is the run. A word under `overflow-wrap: break-word`
// arrives as one run per character, and breaking inside it is the last resort
// (see `InlineRun::emergency_break_before`), so at its first run the question
// is whether the WHOLE word fits: if not, and the line already holds something,
// the word moves down whole. At a later run of the word the answer is the run
// itself -- that is only reached overflowing when the word started its line
// and is wider than it, the one case the property allows a break inside.
float InlineLineBuilder::width_kept_together(size_t index) const {
    float width = m_runs[index].width;
    if (m_runs[index].emergency_break_before) {
        return width;
    }
    for (size_t next = index + 1; next < m_runs.size() && m_runs[next].emergency_break_before; ++next) {
        width += m_runs[next].width;
    }
    return width;
}

void InlineLineBuilder::advance_line(LayoutCursor& cursor) {
    cursor.y += cursor.line_height;
    cursor.x = 0.0f;
    cursor.line_height = 0.0f;
    ++cursor.line_index;
}

// A line that ends at a wrap loses the collapsible spaces at its end (CSS Text
// 3 §4.1.3): they hang past the edge rather than push the next word down, and
// they take no room, so `text-align: right` puts the last WORD at the edge
// rather than a space's width short of it. They keep their fragments, at zero
// width, so their owners still have a place on the line.
//
// Only at a wrap. The last line of a group may be continued by the next group
// (text after a float), and a space there is between two words.
void InlineLineBuilder::remove_trailing_collapsible_spaces(InlineLine& line) const {
    for (auto it = line.fragments.rbegin(); it != line.fragments.rend(); ++it) {
        const auto& run = m_runs[it->run_index];
        if (run.static_position) {
            continue;
        }
        if (!run.collapsible_space) {
            return;
        }
        it->rect.width = 0.0f;
    }
}

InlineFragment InlineLineBuilder::build_fragment(size_t run_index, const LayoutCursor& cursor,
                                                 const InlineRun& run) const {
    InlineFragment fragment;
    fragment.run_index = run_index;
    fragment.line_index = cursor.line_index;
    fragment.rect = {cursor.x, cursor.y, run.width, run.height};
    fragment.ascent = resolve_run_ascent(run);
    return fragment;
}

std::vector<InlineLine> InlineLineBuilder::layout(float max_width, float start_x) {
    std::vector<InlineLine> lines;
    lines.reserve(m_runs.size());

    LayoutCursor cursor{start_x, 0.0f, 0.0f, 0};
    bool has_line = false;
    InlineLine current_line;
    float line_ascent = 0.0f;
    float line_descent = 0.0f;
    float line_top = 0.0f;

    auto finalize_line = [&](InlineLine& line) {
        if (!has_line || line.fragments.empty()) {
            return;
        }
        line.ascent = line_ascent;
        line.descent = line_descent;
        line.height = line_ascent + line_descent;
        bool preceding_content = false;
        for (auto& fragment : line.fragments) {
            const auto& run = m_runs[fragment.run_index];
            if (run.static_position) {
                fragment.rect.y = line_top;
                if (!run.owner->static_position_is_inline() && preceding_content) {
                    fragment.rect.y += line.height;
                }
                continue;
            }
            preceding_content = true;
            float run_ascent = resolve_run_ascent(run);
            switch (run.vertical_align) {
                case InlineVerticalAlign::Top:
                    fragment.rect.y = line_top;
                    break;
                case InlineVerticalAlign::Middle:
                    fragment.rect.y = line_top + std::max(0.0f, (line.height - run.height) * 0.5f);
                    break;
                case InlineVerticalAlign::Bottom:
                    fragment.rect.y = line_top + std::max(0.0f, line.height - run.height);
                    break;
                case InlineVerticalAlign::Baseline:
                default:
                    fragment.rect.y = line_top + (line_ascent - run_ascent);
                    break;
            }
        }
        cursor.line_height = line.height;
    };

    // Whether the current line holds anything a reader can see yet. The first
    // line of a group that starts part-way along (`start_x > 0`) continues a
    // line an earlier group began, so it already has content. This reads a
    // POSITION as a fact about content: a continuing group that starts at
    // x = 0 (the earlier group left nothing with width) is taken for a fresh
    // line, and removing its leading space is right there too.
    bool line_has_content = start_x > 0.0f;
    // Whether the last run placed on this line was a collapsible space. A
    // space that follows one is removed (CSS Text 3 §4.1.1), across element
    // boundaries too: `<b>a </b> <i>b</i>` has one space between its words,
    // not three. Each text node collapses its own runs, so the line is the
    // first place two nodes' spaces meet.
    bool after_space = false;

    for (size_t i = 0; i < m_runs.size(); ++i) {
        const auto& run = m_runs[i];
        // A run inside a `white-space: nowrap` inline has no wrap opportunity
        // before it, so the line overflows rather than breaking — which is what
        // `nowrap` asks for and the reason a page uses it.
        //
        // A collapsible space never wraps either: the opportunity is AFTER it,
        // and a space that does not fit hangs at the end of its line (CSS Text
        // 3 §4.1.3). Wrapping before it carried it to the next line, and every
        // line whose last word ended within a space's width of the edge then
        // started with a space -- novinky.cz's " na kritiku", " 19:59"
        // (T-TEXT-WRAP-LEADING-SPACE-1).
        if (!run.no_break_before && !run.collapsible_space && should_wrap(max_width, cursor, width_kept_together(i))) {
            if (has_line) {
                remove_trailing_collapsible_spaces(current_line);
                finalize_line(current_line);
                lines.push_back(std::move(current_line));
                current_line = InlineLine{};
                advance_line(cursor);
                has_line = false;
                line_has_content = false;
                after_space = false;
            }
        }

        if (!has_line) {
            current_line = InlineLine{};
            line_ascent = 0.0f;
            line_descent = 0.0f;
            line_top = cursor.y;
            has_line = true;
        }
        current_line.fragments.push_back(build_fragment(i, cursor, run));

        if (run.static_position) {
            continue;
        }
        // A collapsible space at the start of a line is removed (CSS Text 3
        // §4.1.3): it keeps its fragment, so its owner still has a position on
        // this line, but takes no room: no width, and no height either. A
        // line holding nothing but removed spaces is CSS 2.1 §9.4.2's line box
        // with "no text, no preserved white space" and is zero high, which
        // matters now that the space between two EMPTY inlines
        // (`<a id=x></a> <a id=y></a>`) makes a box: it must not open a line.
        const bool removed_space = run.collapsible_space && (!line_has_content || after_space);
        after_space = run.collapsible_space;
        if (removed_space) {
            current_line.fragments.back().rect.width = 0.0f;
            continue;
        }
        line_has_content = true;

        float run_ascent = resolve_run_ascent(run);
        float run_descent = run.height - run_ascent;
        if (run_descent < 0.0f) {
            run_descent = 0.0f;
        }
        line_ascent = std::max(line_ascent, run_ascent);
        line_descent = std::max(line_descent, run_descent);
        cursor.line_height = std::max(cursor.line_height, line_ascent + line_descent);
        cursor.x += run.width;
    }

    if (has_line || !m_runs.empty()) {
        finalize_line(current_line);
        lines.push_back(std::move(current_line));
    }

    return lines;
}

}  // namespace Hummingbird::Layout
