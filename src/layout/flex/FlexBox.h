#pragma once

#include <memory>

#include "layout/block/BlockBox.h"

namespace Hummingbird::Layout {

// Flex container (display: flex). MVP scope: single-line row/column layout with
// justify-content, align-items, and flex grow/shrink/basis resolution.
// flex-wrap and baseline alignment are parsed but not laid out yet.
class FlexBox : public BlockBox {
public:
    static std::unique_ptr<FlexBox> create(const DOM::Node* dom_node) {
        return std::unique_ptr<FlexBox>(new FlexBox(dom_node));
    }

    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;
    bool places_children_by_own_height() const override;

protected:
    // Reachable by InlineFlexBox, which is this box on a line.
    explicit FlexBox(const DOM::Node* dom_node) : BlockBox(dom_node) {}
};

// `display: inline-flex` — the same flex formatting context INSIDE, an atomic
// inline OUTSIDE. That split is the whole of it: `FlexBox::layout_impl` lays out
// the items, `AtomicInlineBox` puts the result on the parent's line.
//
// Not implementing this was not a near miss, it was the opposite axis. An
// unknown display value left the element at its tag default, so `<div
// style="display:inline-flex">` became BLOCK — and since CSS 2.1 §9.2.1.1 a
// block inside an inline splits the line around it, so every inline-flex badge
// broke the sentence containing it. On seznam.cz that was one per news headline
// (T-CSS-INLINE-FLEX-1).
class InlineFlexBox : public AtomicInlineBox<FlexBox> {
public:
    static std::unique_ptr<InlineFlexBox> create(const DOM::Node* dom_node) {
        return std::unique_ptr<InlineFlexBox>(new InlineFlexBox(dom_node));
    }

    // Flex layout inside, then the shrink-to-fit and height resolution every
    // atomic inline needs. Without the second half the box fills whatever it was
    // given — and what an atomic inline is given is the 100000px probe, so it
    // took a whole line to itself.
    void layout_impl(IGraphicsContext& context, const LayoutInput& input) override;

private:
    explicit InlineFlexBox(const DOM::Node* dom_node) : AtomicInlineBox<FlexBox>(dom_node) {}
};

}  // namespace Hummingbird::Layout
