#pragma once

#include <string>
#include <string_view>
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
// Two consumers: the test suite (via EXPECT_LAYOUT_INVARIANTS in
// tests/test_utils/LayoutInvariants.h) and the engine itself, which runs the
// same checks after every layout when HB_DEBUG_LAYOUT_INVARIANTS is set. The
// second is why this lives in src/ rather than in tests/: a net that only
// covers fixtures we authored cannot catch the page we have not seen.
namespace Hummingbird::Layout::Invariants {

struct InvariantViolation {
    std::string invariant;  // which rule broke
    std::string box;        // <tag class='...'> — enough to find it
    std::string detail;     // the numbers, so the failure names the bug
    // The box itself, for a consumer that has to go back to the tree.
    //
    // The description is for a READER and is not an identity: a page's cards
    // are built from one template, so `<div> class='ds-card__title'
    // position=static` names dozens of boxes. The capture used to re-find its
    // target by comparing that string and would stop at the first twin, dumping
    // a correctly-sized box and permanently spending its one shot
    // (T-LAYOUT-FLEX-COLUMN-SKIP-BALLOON-1 review). Valid only for the tree the
    // check ran over, which is the only place anything uses it.
    const RenderObject* node = nullptr;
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
    // The horizontal twin. Added after a user reported a page "exploding
    // leftward" that the checker was silent about, because every check it had
    // looked only at y.
    bool check_left_of_document_origin = true;

    bool check_wider_than_document = true;

    // A replaced element that was GIVEN an image and laid out to no area at
    // all. The first three checks all catch ballooning, because the three
    // defects that motivated them were balloons — and that left the opposite
    // failure completely unwatched.
    //
    // It did not stay hypothetical. Threading a containing block into the
    // inline measure path, a width that can be zero was passed as a percentage
    // basis, so `max-width: 100%` in a collapsed container clamped every image
    // to nothing. The engine's own telemetry said the page was healthy:
    // `discovered image sources: 231`, `decoded_images=104`. Every image line
    // it prints reports on FETCHING and DECODING, which are the two stages that
    // were never broken.
    //
    // The conjunction is what makes this a signal rather than noise. An image
    // that failed to load is already reported by the resource layer; an image
    // with no rect is normally an image with no pixels. A DECODED bitmap in a
    // ZERO box is neither, and has no innocent explanation.
    bool check_zero_area_replaced = true;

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

std::vector<InvariantViolation> check_layout_invariants(const RenderObject& root, const Rect& viewport,
                                                        const InvariantOptions& options = {});

std::string describe(const std::vector<InvariantViolation>& violations);

// Which violation a capture should spend its single shot on: the first whose
// invariant name contains `filter`, or simply the first when `filter` is empty.
// Null when nothing matches — this layout holds none of the kind being hunted,
// and the shot is saved for one that does.
//
// A free function rather than a detail of the capture because the capture reads
// its filter from the environment at static-init, which no test can vary. The
// selection is the part that was WRONG (a seznam.cz capture aimed at a 24982px
// tag spent itself on an unrelated zero-area `<svg>` reported four boxes
// earlier), so the selection is the part that has to be pinned.
const InvariantViolation* select_violation_to_capture(const std::vector<InvariantViolation>& violations,
                                                      std::string_view filter);

// Runs the checks and logs any violation, gated on HB_DEBUG_LAYOUT_INVARIANTS.
// Cheap when off (one env read, cached) and O(N) when on.
//
// This is the half that matters for real pages: the fixtures in the suite only
// cover markup someone thought to write down, and every defect this milestone
// found came from a page nobody had. With the flag set, a browsing session
// reports its own balloons instead of waiting for someone to click one.
void log_violations_if_enabled(const RenderObject& root, const Rect& viewport);

}  // namespace Hummingbird::Layout::Invariants
