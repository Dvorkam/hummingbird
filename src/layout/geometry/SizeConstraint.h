#pragma once

#include <optional>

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
// M10 threaded three more through it exactly as predicted: the viewport (a fixed
// element's containing block is the viewport, story 10.1.1), the static position
// of an absolutely-positioned box (10.1.2), and a definite block size for
// percentage heights (10.4.2 — which would otherwise have encoded "indefinite"
// as 0.0f, the very sentinel idiom 10.4.1 existed to delete). Each was one field
// here plus the sites that read it.
//
// The converting constructor is IMPLICIT on purpose. Some 170 test call sites
// pass a bare Rect and mean "lay this out for real"; they should keep compiling
// and keep reading naturally. A bare Rect states NO percentage basis, so a
// percentage width on the box handed it is indefinite (auto) -- the engine's
// own producers all state one; audited for T-LAYOUT-PERCENT-WIDTH-BASIS-1,
// where the only bare-Rect producer left in `src/` was the list marker.
struct LayoutInput {
    Rect bounds;
    SizeConstraint constraint = SizeConstraint::Definite;
    // What a PERCENTAGE resolves against: the containing block's content width,
    // which the CALLER has to state because only it knows. Width, min-width,
    // max-width, and padding and margins on every side all resolve against it.
    //
    // It is emphatically NOT `bounds.width`. That is the space left for this
    // box, and every interesting caller has already taken something out of it:
    // a float's own margins, a flex item's flexed main size, a grid item's cell
    // less its margins, an atomic inline's shrink-to-fit result. Defaulting to
    // it looked harmless and silently resolved a 50% padding on a float in a
    // 400px block to 180px instead of 200 -- a wrong answer that reads as a
    // plausible one, which is the worst kind. Width resolved against it for
    // longer, and that was worse: a flex item laid out at its flexed size
    // resolved its own `width: 50%` AGAIN against that size, so its content was
    // laid out at a quarter of the row (T-LAYOUT-PERCENT-WIDTH-BASIS-1).
    //
    // Absent means INDEFINITE, the same convention as `percent_height_basis`:
    // there is no containing block to be a percentage of, so a percentage
    // width, min-width or max-width does not apply (the box is `auto`), and a
    // percentage padding or margin contributes nothing. That is the right
    // answer for a definite pass that runs inside a measurement -- an atomic
    // inline tidied up at its measured width -- and it is also what a caller
    // that forgot to state a basis gets, which is why it is not a number: a
    // zero here once made every percentage width the caller forgot about
    // collapse to nothing, and a `bounds.width` default resolved it against
    // the wrong box.
    std::optional<float> percent_basis;
    // What a percentage HEIGHT resolves against: the containing block's content
    // height, when there is one. Absent means INDEFINITE, and a percentage of an
    // indefinite height does not resolve at all -- it falls back to `auto`
    // (CSS 2.1 10.5), which is the content height.
    //
    // Optional rather than a float, and emphatically not `bounds.height`. Every
    // consumer of a containing-block height used to read `bounds.height` and
    // treat `<= 0` as "indefinite", which is the sentinel idiom that
    // `SizeConstraint` was introduced to delete from the width axis -- and it is
    // wrong in the same way, because a container that really is 0px tall is
    // definite and a percentage of it is 0, not "as tall as the content". The
    // distinction is unaskable with a float and free with an optional.
    //
    // The DEFINITENESS is a property of the chain, not of one box: a percentage
    // height is definite only when what IT resolved against was, which is why
    // this is threaded down the recursion rather than recomputed per box. Same
    // rule `PositioningUtils::height_is_definite` applies to percentage offsets.
    std::optional<float> percent_height_basis;
    // A BORDER-BOX height the caller has already decided for this box, because
    // the caller — not the box — is what determines it: a table cell stretched
    // to its row, an out-of-flow box stretched between opposing insets. Absent
    // means "size yourself", which is the normal case.
    //
    // It exists because the width axis already had this channel and the height
    // axis did not. A block fills the width it is handed, so "lay this out again
    // at the size I decided" is spelled `bounds.width`; a block's height comes
    // from its CONTENT, so there was no way to say it, and both sites said it by
    // overwriting the rect afterwards instead — which resizes the box and leaves
    // everything inside laid out for the old size. That is the same defect as
    // T-POSITION-STRETCH-RELAYOUT-1 and T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1,
    // and it stayed invisible only because nothing downstream READ a height
    // until percentage heights started resolving (story 10.4.2).
    //
    // An imposed height is definite by construction, so it is also what this
    // box offers its own children as a containing block.
    std::optional<float> imposed_height;
    // A BORDER-BOX width the caller has already decided for this box: a flex
    // item's flexed main size. The box lays itself out at exactly this width and
    // does not resolve its own `width`, `min-width` or `max-width` -- the flex
    // algorithm already did, against the right basis, and clamped the result.
    //
    // `bounds.width` cannot say this. A block FILLS the width it is handed only
    // while its own `width` is auto; with `width: 300px; flex-grow: 1` it laid
    // itself out at 300 inside a 1000px item and `force_rect_main` then
    // stretched the rect around content wrapped for the narrower box, and a
    // `width: 50%` item resolved its percentage a second time against its own
    // flexed size. Same shape as `imposed_height`, on the other axis.
    std::optional<float> imposed_width;

    LayoutInput(const Rect& rect) : bounds(rect) {}  // NOLINT(google-explicit-constructor)
    LayoutInput(const Rect& rect, SizeConstraint size_constraint) : bounds(rect), constraint(size_constraint) {}
    LayoutInput(const Rect& rect, SizeConstraint size_constraint, std::optional<float> basis)
        : bounds(rect), constraint(size_constraint), percent_basis(basis) {}
    LayoutInput(const Rect& rect, SizeConstraint size_constraint, std::optional<float> basis,
                std::optional<float> height_basis)
        : bounds(rect), constraint(size_constraint), percent_basis(basis), percent_height_basis(height_basis) {}
};

}  // namespace Hummingbird::Layout
