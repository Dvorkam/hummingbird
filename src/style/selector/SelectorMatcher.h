#pragma once

#include "style/compute/Stylesheet.h"

namespace Hummingbird {
namespace Css {
struct Selector;
}  // namespace Css
}  // namespace Hummingbird

namespace Hummingbird::DOM {
class Node;
}

namespace Hummingbird::Css {

// Whether `node` is the element `selector` selects. A selector ending in a
// pseudo-element selects no element at all, so this is false for one: that is
// what `querySelector("p::before")` must answer.
bool matches_selector(const DOM::Node* node, const Selector& selector);

// Whether `node` is the ORIGINATING element of `selector`: its compound
// selectors match, whatever pseudo-element it ends in. For the cascade of
// `::before` / `::after` styles only.
bool matches_originating_element(const DOM::Node* node, const Selector& selector);

}  // namespace Hummingbird::Css
