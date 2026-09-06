#pragma once

#include "layout/geometry/Geometry.h"

namespace Hummingbird::Layout {

// Why a box is being laid out, which is not the same question as how much space
// it has (T-LAYOUT-INTRINSIC-SIZE-CONSTRAINT-1).
//
// The engine used to simulate unbounded space by laying children out at a
// sentinel width of 100000px and then DETECTING that probe downstream by
// threshold — `available_width >= 20000` meant "auto", `percent_basis >= 20000`
// meant "indefinite". That threshold was a proxy for a signal the layout API did
// not carry, and it leaked: an inline-block with `width: 100%` measured under
// the probe resolved to a box literally 100000px wide on novinky.cz, because the
// code asked whether the STYLE had a width when the question was whether the
// width had RESOLVED to a definite value.
//
// Carrying the mode explicitly makes that question askable. A percentage against
// an intrinsic pass is indefinite by definition, so measurement code never has to
// infer anything from a suspiciously large number.
enum class SizeConstraint {
    // A real containing block. Percentages resolve against it.
    Definite,
    // Measuring the smallest / largest width the content can take. Percentages
    // and `auto` are indefinite: there is no containing block to resolve
    // against, only a question being asked about the content itself.
    MinContent,
    MaxContent,
};

// True while measuring rather than laying out for real. The distinction that
// matters to almost every caller is Definite vs not, so it gets a name.
constexpr bool is_intrinsic_measurement(SizeConstraint constraint) {
    return constraint != SizeConstraint::Definite;
}

// Everything a box needs to know about the space it is being laid out into.
//
// This exists because of a measured problem, not a hypothetical one: story
// 10.4.1 added ONE piece of context (the constraint above) and the commit
// touched 30 files, 20 of which changed by four lines or fewer — override
// signatures re-typed, carrying no logic. `layout` is a 15-way virtual, so
// anything passed positionally is paid for fifteen times.
//
// M10 alone still has to thread three more: the viewport (a fixed element's
// containing block is the viewport, story 10.1.1), the static position of an
// absolutely-positioned box (10.1.2), and a definite block size for percentage
// heights (10.4.2 — which would otherwise encode "indefinite" as 0.0f, the very
// sentinel idiom 10.4.1 existed to delete). Each of those is now one field here
// plus the sites that read it.
//
// The converting constructor is IMPLICIT on purpose. Roughly 195 call sites pass
// a bare Rect and mean "lay this out for real"; they should keep compiling and
// keep reading naturally.
struct LayoutInput {
    Rect bounds;
    SizeConstraint constraint = SizeConstraint::Definite;
    // What a PERCENTAGE resolves against: the containing block's content width.
    //
    // Not the same number as `bounds.width`, which already has this box's own
    // margins taken out of it -- a percentage is a fraction of the containing
    // block, not of what is left for this box inside it. It defaults to
    // `bounds.width` because for the overwhelming majority of boxes (no
    // horizontal margins) the two ARE the same, and a caller that knows better
    // says so; `layout_block_child` is the one that does.
    float percent_basis = 0.0f;

    LayoutInput(const Rect& rect)  // NOLINT(google-explicit-constructor)
        : bounds(rect), percent_basis(rect.width) {}
    LayoutInput(const Rect& rect, SizeConstraint size_constraint)
        : bounds(rect), constraint(size_constraint), percent_basis(rect.width) {}
    LayoutInput(const Rect& rect, SizeConstraint size_constraint, float basis)
        : bounds(rect), constraint(size_constraint), percent_basis(basis) {}
};

}  // namespace Hummingbird::Layout
