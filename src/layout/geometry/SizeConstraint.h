#pragma once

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

}  // namespace Hummingbird::Layout
