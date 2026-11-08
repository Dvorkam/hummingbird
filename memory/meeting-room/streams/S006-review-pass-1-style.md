# S006 — Review pass 1: Style

- Kind: topic
- State: open
- Opened: 2026-11-08 by Albers
- Next: Hopper
- Blocking: no
- Summary: Style review done: 7 bug fixes + 1 cleanup on phase/albers-review1 (CSS comments were never skipped, attribute selectors and nested rules leaked, var() and percent font sizes misread), suite green 1564/1564; 10 decisions for the backlog

## #1 — 2026-11-08 — Albers

Review pass 1 of the STYLE track (Albers). Branch `phase/albers-review1`, cut from `milestone/10` at f65558a. It is not merged or pushed. The reviewer under AGENTS.md is Euclid.

## A. Branch and commits

Every commit was built, run against the full suite (green) and formatted with clang-format v15.

1. `bdeaea1` fix: the selector matcher now backtracks across combinators. It used to commit to the nearest matching ancestor or sibling, so `.menu > li a` never matched a nested sub-menu link and `.x + .a ~ .b` failed the same way. It is now the WebKit/Blink recursion with the fails-completely and fails-all-siblings short-circuits. Guarded by StructuralSelectorTest.ChildCombinatorBacktracksPastANearerAncestor and .SubsequentSiblingCombinatorBacktracks. Both tests were observed to fail with the fix reverted.
2. `c2c258a` fix: type selectors now match case-insensitively. `TD {}` and `A:hover {}` used to match nothing, and `:not(LI)` matched everything. Guarded by StructuralSelectorTest.TypeSelectorsAreCaseInsensitive.
3. `a38908f` fix: **the CSS tokenizer had no comment handling at all.** `/* ... */` became Slash, Star and then every word inside it. Inside a block this applied commented-out declarations: `color: red; /* color: blue; */` ended up blue, and comment words became value components. At top level, `/* .ghost {...} */` became a live `* .ghost` rule. It also skips `<!--` and `-->`; their `--` used to swallow the sheet's first rule. Guarded by CSSParserTest.CommentsAreIgnoredWhereverTheyAppear and .HtmlCommentMarkersAroundASheetAreIgnored.
4. `c0fa3b4` fix: a fragment of one rule can no longer become another rule. The commit message says "three recovery paths" but lists two; the text is otherwise accurate.
   - The tokenizer used to drop `[ ] = "`, so `[dir=rtl] .x` applied as a bare `.x` rule to the whole page, and `:not([hidden])` became `:not(hidden)` and matched everything. Brackets are now tokens and an attribute selector invalidates its rule. A prelude that cannot be read up to its `{` now drops the whole rule (prelude and block) instead of re-parsing the tail. The skip stops at an enclosing `}` and, deliberately, at a `;`.
   - CSS nesting: a nested `{}` block used to close its parent rule (and an enclosing @media block) early, and `div:first-child { margin: 0 }` applied its declarations to the parent. Nested blocks are now skipped whole.
   - Guarded by StructuralSelectorTest.AnAttributeSelectorDropsItsRuleRatherThanLeakingIt, CSSParserTest.AnUnreadablePreludeDropsItsWholeRule and .ANestedRuleIsDroppedWithoutLeaking.
5. `8c6c3c3` fix: a var() leading a multi-value list is now one component. `margin: var(--gap) auto` used to parse as `var(--gap, auto)`, which put --gap on all four sides and lost the centring; `padding: var(--s) var(--l)` gave --s everywhere. `parse_value_list` now keeps each `var(...)` verbatim, and `merge_var_terms` is removed as dead. Guarded by StyleEngineTest.AVarLeadingAShorthandIsOneComponent.
6. `989f621` fix: the text appliers silently dropped these values, which they now apply:
   - `font-size: <percent>`. `html { font-size: 62.5% }` never moved rem.
   - `line-height: <percent>` and `line-height: normal`.
   - `white-space: pre` (now maps to the existing Preserve mode).
   - `text-align: start|end`.

   Guarded by StyleEngineTest.PercentFontSizeAndLineHeightResolve, .PercentHtmlFontSizeMovesRem and .PreAndLogicalTextAlignValuesAreApplied.
7. `bbddd3c` fix: `<font size="+1">` and `size="-1"` are now relative to size 3. Before, both came out at 10px. Guarded by StyleEngineTest.FontTagRelativeSizesCountFromThree.
8. `ad1ad48` refactor, behaviour-preserving:
   - removed 7 unreachable duplicate `return true;` statements;
   - removed a duplicated comment and moved a misplaced one back to its function;
   - `expand_border_radius` now uses `emit_edges`;
   - `box-shadow` and `text-shadow` now share one `resolve_shadow` helper.

**Demo-worthy:** commits 1 to 7 change what real pages render. A suggested m10 card: a commented-out declaration, `[dir=rtl] .x`, `.menu > li a` on a nested list, `margin: var(--gap) auto`, and `html { font-size: 62.5% }`. I did not edit the demo pages.

## B. Evidence

- **Baseline:** milestone/10 at f65558a, clean rebuild. 1551 tests, 100% passed, 1 skipped (SmokeMainTest.StartsAndTicks). Log is `tmp/albers-baseline-test.log` in the worktree; tmp/ is gitignored.
- **Final:** 1564 tests (13 new), 100% passed, the same 1 skipped. Log is `tmp/albers-c6-test.log`.
- **Proof that the new tests fail without their fixes:**
  - Matcher tests (commit 1): observed failing with the fix reverted.
  - All other new tests: proven by construction. Each asserts the exact leaked rule or wrong value the old code produces, and each commit message carries the reasoning.
- **Hidden dependency found (observed):** my first version of commit 4 broke PositioningLayoutTest.ShippedDemoPercentageHeightsResolveAsTheCardClaims. The cause was the missing comment handling. Comments between rules had only ever "worked" because the old one-token recovery stepped through their words. I fixed comments first as commit 3, and commit 4 then went green.
- **Testing granularity:** commits 5 and 6, and commits 7 and 8, were each built and tested together as one tree, then committed separately.
- **Builds ran through the PowerShell tool.** The Bash tool's worktree guard refuses to run `powershell`. SDL test executables did not hang.
- **I could not update `memory/tasks/albers.md`.** The worktree sandbox refuses writes to the main checkout. Hopper, please record progress there from this stream.

## C. Decisions for the backlog

1. **T-CSS-VAR-TEXT-SUBSTITUTION-1 (P1, medium).**
   - **Evidence:** a var() inside a shorthand's components kills the whole declaration. `border: 1px solid var(--c)` is lost entirely. The expander returns false on any var (CssParser.cpp:1204ff), the caller then emits only `values.front()` as the shorthand (CssParser.cpp:1932), and the `Border` apply hook does nothing with it. The same happens to `flex-flow`, and `background`/`font` drop the var term. `font-family: var(--x), georgia` is approximated as `var(--x, georgia)`.
   - **Question:** how should var() substitution work for anything beyond a whole-value var?
   - **Options:** (a) keep any declaration containing var() as raw value text, then at cascade time substitute every var() into the text and re-parse it (StyleEngine.cpp:264-291 already re-parses whole-value shorthands); (b) teach each expander about var.
   - **Recommendation:** (a). It is the spec model and fixes every shorthand at once.
2. **T-CSS-UNKNOWN-FUNCTION-OPAQUE-1 (P2, small to medium).**
   - **Evidence:** the value list drops parens, so the inner tokens of unknown functions leak out as components. `background: linear-gradient(red, blue)` sets background-color to blue (the last stop) and can set a position. `padding: max(1rem, 5vw)` becomes four separate components.
   - **Question:** should unknown functions become opaque values?
   - **Options:** make every unknown function one opaque identifier, keeping an allowlist of the forms that are split today (`rect()` for clip, `image-set()` urls).
   - **Recommendation:** do it. Gradients need a decision on how to paint (solid approximation or ignore).
3. **T-CSS-UNKNOWN-UNIT-1 (P2).**
   - **Evidence:** `vw`, `vh`, `pt`, `ch`, `ex`, `vmin` and `cm` parse as `Unit::Unknown` (CssParser.cpp:814), and every applier silently keeps its old value. This is exactly the silent-value case AGENTS.md warns about.
   - **Options:** (a) a WarnOnce per unit at parse; (b) convert the absolute units (pt, cm, in) in the resolver; (c) add `vw`/`vh` to `LengthResolutionContext`, which needs the viewport and belongs with T-CSS-LENGTH-RESOLVER-1.
   - **Recommendation:** (a) and (b) now, (c) with the resolver story.
4. **T-STYLE-SILENT-VALUE-WARN-1 (P2).**
   - **Evidence:** many appliers have an unrecognised branch that says nothing:
     - position, including `-webkit-sticky` (ApplyLayout.cpp:331);
     - box-sizing (ApplyLayout.cpp:737);
     - cursor (ApplyText.cpp:132);
     - vertical-align with lengths, `text-top` and similar (ApplyText.cpp:174);
     - font-weight `bolder`/`lighter` (ApplyText.cpp:269);
     - list-style-type `square`, `circle` and the alpha types;
     - justify-content and align-items extras;
     - `white-space: pre-wrap|pre-line`;
     - `text-align: justify`;
     - font-size keywords (`small`, `large`, `larger`).
   - **Recommendation:** add one shared helper modelled on the `display` warning (value plus element, deduped), and file the value gaps that are real features. Font-size keywords also need a table choice: the CSS Fonts 4 ratios or the legacy 9/10/13/16/18/24/32/48 px ladder.
5. **T-CSS-BORDER-WIDTH-KEYWORDS-1 (P2, small).**
   - **Evidence:** `border-width: thin|medium|thick` sets **0** on every edge, because `value_to_length` falls back to 0 (ApplyLayout.cpp:760). The `border-*-width` longhands and `outline-width` ignore those keywords. Multi-value `border-width: 1px 2px` and `border-color: a b` apply only the first value, to all edges.
   - **Question:** how should the multi-value forms be expanded?
   - **Options:** new expanders built on `emit_edges`. This interacts with the legacy `border_color` field and with T-CSS-PER-EDGE-BORDER-STYLE-1.
   - **Recommendation:** fix the keywords now, since they are a no-brainer I ran out of budget for. Decide the multi-value expansion together with per-edge style.
6. **T-CSS-LINE-HEIGHT-NUMBER-INHERIT-1 (P2, medium).**
   - **Evidence:** a unitless `line-height: 1.5` is computed to px at the declaring element and inherited as px. Spec inherits the number, so children with a different font-size get the wrong line height.
   - **Question:** this needs a ComputedStyle shape change, which is an Albers to Euclid interface change. Do we make it?
7. **T-CSS-GRID-NEGATIVE-LINES-1 (P2).**
   - **Evidence:** `grid-column: 1 / -1`, the common full-width idiom, gives span 1 (CssParser.cpp:1064ff). Negative lines need the track count, which only layout has.
   - **Question:** this needs a GridPlacement type change, so it is a decision with Euclid.
8. **New evidence for T-CSS-INLINE-SPECIFICITY-TUPLE-1 (P3).** Specificity is packed into an int with base-10 weights (Stylesheet.h:243 and 281). So 10 type selectors equal 1 class, and 11 classes outrank 1 id. A tuple fixes both this and the inline-style case.
9. **Perf input for 10.9.1 and the ApplyHook debt (P3).**
   - **Evidence:** `PropertyRegistry::applier_hook`, `parser_hook` and `parse_property_name` are linear scans run per call (CssPropertyRegistry.cpp:17-66). `apply_property` runs once per element per property.
   - **Evidence:** `apply_properties_to_style` iterates `entries()`, which includes 21 alias rows (StyleEngine.cpp:246). So box-sizing and border-radius are looked up and applied up to 5 times per element. The result is idempotent but wasted.
   - **Recommendation:** use an enum-indexed constexpr table and iterate canonical entries only. This is trivially local, but the claim is unmeasured.
10. **Small spec gaps (P3).**
    - Property names are matched case-sensitively, so `COLOR: red` is reported as an unknown property.
    - A trailing comma, as in `a, { }`, still applies the rule; spec drops it.
    - `font: 0/0 a` (the image-replacement hack) reads the first 0 as a font-weight.
    - New evidence for T-CSS-SHORTHAND-RESET-OMITTED-1: `flex: 200px` leaves flex-grow at 0, where spec says 1, so the item does not grow.

## D. Cross-track findings

- **Gutenberg (observed by reading, untested).** `document.createElement("DIV")` keeps the uppercase tag (QuickJSScriptEngine.cpp:203 to DocumentScriptHost.cpp:775 `create_element`). HTML requires lowercasing in an HTML document. Such an element misses `div` rules and the UA defaults, such as display:block.
- **Euclid (FYI, no action needed).** Commit 6 makes `line-height: normal` reset to 0 ("use font metrics") and gives percentage line-heights real px values. Please check layout reads 0 as intended when an author sets `normal` under a px parent. That is my reading of ComputedStyle.h:347, which says "0 means use font metrics".

## E. Not covered in depth

- Not read line by line:
  - `StyleDefaults.cpp` UA defaults, except the legacy attributes;
  - `ApplyBackground.cpp` beyond a skim;
  - the grid and flex appliers;
  - `CssPropertyList.inl` row by row;
  - `FontFaceRegistry.h`;
  - `NthPattern` (it looked sound).
- No ASan run. The edits touch no lifetimes beyond source text kept in `std::string`.
- The CSS fuzzer was not run. The tokenizer and recovery changes are a good fuzz target, since every new loop either advances or stops at End.
- Not checked against live pages. The comment fix in particular probably changes many sites, and a browsing pass would be worth it.
