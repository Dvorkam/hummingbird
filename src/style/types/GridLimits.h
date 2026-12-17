#pragma once

namespace Hummingbird::Css {

// The most tracks one grid axis may have once every `repeat()` is expanded.
//
// Shared by the two places that expand one: the parser (a fixed
// `repeat(N, ...)`, and how many tracks an `auto-fill` / `auto-fit` group may
// carry) and grid layout (how many times that group is repeated). Counted in
// TRACKS on both sides. The limit used to be 1000 REPETITIONS on each, so a
// group of a thousand tracks repeated a thousand times was a million columns,
// and one layout of them took minutes (T-LAYOUT-GRID-AUTO-FIT-FREEZE-1).
//
// A value over the limit is invalid and its declaration is dropped. Browsers
// allow more; this can rise once layout is known to be linear in the count.
inline constexpr int kMaxGridTracks = 1000;

}  // namespace Hummingbird::Css
