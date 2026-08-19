#pragma once

#include <gtest/gtest.h>

#include "layout/debug/LayoutInvariants.h"

// The gtest face of `Layout::Invariants`. The checks themselves live in `src/`
// because the ENGINE runs them too, on real pages, behind
// HB_DEBUG_LAYOUT_INVARIANTS — a net that only covers fixtures we authored
// cannot catch the page we have not seen, and every defect this milestone found
// came from a page nobody had written down.
//
// This header is only the assertion wrapper, so the two consumers cannot drift.
//
//   EXPECT_LAYOUT_INVARIANTS(*root, viewport);
//
// That one line is the point: every existing layout fixture can opt in, and
// then every fixture is a balloon detector.
namespace Hummingbird::Test {

using Layout::Invariants::check_layout_invariants;
using Layout::Invariants::describe;
using Layout::Invariants::InvariantOptions;
using Layout::Invariants::InvariantViolation;

inline ::testing::AssertionResult layout_invariants_hold(const Layout::RenderObject& root, const Layout::Rect& viewport,
                                                         const InvariantOptions& options = {}) {
    auto violations = check_layout_invariants(root, viewport, options);
    if (violations.empty()) {
        return ::testing::AssertionSuccess();
    }
    return ::testing::AssertionFailure() << describe(violations);
}

}  // namespace Hummingbird::Test

#define EXPECT_LAYOUT_INVARIANTS(root, viewport) \
    EXPECT_TRUE(::Hummingbird::Test::layout_invariants_hold((root), (viewport)))
#define ASSERT_LAYOUT_INVARIANTS(root, viewport) \
    ASSERT_TRUE(::Hummingbird::Test::layout_invariants_hold((root), (viewport)))
