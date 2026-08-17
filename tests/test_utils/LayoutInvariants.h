#pragma once

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "layout/RenderObject.h"
#include "layout/geometry/Geometry.h"

// Tree-wide layout invariants.
//
// Every layout defect found between 2026-08-13 and 2026-08-17 was found by a
// person browsing, and every one of them was reproducible in under forty lines
// once the shape was known. The suite could not have caught them, because a
// test asserts a NUMBER and these bugs do not have one: a `<td>` at 22129px, a
// `<li>` at 99969px and a `<div>` at y = -11994 are wrong for the same reason,
// and that reason is a property, not a value.
//
// So this checks properties. A property holds for boxes nobody wrote a test
// for, which is the entire point — it catches the bug you did not predict.
//
//   auto violations = Hummingbird::Test::check_layout_invariants(*root, viewport);
//   EXPECT_TRUE(violations.empty()) << Hummingbird::Test::describe(violations);
//
// or, in one line:
//
//   EXPECT_LAYOUT_INVARIANTS(*root, viewport);
//
// The one-line form is what makes this worth having: every existing layout
// fixture can opt in, and then every fixture is a balloon detector.
namespace Hummingbird::Test {

struct InvariantViolation {
    std::string invariant;  // which rule broke
    std::string box;        // <tag class='...'> — enough to find it
    std::string detail;     // the numbers, so the failure names the bug
};

struct InvariantOptions {
    // A box may sit slightly above the document origin: `margin-top: -1px` to
    // collapse a border against the box above is a real technique, and content
    // one pixel off the top is not what anyone means by a layout bug.
    //
    // Page-scale negative offsets are a different thing entirely — that content
    // is unreachable, because scrollable overflow does not extend upward. The
    // tolerance is therefore a viewport height: below it, plausible authoring;
    // above it, definitionally invisible content.
    //
    // Stated rather than hidden, because it IS a threshold and this codebase has
    // been bitten by magnitudes standing in for semantics. The honest reading is
    // "a negative offset larger than the screen is never a technique".
    bool check_above_document_origin = true;

    // A box wider than the whole document, without an explicit width to justify
    // it, is the balloon signature: every one of the width-family defects
    // produced exactly this. An explicit `width` legitimately overflows
    // (CSS 2.1 §10.3.3), so it is exempt — that is the rule the engine now
    // follows, and an invariant that contradicts it would be the wrong net.
    bool check_wider_than_document = true;

    // NOT here: "no cell narrower than its own min-content", the third
    // invariant story 10.11.3 named. `RenderTableCell::measure_min_intrinsic_width`
    // re-lays the cell out at a probe to answer, so asking it would MUTATE the
    // tree these checks are inspecting — every geometry assertion after it would
    // be reading a layout the check itself produced.
    //
    // Left out deliberately rather than worked around: it needs its own
    // explicitly-ordered pass over a tree nobody is going to look at again, which
    // is a different tool from a passive assertion you can drop into any fixture.
    // Filed as T-TEST-MIN-CONTENT-INVARIANT-1.
};

std::vector<InvariantViolation> check_layout_invariants(const Layout::RenderObject& root, const Layout::Rect& viewport,
                                                        const InvariantOptions& options = {});

std::string describe(const std::vector<InvariantViolation>& violations);

::testing::AssertionResult layout_invariants_hold(const Layout::RenderObject& root, const Layout::Rect& viewport,
                                                  const InvariantOptions& options = {});

}  // namespace Hummingbird::Test

#define EXPECT_LAYOUT_INVARIANTS(root, viewport) \
    EXPECT_TRUE(::Hummingbird::Test::layout_invariants_hold((root), (viewport)))
#define ASSERT_LAYOUT_INVARIANTS(root, viewport) \
    ASSERT_TRUE(::Hummingbird::Test::layout_invariants_hold((root), (viewport)))
