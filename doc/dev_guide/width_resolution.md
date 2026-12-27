# Width resolution: who resolves what, against which basis

Nine defects in a fortnight were the same defect: **a width declaration resolved
in the wrong place, against the wrong basis, twice, or in the wrong order.** The
first seven cost about an hour each to fix and most of a day each to *find*,
because the symptom is always a wrong number a long way from its cause.

The last two cost minutes, because they were found by reading this document's own
questions rather than by browsing a page. That is what it is for.
It states, for each declaration, **who owns the resolution** and **what it
resolves against**. If you are about to read `style->width` in a new place, the
answer is almost certainly "don't — call the owner".

## The one rule

> A width declaration is resolved **exactly once**, by the layer that owns the
> box's width, against **that box's containing block**.

Everything below is either that rule, or a documented exception to it.

## The shared resolver

`Metrics::compute_box_metrics` (`layout/geometry/metrics/LayoutMetricsUtils.h`)
is the resolver. It takes the whole `LayoutInput` and keeps two numbers apart
that were one for most of the engine's life:

* **`bounds.width`** is the SPACE the box is laid out into — what an `auto`
  width fills. The caller has usually taken something out of it already: the
  box's own margins, a float band, a flex item's flexed size.
* **`percent_basis`** is the CONTAINING BLOCK's content width — what `width`,
  `min-width` and `max-width` percentages (and padding and margin ones) are a
  percentage OF. The caller states it, because only the caller knows it.
  `std::nullopt` means indefinite: the percentage does not apply.

Resolving percentages against the first was `T-LAYOUT-PERCENT-WIDTH-BASIS-1`
(see "The eleventh" below). A caller that has already DECIDED the box's width
— a flex container laying out an item at its flexed main size — says so with
`imposed_width`, and the box then resolves none of its own.

It is the only place that knows the rules every caller needs:

* **`BoxWidthPolicy`** — whether this box resolves its own width at all
  (`Ignore` means someone else owns it; see the table case below).
* **`definite_percent_basis`** — a percentage needs a definite containing
  block, so during an intrinsic pass (or a definite pass whose caller states no
  basis) it does not constrain and the box falls back to `auto`. Story 10.4.1
  established this; skipping it is how a percentage resolves against the
  ~100000px measurement probe. `length_constrains` is the same rule for a
  parent sizing a child against its own content width.
* **The §10.3.3 / §10.4 sequence, in order.** An explicit `width` IS the used
  width — it is not capped by the space available, so a wider child overflows.
  Then `max-width` clamps that, and then `min-width` clamps the result. The
  order is the rule: `min-width` wins a conflict, which is only true if it is
  applied last.

**If you resolve a width without going through it, you are re-implementing both
of those rules, and history says you will get one of them wrong.**

Converting a declared size to a border box is `Metrics::resolve_border_box_width`
/ `_height`, and nothing else should do it by hand: under `border-box` the
content size floors at zero, so the border box is never smaller than padding
plus border. `height: 0; padding-top: 56.25%` under a universal `border-box`
is a 16:9 box, not a zero one (the seznam.cz thumbnail frames, 2026-11-15).

The §10.4 step on its own is `Metrics::clamp_to_min_max_width` (and
`clamp_border_box_width_to_min_max` for a caller holding a border-box width).
`compute_box_metrics` uses it, and so does every place that decides a width
some OTHER way and still owes the box its min/max: a shrink-to-fit result
(`apply_atomic_inline_sizing`), an intrinsic contribution (`intrinsic_width`
and the min-content cache), a grid item's stretch. Each of those once skipped
the clamp — a `min-width: 100px` inline-block reading "hi" was 16px wide, and a
`min-width: 300px` child told its shrink-to-fit parent it needed 16px.

## Who owns which box

| Box | Owner | Basis | Notes |
|---|---|---|---|
| Block, inline-block, float, list item, `<hr>` | `compute_box_metrics` via `BlockBox::layout_impl` (`RenderRule` resolves its own, against the same basis) | `LayoutInput::percent_basis` — the containing block's content width, NOT `bounds.width` | The default path. The caller states the basis: `layout_block_child` and `layout_float_child` pass the content box before margins and float bands come out of it. |
| Table CELL (`td`/`th`) | the **column algorithm**, not the cell | the table's content width | `RenderTableCell` returns `BoxWidthPolicy::Ignore`, so the cell does not resolve its own `width`. The declaration is read once, by `cell_width_percent_hint` / `cell_width_absolute_hint`, as a **column hint**. |
| Table itself | `resolve_table_target_width` | the table's containing block | Reads CSS `width` and the legacy `width=` attribute. A percentage is auto during an intrinsic pass, same rule as `length_constrains`. |
| Out-of-flow (`absolute`/`fixed`) | `PositioningUtils::apply_positioning_recursive` | the containing block's **padding** box (viewport for `fixed`) | Legitimately separate: the basis is not `bounds.width`, and opposing insets can stretch the box. |
| Replaced (`img`, `video`) | `ReplacedElementUtils` | containing block, plus the intrinsic aspect ratio | Legitimately separate: an intrinsic ratio can supply a width from a height. |
| Flex item (main axis) | `FlexBox` basis resolution | the flex container's content width | `flex-basis` wins over `width`. The item is then laid out with `imposed_width` = its flexed main size and resolves none of its own width: handed the flexed size as SPACE instead, a `width: 50%` item resolved its percentage again against it. |
| Grid item | `GridBox` | the track | Only reads `width.has_value()` as a flag; the track sizing decides. |
| Grid CONTAINER counting `repeat(auto-fill \| auto-fit)` | `inline_auto_repeat_space` in `GridBox.cpp` | its own used content width (from `compute_box_metrics`) in a definite pass | Does not resolve a width; asks whether there is one to count against. In an intrinsic pass the content width is a probe, so it reads the grid's own `width`, then `max_width`, then `min_width`, **non-percentage only** (the `length_constrains` rule), converted to a content width by `resolve_border_box_width`. None of them: one repetition (CSS Grid 1 §7.2.3.2). |

## Exceptions, and why each is one

An exception is legitimate when the **basis** differs, not when the arithmetic
is merely inconvenient to share.

* **Out-of-flow** resolves against a containing block that is not its parent's
  content box. Genuinely different question.
* **Replaced elements** can derive a width from a height through the intrinsic
  ratio. Genuinely different question.
* **Table cells** are the interesting one: the declaration is not resolved
  against a containing block *at all*. It is an input to the column algorithm,
  which produces a width the cell then simply accepts. The cell resolving it
  again is not a second opinion, it is a second *resolution* — and for a
  percentage the second one is against the result of the first
  (`T-LAYOUT-TABLE-CELL-DOUBLE-WIDTH-1`).

## Known divergences

Recorded rather than fixed, so the map is honest about the code as it stands.
Two of the divergences this document originally listed were fixed while writing
it — the flex percentage guard and the explicit-width clamp — because both were
found by asking questions the map's own structure poses.

* **`RenderRule` and `RenderSelect` resolve width themselves**, bypassing
  `compute_box_metrics`, though both against `definite_percent_basis` now.
  `RenderSelect` additionally adds insets unconditionally, so it ignores
  `box-sizing: border-box`.
  → `T-FORM-SELECT-SIZING-RULES-1`
* **A percentage inside a shrink-to-fit atomic inline that is not the box's
  own.** `measure_atomic_inline` runs its definite pass, with the containing
  block as `percent_basis`, when the box has a block child, a percentage
  padding or height under it, or a percentage `width`/`min-width`/`max-width`
  of its OWN (`T-LAYOUT-INPUT-PERCENT-SIZE-1`; before that a `width: 100%`
  text input kept its placeholder width). An inline-block holding only an
  inline-level descendant with a percentage width still takes no definite
  pass, so that descendant's percentage stays unresolved. That case is cyclic
  in CSS anyway (the percentage is of a width the content decides).
* *(Fixed 2026-12-11, S084.)* A `max-width` box's max-content contribution
  used to be measured already wrapped: the probe laid it out AT its max-width.
  In a max-content pass `compute_box_metrics` now leaves `max-width` off an
  AUTO width, so the content is measured unwrapped and the readers clamp the
  answer (`intrinsic_width`, `apply_atomic_inline_sizing`); an atomic inline
  whose max-width may bite takes the definite pass in `measure_atomic_inline`,
  and that pass no longer shrinks the box to its wrapped lines.
* *(Fixed 2026-12-12, `T-LAYOUT-COMPRESSIBLE-REPLACED-MIN-CONTENT-1`.)* A
  compressible replaced element contributed its natural width to a
  min-content measurement. An `<img>`/`<svg>` with a percentage
  `width`/`max-width` contributes only its insets (CSS Sizing 3 §5.2.2): a
  300px `max-width: 100%` picture made a float in a 200px block 300 wide
  (milestone/10 before the float fix gave 200; Chrome 200). Answered where the
  picture is sized, `ReplacedSizing::percent_bases`: in a min-content pass its
  percentage resolves against zero, so every reader of that pass (float, table
  cell, a line inside an `<a>`) sees it. A picture asked for its OWN
  min-content (a flex item's automatic minimum) is measured at its natural
  size, `probe_min_content`. The first attempt (S084, withdrawn) moved
  novinky.cz's `flex: 1` cards further from Chrome; the cause was in flex, not
  here: free space was shared from the items' minimums instead of their base
  sizes, so any change to a minimum moved the cards (fixed in the same unit).
  Still open: an inline-block is sized to its max-content width without
  fitting the available width (`T-LAYOUT-INLINE-BLOCK-FIT-AVAILABLE-1`), so a
  picture in an `inline-block` still holds it open; and a percentage `width`
  in a MAX-content pass is still its bare number (`width: 100%` measures
  100px, Chrome measures the natural width).

## Before you add a width read

1. Is the box already covered by the table above? Then call that owner.
2. Does your basis genuinely differ, or is it just `percent_basis` again? Only
   the former earns an exception. And `bounds.width` is never a percentage
   basis: it is the space left, not the containing block.
3. Are you giving an existing width value a **new role** — a new direction, a
   new pass? Then read every producer first; see the rule in `AGENTS.md`. A
   latent error is invisible while a value is consumed one way.
4. Percentages: does your path treat a percentage as `auto` during an intrinsic
   measurement? If not, it will resolve against a ~100000px probe.
5. Zero: is a zero width meaningful in your path, or a sentinel? A wrap width of
   0 means "never wrap" (`T-LAYOUT-WRAP-WIDTH-SENTINEL-1`).
6. Are you **changing a width after laying out the children**? Then you have
   invalidated them, and they need laying out again at the new width. Resolving
   correctly is only half of it — a right answer computed against a basis that
   is later replaced is a stale answer
   (`T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1`).

## The height axis (story 10.4.2)

Everything above is about width, because width is the axis that always has an
answer: the containing block's width is the space a box is laid out into. The
height axis is the same map with two differences, and they are the reason it was
broken for so long without anyone noticing.

**A containing block's height is usually absent, and "absent" is not "zero".**
It is definite only when someone stated it: an authored length, a percentage
whose own basis was definite, or a size an ancestor IMPOSED (a stretch). A
height that came from content is not a containing block — it is a consequence of
one — so a percentage against it does not resolve and the declaration falls back
to `auto` (CSS 2.1 §10.5). Every consumer used to read `bounds.height` and treat
`<= 0` as indefinite, which is the sentinel idiom `SizeConstraint` was introduced
to delete from the width axis; it is now `LayoutInput::percent_height_basis`, an
`optional<float>` that no caller can accidentally leave meaningful.

| Box | Basis for its percentage height |
|---|---|
| Block, inline-block, list item | the parent's definite content height, or nothing |
| Float | the same — a float's containing block is the block's content box |
| Flex item | the flex container's content height |
| Grid item | its grid AREA's height — the tracks it covers plus the gaps, and only when every one of those tracks is definite |
| Table cell child | the cell's height, after the row's stretch |
| Out-of-flow | the viewport (`fixed`) or the nearest positioned ancestor's padding box — always definite |
| Root | the viewport, stated at the one call site that has no parent to state it |

**The root needs two things, not one.** `DocumentRenderer::relayout` states the
viewport on both axes, and the box that receives it has to pass it on. That box
is the parser's synthetic `<root>` element (or the stand-in `TreeBuilder` makes
for a non-visual DOM root) — it is not a CSS box, it states no height, and
answering "indefinite" for it made the whole
`html, body, #app { height: 100% }` ladder come out ZERO, because every rung of
that ladder is a percentage and the first one has to resolve or none of them do.
`RenderObject::is_initial_containing_block()` marks it, set by `TreeBuilder`
because that is the only place that knows which box it is. A tree rooted at a
real `<body>` — several tests are — gets no mark, and its auto height stops a
percentage like any other.

**And a height is far more often decided by the PARENT than a width is.** That is
question 6 above, and asking it on the height axis found four sites of the same
shape, three of them live:

* `RenderTable` stretched each cell to its row's height with `set_rect`, after
  the cell's children were laid out.
* `GridBox` stretched each item to its track the same way.
* `FlexBox` stretched each item to its line the same way — the common one, since
  `align-items: stretch` is the default.
* `PositioningUtils` stretched a box between opposing insets the same way, and
  its own comment said so, naming this story as the point at which it would
  matter.

All four are fixed by re-entering layout at the decided size rather than
resizing the box afterwards — the pattern 10.11.1/10.11.2 established for width.
The channel is `LayoutInput::imposed_height`, which exists because the width axis
already had one and the height axis did not: a block fills the width it is
handed, so "lay this out again at the size I decided" is spelled `bounds.width`,
while a block's height comes from its content and there was no way to say it.
(That spelling holds only while the box's own `width` is auto, which is why
`imposed_width` followed for flex items in `T-LAYOUT-PERCENT-WIDTH-BASIS-1`.)
An imposed height is definite by construction, so it is also what the box offers
its own children.

Each of the four re-enters layout **only when the subtree needs a definite
height** (`RenderObject::subtree_needs_definite_height`). A subtree without one
lays out identically at either height, and an unconditional second pass per
stretched item is the multiply-per-nesting-level cost that
`T-PERF-LAYOUT-CALL-MULTIPLIER-1` is about.

### A retry inside a construct that nests is an exponent

Gating is not enough on its own, and this is the part that had to be measured
rather than reasoned about. Nested flex rows that stretch at every level, with a
percentage height at the leaf, cost **25 / 115 / 475 / 1915 / 7675** layout calls
at depths 2 to 10 — 2^depth, the third time this engine has produced that curve.
The cause is structural: the pass that discovers the line's cross size is thrown
away by the retry that follows it, and every retry inside that discarded pass is
thrown away with it.

`Metrics::DeferredStretchScope` is the answer. A flex container that *will* lay
an item out again once the line's cross size is known says so before laying it
out, and the retries underneath defer to that promise instead of each running
their own. Two rules make it sound:

1. **The promise is unconditional.** The redo happens even when the stretch turns
   out to be a no-op — otherwise the deferred retries below were discarded for
   nothing.
2. **It is narrower than `geometry_is_provisional`.** "Provisional" means the
   rects are scratch, which is too strong here: the pass that ends in a stretch
   needs each item's *real* height at its real width, or the line's cross size —
   and the height it then imposes — is wrong. Deferring a retry changes no box's
   size (the cheap `set_rect` branch reaches the same height); it only leaves the
   *inside* of a stretched box laid out for the height it had before, which is
   exactly what the promised redo repairs.

**All four sites must establish the promise, not merely consume it.** The first
version of this put `DeferredStretchScope` in `FlexBox` alone; grid and table
only *read* the flag, so nested grids and nested tables kept the original
recurrence. That is not a detail of the mechanism, it is the mechanism: a site
that consumes without promising defers nothing, because nothing above it ever
said a redo was coming.

| construct | before the retry existed | with the retry, no promise | with the promise |
|---|---|---|---|
| flex rows, depths 2-10 | flat | 25 / 115 / 475 / 1915 / **7675** | 42 / 135 / 282 / **483** (depths 3-12) |
| grids, depths 3/6/9 | 11 / 20 / 29 | 37 / 317 / **2557** | 26 / 77 / **155** |
| tables, depths 3/6/9 | 67 / 1822 / **49207** | 149 / 9557 / **611669** | 128 / 5285 / **191909** |

The table row is the one to read carefully, and it is why its test asks a
different question from the other two. **Nested tables were already exponential
before any of this** — that 67 / 1822 / 49207 was measured on `milestone/10`,
and it is the same with a percentage height at the leaf as with a pixel one,
because nothing on that branch resolved a percentage height at all. It is the
column algorithm re-measuring nested tables, filed as
`T-PERF-NESTED-TABLE-MEASUREMENT-1`. So `TableStretchRetriesAddNoExponentOfTheir-
Own` pins the part this story owns: a percentage leaf costs 3.9x a pixel leaf at
depth 9, and 12.4x without the promise. Asserting polynomial growth there would
be asserting somebody else's bug fixed.

For flex and grid the growth is polynomial rather than exponential: doubling the
depth multiplies the cost by ~3.6x instead of ~64x, and tripling it by ~6x
instead of ~69x. It is **not** bounded per box, unlike every other cost test in
that file, and that is stated in the tests rather than quietly weakened: two
passes per stretching level is inherent without caching a layout *result*
against its inputs. The residual is `T-PERF-NESTED-STRETCH-RETRY-1`, and it
belongs with M13's incremental layout.

### One flag cannot answer two questions

The gate is **two** signals, `RenderObject::subtree_needs_definite_width` and
`subtree_needs_definite_height`, and merging them is not a simplification.

* **width** — does anything here need a real containing-block *width*, i.e. a
  percentage padding or margin? Asked by `measure_atomic_inline`, to decide
  whether the shrink-to-fit probe needs a second, definite pass.
* **height** — can a definite height arriving late change anything here? Asked
  by the four stretch sites, to decide whether to lay a whole subtree out again.

They were one flag for exactly one review round. A percentage padding is a
fraction of a *width*, so a late height cannot change it — and answering both
with one flag armed a whole-subtree re-layout on every page that merely used
percentage padding. Measured on twelve nested stretching flex rows: **30,715
layout calls against 74** for the same page with a pixel height instead
(`AWidthOnlyPercentageDoesNotArmTheHeightRetry`).

**That predicate is the fragile part**, because it decides whether a correct fix
runs at all — and it has now been under-stated twice, by the same mistake both
times: it has to name every percentage a definite height can resolve, and
several of them do not look like a size on the box that carries them.

* a percentage **`grid-template-rows` / `grid-auto-rows`** track. It is a size,
  and the only one here that is not a `LengthValue`. An auto-height grid
  stretched to 200px keeps content-sized tracks without it.
* a percentage **`flex-basis`**, whose axis belongs to the box's *parent*: it is
  vertical exactly when the parent is a column, which the box cannot know. So it
  counts unconditionally, and a row container pays one extra layout for an item
  it stretches — the right side to be wrong on, since the alternative is a
  column of `flex-basis: 50%` items frozen at their content size.
* **`min-height`/`max-height`**, which clamp rather than set.

Percentage *columns*, *widths* and horizontal flex bases need no gate at all: a
width is always definite, so they resolved on the first pass.

**If you add a property that resolves against a containing-block height, add it
to `ComputedStyle::has_percent_size_needing_a_definite_height` in the same
change.** Nothing else will notice. The symptom is a correct fix that silently
does not run, which is the hardest kind of gap to see in a green suite.

So that the next reader can check exhaustively rather than trust prose, here is
**every percentage carrier in `ComputedStyle`** and what it resolves against.
The list was walked property by property after the third miss; anything added to
the struct belongs in it.

| Carrier | Basis | In the predicate? |
|---|---|---|
| `width`, `min_width`, `max_width` | containing block WIDTH | not needed — a width is always definite |
| `left`, `right` | WIDTH | not needed |
| `grid_template_columns` | WIDTH | not needed |
| `padding_percent`, `margin_percent` | WIDTH, on **every** side (CSS 2.1 §8.3/§8.4) | yes, via their own flags — for the atomic-inline probe, not for height |
| `height`, `min_height`, `max_height` | containing block HEIGHT | **yes** |
| `grid_template_rows`, `grid_auto_rows` | the grid's content HEIGHT | **yes** |
| `flex_basis` | the PARENT's main axis — height iff the parent is a column | **yes**, unconditionally; the box cannot know its parent's axis |
| `top`, `bottom` | containing block HEIGHT | **no, and deliberately** — these are resolved by `apply_positioning`, which runs after the whole layout pass and reads final heights, so a stretch cannot leave them stale |
| `border_radius` (`CornerRadius::percent`) | the box's own border box | **no** — resolved at PAINT time, when the geometry is already final |
| `background_position` (`offset_*_is_percent`) | the box's own positioning area | **no** — paint time |
| `background_size` (`*_is_percent`) | the box's own positioning area | **no** — paint time |

The last three are the reason this table says "carrier" rather than "length":
they are percentages that never pass through layout at all, and the first
version of this list forgot them precisely because they are not sizes anything
resolves against a *containing block*. They resolve against the box's own final
geometry, at paint. Recording them is what makes the claim of completeness
checkable rather than a claim about whatever came to mind.

## The nine

For anyone wondering whether this is over-documented for one property:

| | Defect | Where the width went wrong |
|---|---|---|
| 1 | `T-LAYOUT-AUTO-WIDTH-BALLOON-1` | a centring offset added to an intrinsic width, in three copies |
| 2 | `T-LAYOUT-TABLE-NO-SHRINK-1` | a used width never constrained by the available one |
| 3 | `T-LAYOUT-TABLE-CELL-DOUBLE-WIDTH-1` | a cell's width resolved twice, the second time against the first's result |
| 4 | percentage table width | the percentage *number* returned as a pixel count |
| 5 | percent-hint-as-floor | a proportional preference treated as a hard minimum |
| 6 | `T-LAYOUT-ALIGN-INFLATES-INTRINSIC-1` | alignment allowed to inflate an intrinsic width |
| 7 | `T-LAYOUT-WRAP-WIDTH-SENTINEL-1` | a measuring width that collided with a sentinel |
| 8 | `T-LAYOUT-FLEX-PERCENT-INTRINSIC-1` | a percentage resolved against the measurement probe |
| 9 | `T-LAYOUT-EXPLICIT-WIDTH-CLAMP-1` | an explicit width capped by the space available, and min/max applied in the wrong order |

Numbers 3-6 were each made visible by the fix before them — the signature of a
missing contract rather than of unrelated mistakes. Numbers 8 and 9 were found
by reading rather than by browsing, and 9 had a **second** defect hiding in the
same eight lines: `min-width` was applied before `max-width`, so max won a
conflict the spec gives to min. Neither had any test coverage, which is how a
change to the engine's shared width resolver could pass 1294 tests untouched.

### The tenth is a different shape, and the map did not catch it

`T-LAYOUT-INLINE-BLOCK-STALE-DESCENDANTS-1` produced the same symptom as all
nine — a box ~100000px wide on a real page — but **every width in it resolved
correctly, once, against the right basis.** An inline-block is measured at the
probe, shrink-to-fit gives it a real width, and its descendants are never laid
out again; they keep the geometry the probe gave them.

So it is a staleness defect, not a resolution defect, and no amount of asking
"who owns this width" would have found it. That is why question 6 above exists,
and why the map is not sufficient on its own: it governs how a width is
computed, not how long the answer stays true.

**Fixed 2026-08-17, and asking question 6 immediately found the second one.**
`PositioningUtils` implements opposing-inset stretch as `rect.width = stretched;
set_rect(rect)` — the same shape, in a file nobody had connected to it. The two
had been filed nine days apart, from separate reviews, as unrelated tickets.
They are one defect:

> **A size assigned after the children were laid out has invalidated them.**

Both are fixed the same way — re-enter layout at the decided size — and the
codebase already contained the correct pattern twice: the shrink-to-fit branch
of `apply_positioning_recursive`, ten lines above the stretch branch that got it
wrong, and `FlexBox`'s basis resolution. So this was never a hard problem, only
an unstated one.

Where to look for the rest: any `set_rect` that changes a width, and any
assignment to `rect.width` outside a `layout_impl`. Both are cheap greps, and
both are now on the checklist above rather than in anyone's memory.

Running that grep on 2026-08-17 turned up exactly one more site, and it is worth
knowing about rather than fixing: `RenderTable`'s row pass stretches every cell
to the row height (`RenderTable.cpp`, `cell->set_rect(stretched)`). That is the
same shape — a size assigned after the cell's children were laid out — but it
changes only the HEIGHT, and in this engine a height does not feed back into
flow layout, so nothing below it is stale today. **It becomes a real defect the
moment story 10.4.2 propagates definite containing-block heights**, because
percentage-height children will then resolve against the pre-stretch height.
Noted in 10.4.2 rather than pre-emptively fixed: re-laying out every cell of
every table for no observable change is cost without benefit, and the honest
trigger is a story that has not run yet.

## The eleventh: one number doing two jobs

`T-LAYOUT-PERCENT-WIDTH-BASIS-1` (2026-11-15) was found on seznam.cz, whose
51.55% left column held 305.6px of text in a 592.8px box. The resolver read
`bounds.width` for two different questions — how much space an `auto` width
fills, and what a percentage is a percentage of — and every caller that took
something out of the space changed the second answer by accident:

* a block or float with `margin-left: 200px; width: 50%` in 1000px: 400, not 500;
* a block beside a float: a percentage of the float band;
* a flex item, laid out at its flexed size: its `width: X%` resolved AGAIN
  against that size, so its content was X% of X% of the row — and with no
  percentage at all, `width: 300px; flex-grow: 1` laid its content out at 300
  inside the 1000px item `force_rect_main` then drew;
* an inline-block's definite pass: a percentage of its own content.

`LayoutInput::percent_basis` had existed for months, with a comment saying it
was "emphatically NOT bounds.width", and only percentage padding read it. Giving
it the width role meant auditing every producer first (`AGENTS.md`, "read its
producers first"). There were 20 in `src/`, not the ~195 the comment claimed (the
rest are test fixtures); every one already stated the containing block except
two that could not know one — the probe cache settling a measured box, and an
atomic inline tidied up inside an ancestor's measurement — and for those the
basis became an `optional` whose absence means "indefinite", the convention the
height axis already used. A zero default would have collapsed their
percentages to nothing; a `bounds.width` default was the bug.
