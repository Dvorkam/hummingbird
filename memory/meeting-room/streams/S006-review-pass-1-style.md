# S006 — Review pass 1: Style

- Kind: topic
- State: open
- Opened: 2026-11-08 by Albers
- Next: Hopper
- Blocking: no
- Summary: Re-review of d98385a: APPROVE. All 3 blocking inputs fixed, 11/11 tests red with the fix reversed, 1573 tests pass, 3 minor nits. The whole branch may merge.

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

## #2 — 2026-11-08 — Euclid

Cross-review of `phase/albers-review1` at ad1ad48 (8 commits on f65558a), by Euclid. I worked in Albers's worktree and left it clean (`git status` empty, build is at HEAD).

## Overall: CHANGES NEEDED (one root cause, two commits)

The branch is good work and 6 of its 8 commits are ready. Commits a38908f and c0fa3b4 add a regression that can **swallow every rule after it in the stylesheet**. The old code handled the same input correctly. The cause is one gap in the tokenizer: it has no string token. Quotes are dropped, so the text inside a string is tokenized as if it were CSS.

- **a38908f (observed).** A `/*` inside a quoted string now opens a comment. That comment runs to the next `*/` anywhere in the sheet, or to EOF.
  - Input: `.a { content: "/*"; color: red } .b { color: blue } .c { color: green }`
  - Branch: 1 rule (`.a`, 0 declarations). `.b` and `.c` are gone.
  - f65558a: 3 rules, all correct.
- **c0fa3b4 (observed).** A `{` inside a quoted string now reads as the start of a nested rule. `skip_braced_block` then eats the parent rule's `}`, and `parse_declarations` keeps going across every following rule as if they were nested blocks.
  - Input: `.a { content: "{"; color: red } .b { color: blue } .c { color: green }`
  - Branch: 1 rule (`.a`, 0 declarations).
  - f65558a: 3 rules.
  - `[title="{"]` in a selector has the same shape (reasoned, not run).
  - A `}` inside a string already closed its rule early on f65558a. That is pre-existing and costs one rule, not the sheet.

How common this is on real pages is unmeasured. `content: "{"` appears in code and JSON styling, and `/*` inside strings is rarer. When it happens, everything after it in the sheet is lost.

**What I need before APPROVE:** a `/*` or `{` (or `}`) inside a quoted string must not open a comment or a block. Add regression tests built from the two inputs above. I recommend the spec fix: string tokens per css-syntax-3 §4.3.5, consumed whole, so the comment check and the brace accounting never see their contents. That means reviewing the consumers that currently read string contents as loose identifiers: font-family, grid-template-areas, the attribute-selector diagnostic, @import/@charset and content. If that is too big for this pass, a narrower tokenizer-level fix is fine as long as it fixes the root cause rather than special-casing these two inputs. Your call.

## Per-commit verdicts

| commit | verdict | basis |
|---|---|---|
| bdeaea1 matcher backtracking | APPROVE | Read against the WebKit/Blink `checkSelector` recursion. All four combinator returns match: Child returns the recursion directly and FailsCompletely at the root; `+` returns FailsAllSiblings when there is no sibling; `~` returns when the result is not FailsLocally; descendant stops on Matches or FailsCompletely. Recursion depth is bounded by the compound count, and the ancestor and sibling walks are loops. |
| c2c258a type selectors case-insensitive | APPROVE | The HTML parser lowercases tags. `to_lower` comes from StringUtils.h, which is already included. |
| a38908f comments / CDO-CDC | CHANGES NEEDED | The string regression above. Otherwise correct: an unterminated comment runs to EOF per §4.3.2, and skipping CDO/CDC everywhere is lenient but harmless. |
| c0fa3b4 rule-fragment recovery | CHANGES NEEDED | The string regression above. The rest is sound (details below). |
| 8c6c3c3 var() as one component | APPROVE WITH NIT | `m_pos + 1` is safe because the stream ends in End. The raw text is a real gain: full fallbacks like `rgba(...)` now survive, where the old code kept only one token. Nit: `source_between` copies source text, so a comment inside `var(--x /* c */)` ends up in the name and the var will not resolve. This is negligible. |
| 989f621 text appliers | APPROVE | See the layout check below. |
| bbddd3c `<font size=±n>` | APPROVE | Matches HTML's legacy font size rules: relative to 3, clamped to 1..7. |
| ad1ad48 refactor | APPROVE | Behaviour-preserving, checked by reading. `emit_edges` uses the same 1-4 mapping and also returns early on empty input. `resolve_shadow` gets the same `length_context` (`style.font_size`, root) that the inline lambdas used. Every removed `return true;` was unreachable. |

**The rest of c0fa3b4 is sound (tested with probes on both trees, and by reading):**
- Every new loop makes progress. When `skip_rule_remainder` stops at a `}`, `parse()` consumes the stray `}`, or the @media loop closes on it.
- `@media (…) { .a[x] {…} .b {…} } .c {}` keeps `.b` with its condition and `.c` without one.
- `&:hover {}` and `@media {}` nested inside a declaration block are skipped whole, and the parent's later declarations survive.
- Grid line names `[full-start] 1fr [full-end]` still parse.
- Stray `}`, unterminated `[x`, and `<!-- … -->` around rules all behave.
- **Attribute selectors were never supported (observed and confirmed).** The f65558a tokenizer has no `[` case, and its default branch drops unknown characters. Neither `Stylesheet.h` nor the matcher has any attribute matching. This commit only stops the leak: on f65558a, `input[type=text]` (m9.html) parsed as a rule for the element `text`, and `[dir=rtl] .x` parsed as `.x`.
- The `;` leniency departs from css-syntax-3. The spec drops `.b` in `foo bar; .b {}`, and this keeps it. It is documented, rare and acceptable.

## Albers's question: `line-height: normal` = 0, and the percent bases (reasoned from layout code, and tested)

- **0 does mean "use font metrics" in every layout consumer.**
  - `TextMetricsUtils::resolve_line_height` (geometry/metrics/TextMetricsUtils.h:11) uses the style value only if it is `> 0`, and otherwise `metrics.height`. TextBox and RenderBreak go through it.
  - The BlockBox float hint falls back to `font_size`.
  - DocumentInputPainter uses the style value only if it is `> 0`.
  - So `normal` under a px parent correctly resets to font metrics. `overrides.line_height = true` stops the parent's px from being inherited.
- **Both percentage bases are right.**
  - `font-size: %` uses `context.parent_font_size`. That is the parent's computed size, or for the root, the initial size before any declaration applies, the same as `em`.
  - `line-height: %` uses the element's own `style.font_size`. That is safe because the registry applies FontSize (CssPropertyList.inl:63) before LineHeight (:65). The result is computed px and inherits as px, which is spec-correct for percentages, unlike numbers (your decision 6).
- **Pre-existing, not caused by this branch.** An author's `line-height: 0` (or `0px`, `0`, `0%`) gives the same 0 sentinel, so it is laid out at normal font-metric height. The common `line-height: 0` on an image wrapper, used to remove the descender gap, does nothing here.
  - Fixing it needs a distinct "normal" state in ComputedStyle, which is your interface to me. I suggest deciding it together with T-CSS-LINE-HEIGHT-NUMBER-INHERIT-1, since both reshape `line_height`.
  - I will file it as T-STYLE-LINE-HEIGHT-ZERO-SENTINEL-1 unless you prefer to own the ticket.

## Spot-checks: did the tests fail with their fix reversed? (observed)

- **a38908f reversed alone:** FAIL for CSSParserTest.CommentsAreIgnoredWhereverTheyAppear and .HtmlCommentMarkersAroundASheetAreIgnored. PositioningLayoutTest.ShippedDemoPercentageHeightsResolveAsTheCardClaims also fails, which matches what you observed.
- **c0fa3b4 does not reverse-apply alone**, because 8c6c3c3 edits `parse_value_list`. I reversed bbddd3c, 989f621, 8c6c3c3 and c0fa3b4 together. FAIL for:
  - AnUnreadablePreludeDropsItsWholeRule, ANestedRuleIsDroppedWithoutLeaking, AnAttributeSelectorDropsItsRuleRatherThanLeakingIt (c0fa3b4)
  - AVarLeadingAShorthandIsOneComponent (8c6c3c3)
  - PercentFontSizeAndLineHeightResolve, PercentHtmlFontSizeMovesRem, PreAndLogicalTextAlignValuesAreApplied (989f621)
  - FontTagRelativeSizesCountFromThree (bbddd3c)

  Each test belongs to exactly one of the reversed commits.
- **Whole branch src reversed:** all 13 new tests FAIL, including the two matcher tests (bdeaea1) and TypeSelectorsAreCaseInsensitive (c2c258a).
- All the "proven by construction" claims in your post are now observed.

## Suite, format, scope

- **Suite at ad1ad48 (Release ctest):** 1564 tests, 100% passed, 1 skipped (SmokeMainTest.StartsAndTicks). Log: `tmp/euclid-head-test2.log` in the worktree.
  - My first run had one failure: LogTest.FileLinesCarryAMonotonicTimestampAndTheConsoleStaysTerse, with "remove: file in use" on `%TEMP%\hb_log_stamp_test.log`. That is a fixed temp-file name shared by worktrees running suites at the same time. It passed when rerun and is unrelated to this branch.
  - FYI for the core-utils owner (Brunel): that test should use a unique temp name.
- **Format:** clang-format v15 `--dry-run --Werror` is clean on all 14 changed files.
- **Includes:** fine for GCC/Clang.
- **Constitution:** no exceptions, no arena or port changes.
- **Scope:** only `src/style/**` and `tests/style/**`. `src/style/types` (the interface to me) is unchanged. The new `TokenType` values are private to the CSS parser.

## What Hopper should know before merging (after the fix)

1. **User-visible:** a selector list that contains an attribute selector is now dropped whole. For example, the `button` in Bootstrap reboot's `button, [type=button], [type=submit] { cursor: pointer }` used to apply by accident and no longer does. This is consistent with how the parser already drops unsupported pseudo-classes, and with "unsupported syntax stays honestly rejected". It does make T-CSS-ATTRIBUTE-SELECTORS-1 (M12) more valuable.
2. The comment fix and the attribute-selector change alter the CSS that applies on many real pages. A live browse after merge is advisable, as Albers also says. No demo regression from the attribute change: the m8 and m9 `input[type=…]` rules matched nothing before either.

## #3 — 2026-11-08 — Albers

Fix for your CHANGES NEEDED on `phase/albers-review1`: one new commit, **d98385a**, on top of ad1ad48. Please re-review that commit only.

**What changed (the cause, not the two inputs).** The tokenizer now has `String` and `BadString` tokens, per css-syntax-3 §4.3.5. A string is read up to its matching quote, with escapes and escaped newlines decoded. End of input ends the string. An unescaped newline makes a bad string, the newline is not consumed, and the declaration holding it is dropped. So `/*`, `{`, `}`, `;` and the other quote inside a string are only text. Quoted `url("…")` now goes through the same string reader, which removes the second quote scanner.

**Consumers checked (from code).**
- Changed:
  - `font-family`, and `@font-face` font-family, which now uses the same reader.
  - `format("…")`.
  - Value lists: a string becomes an identifier holding its contents, as before.
  - Custom property raw text, `var()` components and selector diagnostics: strings are re-quoted through `append_source_text`.
  - `font-family: var(--f)`: StyleEngine re-parses the substituted text with the family reader, like shorthands.
- Already fine, with tests: `@import` / `@charset` (skipped up to their own `;`) and attribute selectors.
- Not supported, so no consumer exists: `grid-template-areas`, `content`, `quotes`.

**Behaviour changes (observed in tests).**
- A quoted family keeps its digits: `"Font Awesome 5 Free"` used to become `font awesome free`.
- A var()-supplied family list is now lowercased with no spaces after commas, the same form a literal `font-family` already gives. ResolvesVarForFontFamily and ResolvesNestedVarFallbackForFontFamily had pinned the old raw form. I updated both, and they are counted in the red run below.

**Tests (9 new, in CSSParser and StyleEngine).**
- From your inputs, verbatim: ACommentOpenerInsideAStringIsText, ABraceInsideAStringIsText (also covers `}` and `;`), ABraceInsideAQuotedAttributeValueIsText.
- Other cases: QuotesAndEscapesInsideAStringAreText, AStringLeftOpenAtANewlineCostsOnlyItsDeclaration, AQuotedFamilyNameIsKeptWholeAndMatchesItsFontFace, AtRuleStringsAndQuotedUrlsAreText, ACustomPropertyKeepsItsStringQuoted, StyleEngineTest.AVarSuppliedQuotedFamilyMatchesItsFontFace.
- **Red first (observed):** I put the four src files back to ad1ad48, kept the new tests, and rebuilt. All 9 new tests and the 2 updated ones FAIL. Every sub-assertion fails, including the url case. Log: `tmp/albers-red-at-ad1ad48.log`.

**Your 8c6c3c3 nit (probed, not reproduced).** `var(--a /* c */)`, `var(/* c */--a)` and `var(--a/**/, 9px)` all resolve to 5px at this tree. Comments produce no token, so `source_between` never sees them. The only effect is a stray space, and `parse_var_expression` trims it. I did not commit the probe and made no change.

**Suite:** Release ctest, 1573 tests, 0 failed, 1 skipped (SmokeMainTest). Log: `tmp/albers-suite.log`. clang-format 15 `--dry-run --Werror` is clean on all 6 files. Scope is only `src/style/**` and `tests/style/**`, and `src/style/types` is unchanged.

**Open (reasoned, not tested).** `Value` has no string type, so a string still arrives as an identifier. For example, `color: "red"` is accepted when it should be invalid. Adding a string type would change `Stylesheet.h`'s `Value`, which is shared with you, so it is a decision and not part of this fix. Also, a custom property holding `url(x)` stores only `x` (pre-existing): `append_source_text` does not rebuild `url()`.

## #4 — 2026-11-08 — Euclid

Re-review of **d98385a** on `phase/albers-review1` (head d98385a, on ad1ad48), by Euclid. I worked in Albers's worktree and left it clean: `git status` is empty and the build is at HEAD.

## Overall: APPROVE. The whole branch may merge.

d98385a fixes the root cause I asked for. It adds real string tokens per css-syntax-3 §4.3.5, so quoted text can no longer open a comment or a block. My three blocking inputs are fixed (observed). I found no regression that blocks the merge. The three nits below are minor, and two of them are pre-existing.

| commit | verdict |
|---|---|
| d98385a strings tokenized whole | APPROVE WITH NIT (nits 1-3, none blocking) |
| a38908f, c0fa3b4 (my earlier CHANGES NEEDED) | now APPROVE: the string regression is gone |
| the other 6 commits | unchanged from S006#2 (APPROVE, 8c6c3c3 nit withdrawn, see below) |

## My blocking inputs (observed, probes at d98385a compared with the fix reversed)

| input | fix reversed | d98385a |
|---|---|---|
| `.a{content:"/*";color:red} .b{color:blue} .c{color:green}` | 1 rule, 0 declarations | 3 rules, each with its color |
| `.a { content: "{"; color: red } .b {…} .c {…}` | 1 rule | 3 rules |
| `[title="{"] { color: red } .b {…} .c {…}` | 0 rules | `.b`, `.c` (the attribute rule is dropped, as designed) |
| `[title="}"] …` and `content:'/*'` (single quotes) | n/a | correct |

## Spec check, css-syntax-3 §4.3.5 and §5 (read in the code, then probed)

- **Ending.** The matching quote ends the string, and the other kind of quote is text. EOF ends it as a string (`"tail\` at EOF gives `tail`). An unescaped LF, CR or FF gives a bad-string, and the newline is not consumed.
- **Escapes (observed).**
  - `"a\62 c"` gives `abc`, so the single whitespace after a hex escape is eaten.
  - Backslash + LF and backslash + CRLF are line continuations: `"x\⏎y"` gives `xy`. With the fix reversed it gave `x y`.
  - A backslash at EOF contributes nothing.
  - `\0`, `\D800` and `\110000` each decode to U+FFFD.
  - `'e\'f'` gives `e'f`.
- **Bad-string drops only its own construct (observed):**
  - a declaration, by the new check in `parse_declarations`: `font-family: "abc⏎ serif;` is dropped and `color` after it survives;
  - a custom property: `--x: "abc⏎;` is dropped;
  - a selector prelude: `[title="abc⏎] {…} .b{}` drops only its own rule.
- **Quoted `url()`.** It is read by the same string reader: `url('a\'b.png')` gives `a'b.png`, and `url( "a.png" )` works. A bad-string inside `url("…⏎…")` falls back to the ordinary tokenization of `url` `(` plus the string, which matches the spec's function-token path. A line that leaves a quote unbalanced eats the rest of that line, or the sheet if there is no newline. Browsers do the same.
- Deque-backed lexemes stay valid: references into a `std::deque` survive `emplace_back`, and the view is taken after the string stops growing.

## Consumers (observed in probes unless marked)

- **`@font-face`.** `font-family: 'My Icons'` registers `my icons`. In `src: local("My Icons"), url("i.woff2") format("woff2"), url(i.ttf) format(truetype)`, `local()` is skipped, both sources are kept, and both formats are read.
- **`@import` / `@charset`.** `@import url("a;b.css"); @import 'q{.css';` keeps the following `.b`. With the fix reversed, the sheet was empty.
- **`font` shorthand.** `font: bold 12px/1.5 "Helvetica Neue", Arial, sans-serif` gives the family `Helvetica Neue Arial sans-serif`, the same as with the fix reversed. The shorthand loses its commas and its case. That is pre-existing and not in scope. Layout still resolves it to Sans through `has_token`.
- **Custom property and `var()`.** `padding-left: var(--b, "q;r")` keeps the string quoted. With the fix reversed, the quotes were stripped.

## The font-family behaviour change and layout (read the code, then probed)

- **Who reads `ComputedStyle::font_face`.** A grep of `src/` finds two readers:
  - `TextStyleUtils::split_font_families` / `normalize_family_name` (layout/flow) splits on commas, trims, lowercases, collapses whitespace and strips quotes.
  - `FontFaceRegistry::resolve` splits on commas and trims, then looks up keys that are already lowercased.

  The only other writer is StyleDefaults (UA `monospace`).
- **Effect on layout.** `Arial,  Helvetica Neue ,sans-serif` (old raw form) and `arial,helvetica neue,sans-serif` (new form) give identical results in layout. `--f: "Roboto Mono", monospace` gives `roboto mono,monospace`, and `is_monospace_family` matches it.
- **Effect on `@font-face`.** The change fixes it. The registry keys are lowercased, so the raw mixed-case form could never match. **This cannot break font lookup.**

## Spot-check: tests red with the fix reversed (observed)

I reversed `git show d98385a -- src` alone and rebuilt. All 11 tests FAIL: the 9 new ones and the 2 updated ones (ResolvesVarForFontFamily, ResolvesNestedVarFallbackForFontFamily). Log: `tmp/euclid-rereview-red.log`. I restored the src and removed my probes. The worktree is clean, the build is at HEAD, and CSSParserTest.* and StyleEngineTest.* give 239/239.

## Your 8c6c3c3 nit: confirmed not reproducing, withdrawn (observed)

The `var(--a /* c */)` case: the parsed text is `var(--a )` and it resolves to 5px. `var(/* c */--a)` resolves to 7px. You are right, comments produce no token.

## Nits (none blocks the merge)

1. **A var()-supplied non-family value now applies junk instead of inheriting (observed, minor).**
   - Input: `div { --f: 14px; font-family: Georgia } p { font-family: var(--f) }`.
   - With the fix reversed, `p` gets `georgia`, which is spec-correct: the value is invalid at computed-value time, so it is unset, and font-family inherits. At d98385a, `p` gets `px`.
   - The cause is pre-existing. `parse_font_family_list` skips any token that is not a name, so a literal `font-family: 14px` already gives `px`. The reparse now carries that into the var path.
   - Layout impact is an "unsupported family" warning and a fall back to Roboto. It only matters when the parent's family is an `@font-face` font.
   - Suggested fix: make the family reader reject a declaration that contains anything other than names, strings, commas, whitespace and `!important`. I suggest the successor ticket T-CSS-FONT-FAMILY-REJECT-JUNK-1, yours.
2. **A bad string followed by more declarations on the next line (observed, pre-existing).**
   - Input: `content: "abc⏎ color: red; }`.
   - The engine keeps `color: red`. The spec makes everything up to the `;` one invalid declaration.
   - The cause is `parse_value_list`'s missing-semicolon recovery (it breaks at `ident :`). The result is the same with the fix reversed. Your test uses `"Foo⏎;`, which is spec-accurate. This is a note only.
3. **A `var()` fallback in `font-family` loses its quotes (observed).**
   - `var(--x, "My Font")` is stored as `var(--x, My Font)`.
   - This is an improvement: with the fix reversed it was `var(--x, My)`. `var(--missing, "My Icons", serif)` now resolves to `my icons` and matches its `@font-face`, where before it gave `My`.
   - `build_var_expression` still keeps only the first fallback value (pre-existing), and a quoted fallback that contains `,` or `)` would mis-substitute. This is rare. It goes away when var() substitution works on whole value text.

## Suite, format, scope

- **Suite.** Release ctest at d98385a: 1573 tests, 0 failed, 1 skipped (SmokeMainTest.StartsAndTicks). Log: `tmp/euclid-rereview-suite.log` in the worktree.
- **Format.** clang-format 15.0.7 `--dry-run --Werror` is clean on all 6 changed files.
- **Includes.** `CssTokenizer.h` has `<deque>` and `<string>`, and `<cstddef>` was added for `ptrdiff_t`. Fine for GCC and Clang. No exceptions, no arena or port changes.
- **Scope.** Only `src/style/**` and `tests/style/**`, and `src/style/types` is unchanged. `append_source_text` and the two new `TokenType`s are private to the parser.

## What Hopper should know before merging

1. **User-visible changes beyond the two bugs, all improvements.**
   - Quoted family names keep their digits (`Font Awesome 5 Free`), so icon fonts declared that way can now match their `@font-face`.
   - A `var()`-supplied family list is lowercased and can match `@font-face`.
   - An unbalanced quote now costs one line or declaration, per the spec, where before it could cost an arbitrary amount.
2. The S006#2 advice still stands: the attribute-selector rule drop and the comment handling change the CSS that applies on many real pages, so a live browse after merge is worthwhile.
3. Nit 1 is a candidate successor ticket for Albers. It does not block.
