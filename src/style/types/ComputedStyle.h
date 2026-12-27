#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/GraphicsTypes.h"
#include "style/types/CustomProperties.h"

namespace Hummingbird::Core::Utils {
class CompatibilityWarnings;
}

namespace Hummingbird::Css {

struct EdgeSizes {
    float top = 0;
    float right = 0;
    float bottom = 0;
    float left = 0;
};

// Per-side border colors. `border`/`border-color` set all four; the
// `border-<side>-color` longhands set one. Painting uses `top` as the
// representative color for uniform (rounded) borders and each side
// individually for the square multi-edge path.
struct EdgeColors {
    Color top{0, 0, 0, 255};
    Color right{0, 0, 0, 255};
    Color bottom{0, 0, 0, 255};
    Color left{0, 0, 0, 255};
};

// One corner's radius, either an absolute px value or a percentage of the
// box's reference length (resolved at paint time — percentages need the box).
struct CornerRadius {
    float value = 0.0f;
    bool percent = false;
    float resolve(float reference) const { return percent ? value * 0.01f * reference : value; }
};

struct CornerRadii {
    CornerRadius top_left;
    CornerRadius top_right;
    CornerRadius bottom_right;
    CornerRadius bottom_left;

    void set_all(CornerRadius corner) { top_left = top_right = bottom_right = bottom_left = corner; }
    bool any() const {
        return top_left.value > 0.0f || top_right.value > 0.0f || bottom_right.value > 0.0f || bottom_left.value > 0.0f;
    }
    bool uniform() const {
        auto same = [](const CornerRadius& a, const CornerRadius& b) {
            return a.value == b.value && a.percent == b.percent;
        };
        return same(top_left, top_right) && same(top_left, bottom_right) && same(top_left, bottom_left);
    }
};

struct ComputedStyle {
    // Non-owning observer of the current document's compatibility diagnostics.
    // DocumentModel owns it and outlives every DOM/layout style that points here.
    Core::Utils::CompatibilityWarnings* compatibility_warnings = nullptr;

    // A computed length that may carry both an absolute part (px, with em already
    // resolved at apply time) and a percentage part, so `calc(100% - 20px)` is one
    // value. Plain lengths use only `px`; plain percentages only `percent`. The
    // percentage resolves against a reference length supplied at layout time.
    struct LengthValue {
        float px = 0.0f;
        float percent = 0.0f;
        bool has_percent = false;

        static LengthValue from_px(float value) { return {value, 0.0f, false}; }
        static LengthValue from_percent(float value) { return {0.0f, value, true}; }

        float resolve(float reference) const { return px + (has_percent ? percent * 0.01f * reference : 0.0f); }
    };

    // The table family (`Table` .. `TableCaption`, CSS 2.1 §17.2) is parsed into
    // values of its own and never folded into `Block` here. Which BOX each one
    // gets is layout's decision, made in one place (T-CSS-DISPLAY-TABLE-VALUE-1);
    // until real table layout serves them (T-LAYOUT-DISPLAY-TABLE-FAMILY-1), the
    // HTML table tags still get their table boxes from the TAG and still compute
    // `Block` from the UA defaults, so nothing that switches on this enum may
    // treat a table value as "unknown, therefore block" by accident: name it.
    enum class Display {
        Block,
        Inline,
        InlineBlock,
        ListItem,
        Flex,
        InlineFlex,
        Grid,
        Table,
        InlineTable,
        TableRowGroup,
        TableHeaderGroup,
        TableFooterGroup,
        TableRow,
        TableCell,
        TableColumnGroup,
        TableColumn,
        TableCaption,
        None
    };
    Display display = Display::Block;
    // `display` as the cascade produced it, before blockification (CSS 2.1
    // §9.7: floats and absolutely positioned boxes; CSS Display §2.7: flex
    // items) rewrote it. `display` is the value every box decision reads; this
    // one answers exactly one question, where an out-of-flow box's STATIC
    // position is. CSS 2.1 §10.3.7 puts it where the box would have been with
    // `position: static`, and a box that is not absolutely positioned is not
    // blockified, so an absolute `display: inline` span keeps its place inside
    // the line it interrupts rather than dropping to the start of the next one.
    // Set only when blockification changed `display`; ask
    // `static_position_display()` rather than reading it, so a style built by
    // hand (tests, anonymous boxes) answers with its own `display`.
    std::optional<Display> blockified_from;
    Display static_position_display() const { return blockified_from.value_or(display); }
    // The inline-level displays (outer display type `inline`), in one place.
    // `inline-grid` belongs here the day it exists.
    //
    // This predicate decides box behaviour (`RenderObject::is_inline_level`:
    // line splitting, paint order, an out-of-flow box's static position), so a
    // value joins it only together with an inline-level box for it.
    // `InlineTable` joined with its atomic inline box (T-CSS-DISPLAY-TABLE-
    // VALUE-1, layout half). An HTML `<table>` still builds a block-level
    // `RenderTable` from its TAG whatever it computes, so that box answers
    // `is_inline_level` for itself rather than asking this.
    static bool is_inline_level(Display value) {
        return value == Display::Inline || value == Display::InlineBlock || value == Display::InlineFlex ||
               value == Display::InlineTable;
    }
    enum class FlexDirection { Row, RowReverse, Column, ColumnReverse };
    FlexDirection flex_direction = FlexDirection::Row;
    enum class FlexWrap { NoWrap, Wrap, WrapReverse };
    FlexWrap flex_wrap = FlexWrap::NoWrap;
    enum class JustifyContent { FlexStart, FlexEnd, Center, SpaceBetween, SpaceAround, SpaceEvenly };
    JustifyContent justify_content = JustifyContent::FlexStart;
    enum class AlignItems { Stretch, FlexStart, FlexEnd, Center, Baseline };
    AlignItems align_items = AlignItems::Stretch;
    float flex_grow = 0.0f;
    float flex_shrink = 1.0f;
    std::optional<LengthValue> flex_basis;
    int order = 0;

    // --- CSS Grid (display: grid). Fixed/fr/%/auto tracks, gaps, row-major
    // auto-placement, and line/span item placement (T-LAYOUT-GRID-1). ---
    struct GridTrack {
        enum class Kind { Fixed, Fr, Percent, Auto };
        Kind kind = Kind::Auto;
        float value = 0.0f;  // px (Fixed), fraction (Fr), percent (Percent); ignored for Auto

        static GridTrack fixed(float px) { return {Kind::Fixed, px}; }
        static GridTrack fr(float f) { return {Kind::Fr, f}; }
        static GridTrack percent(float p) { return {Kind::Percent, p}; }
        static GridTrack automatic() { return {Kind::Auto, 0.0f}; }
    };
    // Item placement on one axis. `line == 0` means auto-place; `line >= 1` is a
    // 1-based explicit grid line; `span` is the track count (>= 1).
    struct GridPlacement {
        int line = 0;
        int span = 1;
    };

    // `repeat(auto-fill | auto-fit, <tracks>)` in a track list: a group of
    // tracks repeated as many times as fit the container, which only layout
    // can count. Style keeps the group apart from the explicit tracks and
    // layout expands it (T-CSS-GRID-REPEAT-AUTO-FILL-1).
    //
    // With `mode != None`, the axis's full track list is
    //   template[0 .. insert_at)  +  N x tracks  +  template[insert_at ..)
    // where `template` is `grid_template_columns` / `grid_template_rows`, which
    // hold the explicit tracks only. N is the largest count for which the
    // tracks and their gaps fit the container's content box, and at least 1;
    // 1 when that size is not definite (CSS Grid 1 §7.2.3.2). `auto-fit` is
    // counted the same way and then collapses the repetitions that hold no
    // item.
    //
    // `count_sizes[i]` is the size `tracks[i]` is COUNTED with, always Fixed or
    // Percent. It differs from the track where the track is a range:
    // `repeat(auto-fill, minmax(200px, 1fr))` is counted in 200px steps and
    // each repetition is then sized as 1fr.
    struct GridAutoRepeat {
        enum class Mode { None, AutoFill, AutoFit };
        Mode mode = Mode::None;
        std::vector<GridTrack> tracks;
        std::vector<GridTrack> count_sizes;  // parallel to `tracks`
        std::size_t insert_at = 0;
    };

    std::vector<GridTrack> grid_template_columns;
    std::vector<GridTrack> grid_template_rows;
    GridAutoRepeat grid_auto_repeat_columns;
    GridAutoRepeat grid_auto_repeat_rows;
    GridTrack grid_auto_rows{GridTrack::Kind::Auto, 0.0f};  // implicit-row sizing
    float row_gap = 0.0f;
    float column_gap = 0.0f;
    GridPlacement grid_column;
    GridPlacement grid_row;
    enum class Float { None, Left, Right };
    Float float_type = Float::None;
    enum class Clear { None, Left, Right, Both };
    Clear clear = Clear::None;
    // `Fixed` and `Sticky` both break the ordinary two-way split: fixed is out
    // of flow like absolute but positions against the viewport, sticky stays in
    // flow like relative but its offset depends on how far its scroll container
    // has scrolled. Ask `Positioning::is_out_of_flow` rather than testing for
    // `Absolute`, or a fixed box quietly goes on taking up space.
    enum class Position { Static, Relative, Absolute, Fixed, Sticky };
    Position position = Position::Static;
    // Inherited. `hidden`/`collapse` keep layout space but suppress paint and
    // hit-testing; a descendant may reveal itself again with `visibility:visible`.
    enum class Visibility { Visible, Hidden, Collapse };
    Visibility visibility = Visibility::Visible;
    // Inherited. `none` makes the box transparent to hit-testing (pointer events
    // fall through to what is behind it); a descendant may opt back in with `auto`.
    enum class PointerEvents { Auto, None };
    PointerEvents pointer_events = PointerEvents::Auto;
    enum class TextAlign { Left, Center, Right };
    enum class Cursor { Auto, Default, Pointer, Text };
    enum class VerticalAlign { Baseline, Top, Middle, Bottom };
    enum class Overflow { Visible, Hidden, Scroll, Auto };
    Overflow overflow_x = Overflow::Visible;
    Overflow overflow_y = Overflow::Visible;
    // How a replaced element's content fits its content box when the two differ
    // in size/ratio (story 8.5.2). Default `Fill` = today's stretch behavior.
    enum class ObjectFit { Fill, Contain, Cover, None, ScaleDown };
    ObjectFit object_fit = ObjectFit::Fill;
    Cursor cursor = Cursor::Auto;
    VerticalAlign vertical_align = VerticalAlign::Baseline;
    TextAlign text_align = TextAlign::Left;
    enum class TextTransform { None, Uppercase, Lowercase, Capitalize };
    TextTransform text_transform = TextTransform::None;
    float letter_spacing = 0.0f;
    float text_indent = 0.0f;
    enum class TextOverflow { Clip, Ellipsis };
    TextOverflow text_overflow = TextOverflow::Clip;
    // `overflow-wrap` (and its legacy name `word-wrap`), CSS Text 3 §5.5.
    // BreakWord and Anywhere both let a word that fits no line break at any
    // point. They differ in ONE thing: Anywhere's break opportunities count
    // for the min-content size (the narrowest the box can be is one
    // character), BreakWord's do not (it is the longest word).
    enum class WordWrap { Normal, BreakWord, Anywhere };
    WordWrap word_wrap = WordWrap::Normal;
    // Dashed/Dotted/Double currently PAINT as solid: the renderer has no dash
    // support yet. That is a deliberate approximation in the same class as the
    // font fallback - a visible border of the right width and colour is much
    // closer to right than the nothing these used to draw
    // (T-CSS-BORDER-STYLE-VALUES-1).
    //
    // `Hidden` paints nothing and computes its border-width to ZERO, exactly
    // like `None` (CSS 2.1 border-width) — the width zeroing happens once at
    // the end of the cascade in `StyleEngine::compute_node`. It is nonetheless
    // a DISTINCT value: in table border conflict resolution `hidden` has the
    // HIGHEST priority of all and suppresses every other border at that edge,
    // where `none` is simply the weakest (CSS 2.1 17.6.2.1). This comment
    // asserted the exact opposite until a review caught it.
    enum class BorderStyle { None, Hidden, Solid, Dashed, Dotted, Double, Outset, Inset, Ridge, Groove };

    // `none` and `hidden` are the only two that draw nothing. Asking through
    // this rather than comparing against None keeps the three paint sites
    // (PaintUtils, TableBorderPainter, DocumentInputPainter) from disagreeing
    // the next time a value is added — which is the mistake that produced
    // T-CSS-BORDER-STYLE-VALUES-1 one layer up, in the parser.
    static constexpr bool border_style_paints(BorderStyle style) {
        return style != BorderStyle::None && style != BorderStyle::Hidden;
    }
    // One style per side (T-CSS-BORDER-STYLE-PER-SIDE-1). This was a single
    // field for all four, so the seznam.cz search field's `border-right: none`
    // removed its whole frame. A side whose style does not paint computes its
    // width to zero (`StyleEngine::compute_node`), so a painter that draws
    // each side by its width needs nothing more than `any_paints()`.
    struct BorderStyles {
        BorderStyle top = BorderStyle::None;
        BorderStyle right = BorderStyle::None;
        BorderStyle bottom = BorderStyle::None;
        BorderStyle left = BorderStyle::None;

        void set_all(BorderStyle style) { top = right = bottom = left = style; }
        bool any_paints() const {
            return border_style_paints(top) || border_style_paints(right) || border_style_paints(bottom) ||
                   border_style_paints(left);
        }
        bool any_is(BorderStyle style) const {
            return top == style || right == style || bottom == style || left == style;
        }
    };
    BorderStyles border_style;
    EdgeSizes border_width;
    CornerRadii border_radius;
    Color border_color{0, 0, 0, 255};
    EdgeColors border_edge_color;
    float outline_width = 0.0f;
    float outline_offset = 0.0f;
    Color outline_color{0, 0, 0, 255};
    EdgeSizes margin;
    bool margin_left_auto = false;
    bool margin_right_auto = false;
    bool margin_top_auto = false;
    bool margin_bottom_auto = false;
    // The PERCENTAGE part of each margin side, exactly as `padding_percent`
    // below, and resolved by the same rule: against the containing block's
    // WIDTH on every side. `auto` is a third state and stays in the flags --
    // a percentage is a real value, so it clears the auto beside it.
    EdgeSizes margin_percent;
    bool has_percent_margin = false;
    // The used margin against a containing block `basis` px wide. `auto` is a
    // third state and stays in the flags above -- this answers only "what is
    // the number", which is what an out-of-flow box's offsets need.
    EdgeSizes used_margin(float basis) const {
        EdgeSizes used = margin;
        if (has_percent_margin) {
            used.left += margin_percent.left * 0.01f * basis;
            used.right += margin_percent.right * 0.01f * basis;
            used.top += margin_percent.top * 0.01f * basis;
            used.bottom += margin_percent.bottom * 0.01f * basis;
        }
        return used;
    }
    EdgeSizes padding;
    // The PERCENTAGE part of each padding side, in percent units, kept beside
    // the px part above rather than folded into it. A percentage padding has no
    // number until the containing block does, and it must keep its percentage
    // afterwards so the next layout at another width can resolve it again --
    // folding the used value back into `padding` would be a one-way door.
    //
    // Both parts are live at once because `calc(10px + 5%)` is one value.
    // Resolution is `px + percent% x the containing block's WIDTH`, on the TOP
    // and BOTTOM sides as well as left and right (CSS 2.1 8.4) -- that is the
    // whole mechanism behind the aspect-ratio box, and the part that is easy to
    // implement wrongly.
    EdgeSizes padding_percent;
    bool has_percent_padding = false;
    // The used padding against a containing block `basis` px wide. Lives here,
    // beside the two halves it adds together, because three places need it --
    // a box resolving its own, a replaced element sizing itself, and anything
    // measuring one -- and a rule written three times gets fixed in one.
    EdgeSizes used_padding(float basis) const {
        EdgeSizes used = padding;
        if (has_percent_padding) {
            used.left += padding_percent.left * 0.01f * basis;
            used.right += padding_percent.right * 0.01f * basis;
            used.top += padding_percent.top * 0.01f * basis;
            used.bottom += padding_percent.bottom * 0.01f * basis;
        }
        return used;
    }
    enum class BoxSizing { ContentBox, BorderBox };
    BoxSizing box_sizing = BoxSizing::ContentBox;
    bool transform_has_translate = false;
    float transform_translate_x = 0.0f;
    float transform_translate_y = 0.0f;
    std::optional<LengthValue> width;
    std::optional<LengthValue> height;
    std::optional<LengthValue> min_width;
    std::optional<LengthValue> min_height;
    std::optional<LengthValue> max_width;
    std::optional<LengthValue> max_height;
    std::optional<LengthValue> top;
    std::optional<LengthValue> right;
    std::optional<LengthValue> bottom;
    std::optional<LengthValue> left;
    // Can this box's size change if a definite containing-block HEIGHT arrives
    // that was not there the first time it was laid out?
    //
    // That is the question behind every stretch retry (story 10.4.2). A box is
    // grown to a height its parent decided -- a table row, a grid track, a flex
    // line, a pair of opposing insets -- after its children were laid out, and
    // re-laying the subtree out is only worth its cost if some percentage in it
    // would come out differently.
    //
    // It is deliberately NOT the same question as "does an intrinsic pass need a
    // real WIDTH", which is what percentage padding and margins ask: those
    // resolve against the containing block's width on every side, so a definite
    // height changes nothing about them. Answering both with one flag armed the
    // height retry for every box on a page that merely used percentage padding,
    // and a retry re-lays out a whole subtree.
    //
    // Two of the three kinds here do not look like a size on this box, which is
    // why this list has been under-stated twice:
    //
    //   - a percentage grid ROW track. It is a size, and the only one here that
    //     is not a `LengthValue`. A `grid-template-rows: 25% 75%` grid stretched
    //     to a definite height keeps content-sized rows without it.
    //   - `min-height`/`max-height`, which clamp rather than set.
    //
    // `flex-basis` is the third, and it is NOT here: its axis belongs to the
    // box's PARENT, so it is a height only under a column flex container. That
    // is a question about context rather than about this style, and
    // `RenderObject::subtree_needs_definite_height` asks it where the parent is
    // known -- counting it here instead would arm the retry for every
    // `flex-basis: 50%` item in a row, where the basis resolved against the
    // width and was right the first time.
    //
    // Percentage COLUMN tracks and widths need no gate at all: a width is always
    // definite, so they resolved on the first pass.
    //
    // **If you add a property that resolves against a containing-block height,
    // add it here in the same change** (or, if its axis depends on the parent,
    // beside `flex-basis`). Nothing else will notice; the symptom is a correct
    // fix that silently does not run.
    bool has_percent_size_needing_a_definite_height() const {
        const auto percent = [](const std::optional<LengthValue>& value) { return value && value->has_percent; };
        if (percent(height) || percent(min_height) || percent(max_height)) {
            return true;
        }
        if (grid_auto_rows.kind == GridTrack::Kind::Percent) {
            return true;
        }
        const auto any_percent = [](const std::vector<GridTrack>& tracks) {
            for (const auto& track : tracks) {
                if (track.kind == GridTrack::Kind::Percent) {
                    return true;
                }
            }
            return false;
        };
        return any_percent(grid_template_rows) || any_percent(grid_auto_repeat_rows.tracks) ||
               any_percent(grid_auto_repeat_rows.count_sizes);
    }

    // A percentage padding or margin: resolved against the containing block's
    // WIDTH on every side, and the reason the atomic-inline probe needs a second,
    // definite pass. Nothing to do with heights.
    bool has_percent_size_needing_a_definite_width() const { return has_percent_padding || has_percent_margin; }

    // Does this box lay its children out along the BLOCK axis, so that a
    // percentage `flex-basis` on one of them is a fraction of a height?
    bool is_column_flex_container() const {
        if (display != Display::Flex && display != Display::InlineFlex) {
            return false;
        }
        return flex_direction == FlexDirection::Column || flex_direction == FlexDirection::ColumnReverse;
    }

    bool has_percent_flex_basis() const { return flex_basis && flex_basis->has_percent; }

    std::optional<int> z_index;
    float opacity = 1.0f;
    Color color{0, 0, 0, 255};
    bool underline = false;
    std::optional<float> underline_thickness;
    std::optional<float> underline_offset;
    std::optional<Color> link_color;
    std::optional<Color> vlink_color;
    bool font_monospace = false;
    enum class WhiteSpace { Normal, Preserve, NoWrap };
    WhiteSpace whitespace = WhiteSpace::Normal;
    enum class FontWeight { Normal, Bold };
    enum class FontStyle { Normal, Italic };
    FontWeight weight = FontWeight::Normal;
    FontStyle style = FontStyle::Normal;
    float font_size = 16.0f;   // px
    float line_height = 0.0f;  // px, 0 means use font metrics
    std::string font_face;
    // Resolved @font-face key for the active family (a loadable asset path or a
    // remote font url whose bytes are registered with the font cache). Empty
    // means "no web font matched"; fall back to the built-in family mapping.
    // Derived from font_face after cascade + inheritance, so it is not itself an
    // independently inherited/overridable property.
    std::string font_src;
    std::optional<Color> background;
    std::optional<std::string> background_image;
    struct BoxShadow {
        float offset_x = 0.0f;
        float offset_y = 0.0f;
        float blur = 0.0f;
        Color color{0, 0, 0, 255};
    };
    std::optional<BoxShadow> box_shadow;
    // Inherited. Same value shape as box-shadow (offset + blur + color), no
    // spread/inset. Painted as an offset copy of the glyphs behind the text.
    std::optional<BoxShadow> text_shadow;
    enum class BackgroundRepeat { Repeat, NoRepeat, RepeatX, RepeatY };
    BackgroundRepeat background_repeat = BackgroundRepeat::Repeat;
    struct BackgroundPosition {
        enum class Horizontal { Left, Center, Right };
        enum class Vertical { Top, Center, Bottom };
        Horizontal horizontal = Horizontal::Left;
        Vertical vertical = Vertical::Top;
        std::optional<float> offset_x;
        std::optional<float> offset_y;
        // Percentages position by (box - image) * pct: 0%=start, 50%=center,
        // 100%=end (resolved at paint time). Otherwise the offset is px.
        bool offset_x_is_percent = false;
        bool offset_y_is_percent = false;
    };
    BackgroundPosition background_position;
    struct BackgroundSize {
        enum class Type { Auto, Contain, Cover, Length };
        Type type = Type::Auto;
        std::optional<float> width;   // nullopt => auto (aspect-preserved)
        std::optional<float> height;  // nullopt => auto (aspect-preserved)
        bool width_is_percent = false;
        bool height_is_percent = false;
    };
    BackgroundSize background_size;
    // Legacy `clip: rect(...)`, applies only to absolutely-positioned boxes.
    // Edges are px offsets from the box's top-left; nullopt means `auto` (the
    // box edge). The dominant real-world use is the accessibility "visually
    // hidden" pattern (`clip:rect(0 0 0 0)`), a degenerate rect that hides the
    // element; hides_content() detects it. Non-degenerate rectangular clipping
    // is stored but not yet applied at paint time.
    struct ClipRect {
        std::optional<float> top;
        std::optional<float> right;
        std::optional<float> bottom;
        std::optional<float> left;
        bool hides_content() const {
            const bool empty_x = left && right && *right <= *left;
            const bool empty_y = top && bottom && *bottom <= *top;
            return empty_x || empty_y;
        }
    };
    std::optional<ClipRect> clip;
    enum class ListStyleType { Disc, Decimal, None };
    enum class ListStylePosition { Outside, Inside };
    ListStyleType list_style_type = ListStyleType::Disc;
    ListStylePosition list_style_position = ListStylePosition::Outside;
    CustomProperties custom_properties;

    // --- Generated content (T-CSS-GENERATED-CONTENT-1 geometry slice, ----------
    // --- T-CSS-GENERATED-CONTENT-TEXT-1 string slice) -----------------------
    //
    // `content`, as far as this engine renders it. Not inherited; meaningful on
    // a `::before` / `::after` style only. `String` is one or more strings
    // (`"\00BB"`, `"a" "b"`) with something in them; `content_text` then holds
    // what they spell. `Unsupported` is every value with something to show
    // that is NOT a plain string (`attr()`, a counter, an image, quotes, or a
    // string mixed with one of those): the engine cannot render it, so it must
    // not generate a box that looks handled, and the parser warns naming the
    // value. `normal` and `none` both mean "no box" on these two
    // pseudo-elements. `parse_content_value` (`style/parser/CssValueUtils.h`)
    // is the one place that classifies a value.
    enum class Content { Normal, None, EmptyString, String, Unsupported };
    Content content = Content::Normal;
    // The text of a `String`: UTF-8, CSS escapes decoded (`\00BB` is U+00BB,
    // `\"` a quote, `\A` a newline), adjacent strings concatenated in order.
    // Never empty when `content == String`, always empty otherwise. White space
    // in it is NOT processed: it is text like a DOM text node's, and
    // `white-space` applies to it the same way.
    std::string content_text;

    // THE STYLE -> LAYOUT CONTRACT FOR GENERATED BOXES (Albers -> Euclid).
    //
    // Set on an ELEMENT's computed style, and only there, when its `::before`
    // (`::after`) generates a box. Null means "no box": no rule matched, or
    // `content` computed to `none`, `normal` or something unsupported, or
    // `display` to `none`, or the element generates no box of its own
    // (`display: none`), or it is a void or replaced element (`<img>`,
    // `<input>`, `<br>`, `<select>`, `<textarea>`, `<svg>`, `<video>`, ...),
    // which browsers give no generated content either.
    //
    // A non-null style is final and self-contained:
    //   * inherited properties come from the originating element;
    //   * `display` is already blockified where CSS says so: by float or
    //     absolute/fixed position (CSS 2.1 §9.7), and as a flex item when the
    //     originating element is a flex container, since the pseudo-element is
    //     that element's child;
    //   * `content` is `EmptyString` or `String`, nothing else.
    //
    // `EmptyString`: the box holds NO text and no children. Its size comes
    // from its own width/height/padding/border (`padding-top: 56.25%` aspect
    // boxes, `display: table; clear: both` clearfixes). A string of nothing
    // but collapsible white space in a box that is not `display: inline`, with
    // collapsing `white-space`, is normalised to this, because its line holds
    // nothing once the white space is removed (CSS 2.1 §16.6.1).
    //
    // `String`: the box has exactly ONE child, a text run of `content_text`,
    // styled by `content_text_style` (non-null exactly in this case). That
    // style is what a DOM text node inside the pseudo-element would compute
    // to: the inherited properties of the pseudo-element's style (font,
    // colour, line-height, `white-space`, `text-transform`, letter-spacing...)
    // and none of its box properties, so the padding, border, margin and
    // background stay on the generated box and are not applied a second time
    // to the text.
    //
    // Layout builds the box from `display` like any element's box, as the
    // FIRST (`before_style`) or LAST (`after_style`) child of the originating
    // element's principal box. It has no DOM node of its own. Copies of an
    // element's style made for anonymous boxes must not generate boxes again;
    // only the style the element itself carries does.
    std::shared_ptr<const ComputedStyle> content_text_style;
    std::shared_ptr<const ComputedStyle> before_style;
    std::shared_ptr<const ComputedStyle> after_style;
};

inline ComputedStyle default_computed_style() {
    return ComputedStyle{};
}

}  // namespace Hummingbird::Css
