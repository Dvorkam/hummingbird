# Width resolution: who resolves what, against which basis

Seven defects in a fortnight were the same defect: **a width declaration
resolved in the wrong place, or against the wrong basis, or twice.** They cost
about an hour each to fix and most of a day each to *find*, because the symptom
is always a wrong number a long way from its cause.

This document exists so the eighth is caught by reading rather than by browsing.
It states, for each declaration, **who owns the resolution** and **what it
resolves against**. If you are about to read `style->width` in a new place, the
answer is almost certainly "don't — call the owner".

## The one rule

> A width declaration is resolved **exactly once**, by the layer that owns the
> box's width, against **that box's containing block**.

Everything below is either that rule, or a documented exception to it.

## The shared resolver

`Metrics::compute_box_metrics` (`layout/geometry/metrics/LayoutMetricsUtils.h`)
is the resolver. It applies `width`, `min-width` and `max-width` against
`bounds.width`, and it is the only place that knows two rules every caller
needs:

* **`BoxWidthPolicy`** — whether this box resolves its own width at all
  (`Ignore` means someone else owns it; see the table case below).
* **`length_constrains`** — a percentage needs a definite containing block, so
  during an intrinsic pass it does not constrain and the box falls back to
  `auto`. Story 10.4.1 established this; skipping it is how a percentage
  resolves against the ~100000px measurement probe.

**If you resolve a width without going through it, you are re-implementing both
of those rules, and history says you will get one of them wrong.**

## Who owns which box

| Box | Owner | Basis | Notes |
|---|---|---|---|
| Block, inline-block | `compute_box_metrics` via `BlockBox::layout_impl` | `bounds.width` | The default path. |
| Table CELL (`td`/`th`) | the **column algorithm**, not the cell | the table's content width | `RenderTableCell` returns `BoxWidthPolicy::Ignore`, so the cell does not resolve its own `width`. The declaration is read once, by `cell_width_percent_hint` / `cell_width_absolute_hint`, as a **column hint**. |
| Table itself | `resolve_table_target_width` | the table's containing block | Reads CSS `width` and the legacy `width=` attribute. A percentage is auto during an intrinsic pass, same rule as `length_constrains`. |
| Out-of-flow (`absolute`/`fixed`) | `PositioningUtils::apply_positioning_recursive` | the containing block's **padding** box (viewport for `fixed`) | Legitimately separate: the basis is not `bounds.width`, and opposing insets can stretch the box. |
| Replaced (`img`, `video`) | `ReplacedElementUtils` | containing block, plus the intrinsic aspect ratio | Legitimately separate: an intrinsic ratio can supply a width from a height. |
| Flex item (main axis) | `FlexBox` basis resolution | the flex container's content width | `flex-basis` wins over `width`; see the divergence below. |
| Grid item | `GridBox` | the track | Only reads `width.has_value()` as a flag; the track sizing decides. |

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

* **`compute_box_metrics` CLAMPS an explicit width** —
  `target_width = std::min(target_width, resolved)`, so `width: 500px` inside a
  100px parent lays out at 100px. CSS 2.1 §10.3.3 makes an explicit width the
  *used* width; a wider child overflows.
  → `T-LAYOUT-EXPLICIT-WIDTH-CLAMP-1`
* **Flex does not apply `length_constrains`** — `FlexBox` resolves
  `child_style->width` against `metrics.content_width` with no intrinsic-pass
  guard, so a percentage flex item measured under a probe resolves against it.
  This is the same shape as the 22129px `<td>` that 10.4.1 was written to fix,
  still live on the flex path.
  → `T-LAYOUT-FLEX-PERCENT-INTRINSIC-1`
* **`RenderRule` and `RenderSelect` resolve width themselves**, bypassing
  `compute_box_metrics`. `RenderSelect` additionally adds insets unconditionally,
  so it ignores `box-sizing: border-box`.
  → `T-FORM-SELECT-SIZING-RULES-1`

## Before you add a width read

1. Is the box already covered by the table above? Then call that owner.
2. Does your basis genuinely differ, or is it just `bounds.width` again? Only
   the former earns an exception.
3. Are you giving an existing width value a **new role** — a new direction, a
   new pass? Then read every producer first; see the rule in `AGENTS.md`. A
   latent error is invisible while a value is consumed one way.
4. Percentages: does your path treat a percentage as `auto` during an intrinsic
   measurement? If not, it will resolve against a ~100000px probe.
5. Zero: is a zero width meaningful in your path, or a sentinel? A wrap width of
   0 means "never wrap" (`T-LAYOUT-WRAP-WIDTH-SENTINEL-1`).

## The seven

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

Numbers 3–6 were each made visible by the fix before them. That is the
signature of a missing contract rather than of seven unrelated mistakes.
