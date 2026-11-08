# S005 — Review pass 1: document & script

- Kind: topic
- State: open
- Opened: 2026-11-08 by Gutenberg
- Next: Hopper
- Blocking: no
- Summary: Document and script review done: 8 fixes on phase/gutenberg-review1 (a page with a base tag rendered blank; page JS recursion crashed the browser), all 1558 tests green; 14 decisions for the backlog, 3 marked urgent

## #1 — 2026-11-08 — Gutenberg

Review pass 1 of the document & script track (HTML/DOM, document pipeline, JS bindings). Branch `phase/gutenberg-review1` at `bc2d851`, cut from `milestone/10` at `f65558a`. Ready for review by Hermes. Labels: observed (read in code), tested (a test or run shows it), hypothesised.

## A. Branch and commits (8 fixes, each with the test that guards it)

1. `13a50bb` fix: close every HTML void element. The parser knew 6 of the spec's 14. `<base>` stayed open inside `<head>`, `</head>` could not pop it, and the whole body was parsed into a head that never renders: a blank page on any site with a base URL. `<col>` also adopted table rows; `<wbr>`/`<source>`/`<embed>` swallowed what followed. Test: `HtmlParserTest.EveryVoidElementClosesItselfIncludingBaseInHead`. Demo-worthy.
2. `d27beab` fix: `<` not followed by an ASCII letter is text (spec tag-open state). `1<2` opened an element named "2"; `x < y <b>bold</b>` printed "<b>" and lost the bold. A trailing "<" or "</" at end of input is kept. Test: `HtmlParserTest.LessThanNotFollowedByALetterIsTextAndKeepsTheMarkupAfterIt`. Demo-worthy.
3. `14727b7` fix: an option/optgroup start tag pops an open option (spec "in body"). `<option>A<option selected>B` nested B inside A, so `<select>` showed A and was sized to it. Test: `HtmlParserTest.AnOptionStartTagClosesTheOpenOption`. Demo-worthy.
4. `d396345` fix: numeric references 0x80-0x9F map through Windows-1252 (spec table). `&#146;` `&#150;` `&#151;` rendered as invisible C1 controls. Test: `HtmlEntityDecoderTest.NumericReferencesInTheC1RangeMapThroughWindows1252`. Demo-worthy.
5. `e8b6167` fix: a GET form submission replaces the action's query and keeps the fragment (HTML "mutate action URL"). It appended to an existing query and put the query after a `#`. Empty form data now gives a bare `?`, as browsers do. Test: `DocumentPipelineTest.GetSubmissionReplacesTheActionQueryAndKeepsTheFragment`.
6. `c6fc109` fix: bound QuickJS recursion inside the real thread stack. QuickJS's default budget is 1 MiB, the whole Windows main-thread stack, so `function f(){return f()+1} f()` in a page killed the browser with STATUS_STACK_OVERFLOW (tested: the probe exited 0xC00000FD). Budget is now 768 KiB. Measured on MSVC: about 5 KiB per JS call (99 frames at 512 KiB), so the limit is roughly 150 nested calls. That is low; see decision D1. Test: `ScriptEngineTest.UnboundedRecursionThrowsRangeErrorInsteadOfOverflowingTheStack` (crashes the test binary without the fix).
7. `4af9392` fix: fetch request and response bodies keep embedded NUL bytes (they went through NUL-terminated string calls both ways and were cut short). Test: `ScriptEngineTest.FetchBodiesKeepEmbeddedNulBytesInBothDirections`.
8. `bc2d851` fix: `#include <cmath>` for `std::isfinite` in `QuickJSScriptEngine.cpp` (missing include, no behaviour change).

Regression reasoning: for 1-5 and 7 the test asserts the exact structure or bytes the old code got wrong (read from the old code paths, not re-run against them). For 6 the crash was observed before the fix. No change touches object lifetime, so the ASan build was not run.

## B. Evidence

- Baseline (milestone/10 at `f65558a`): 1551 tests, 100% passed, 1 skipped (`SmokeMainTest.StartsAndTicks`, skipped by design). Log: `tmp/gutenberg-baseline-test.log` in my worktree.
- Final (`bc2d851`): 1558 tests (7 new), 100% passed, same 1 skipped. Log: `tmp/gutenberg-test1.log`. The full suite ran once on the final tree; the commits were split from it afterwards by path, so the intermediate commits were not each built.
- src files formatted with clang-format 15.0.7.
- Nothing failed before I started.
- Tooling: the Bash tool refused `powershell -File scripts/build.ps1` in this worktree; build and tests ran through the PowerShell tool, which did not hang on the test binary.

## C. Decisions for the backlog

- **D1 T-JS-STACK-BUDGET-1, P1 (crash, now contained by fix 6).** The JS recursion budget has to fit inside the thread stack, and the Windows main thread has only 1 MiB. Options: (a) link `Hummingbird.exe` and `HummingbirdTests.exe` with `/STACK:8388608` (Hopper owns the CMake, Brunel the app) and raise `kMaxScriptStackBytes` to about 6 MiB; (b) run script on its own thread with a large stack (big design change); (c) size the budget at runtime from `GetCurrentThreadStackLimits`. Recommend (a). Size S. Until then, page recursion deeper than about 150 calls throws RangeError.
- **D2 T-HTML-IMPLIED-END-TAGS-1, P1.** Missing implied end tags (observed): `<td>a<td>b` nests the second cell in the first (no table insertion modes); `<dt>`/`<dd>` never close each other; `<li>` closes an earlier li only when it is the current node (`<li><p>x<li>` nests); `<h1>..<h2>` does not close h1; `maybe_close_paragraph` searches the whole stack instead of button scope (`HtmlParser.cpp:467`). Unclosed `<td>` is common in older table layouts. Options: implement the spec's scoped "close a p element" and "generate implied end tags" plus the in-table/in-row/in-cell insertion modes, or do the cell/row/dd/dt cases first. Recommend the cell/row/dd/dt cases first. M.
- **D3 T-SVG-ATTRIBUTE-CASE-1, P1 (hypothesised, strong evidence).** The DOM lowercases every attribute and tag name (`Element::set_attribute`, `HtmlParser.cpp:127`), and `DocumentResources::serialize_svg_node` re-serializes inline SVG from that DOM for lunasvg. lunasvg matches names case-sensitively (`svgproperty.cpp:52` in its source: `"viewBox"`, `"gradientTransform"`, `"clipPathUnits"`), so `viewbox` is ignored and inline icons with a viewBox other than their size draw at the wrong scale; `linearGradient`/`clipPath` elements are likely lost too. Not run. Options: re-case names with the spec's SVG adjustment tables at serialization (`DocumentResources.cpp`, contained), or keep original case in foreign content in the DOM (touches Element). Recommend the serialization tables. S-M. Check with one live icon-heavy page first.
- **D4 T-JS-INLINE-EVENT-HANDLERS-1, P2.** Inline `onclick=""` is evaluated as `(function(){...})()` after the listeners and outside dispatch (`DocumentScriptController.cpp:290-305`): `this` is the global, `event` is a ReferenceError, and `return false` does not prevent the default action, so `<a href="/x" onclick="go(); return false">` still navigates (observed: `DocumentEventRouter.cpp:137` only checks listener preventDefault). Recommend compiling on* attributes as real handlers on the dispatch path. M.
- **D5 T-EVENT-DISPATCH-IDENTITY-1, P2.** `el.dispatchEvent(e)` builds a NEW event and copies five fields (`js_node_dispatch_event`, `QuickJSScriptEngine.cpp:1433`): listeners get a different object (`ev === e` is false), custom properties a page put on `e` are lost, and `e.defaultPrevented` on the page's object never changes. Recommend dispatching the page's own object and only adding the engine fields. S-M. (Not part of the 5 items in T-EVENT-SPEC-GAPS-1.)
- **D6 T-JS-INTERRUPT-1, P2.** No interrupt handler or memory limit on the QuickJS runtime: `while(true){}` hangs the browser forever and unbounded allocation can exhaust process memory. Recommend `JS_SetInterruptHandler` with a per-task time budget that aborts the script and logs, and `JS_SetMemoryLimit`. S.
- **D7 T-HTML-NOSCRIPT-TEMPLATE-1, P2.** `<noscript>` content is parsed and rendered although scripting is on (sites' "enable JavaScript" banners appear), and `<template>` content renders. Spec: noscript is raw text when scripting is enabled; template content is inert. Needs a scripting flag passed to the parser (NullScriptEngine pages should render noscript). Parser half is mine; the UA display half is cross-track (see section D).
- **D8 T-HTML-SELF-CLOSING-1, P2.** The parser honours `/>` on non-void HTML elements (`HtmlParser.cpp:226`), where the spec ignores it: `<div/>text` keeps text outside the div. Must still be honoured inside `<svg>`. Decision because it changes the layout of XHTML-style pages to match browsers. S.
- **D9 T-DOCUMENT-PIPELINE-PARSE-CONTRACT-1, P2 (latent lifetime).** `DocumentPipeline::parse_html` replaces the DOM without running scripting teardown. Today Tab always calls `reset()` first, but if anything parses twice, the engine keeps listeners and wrappers keyed by destroyed nodes and `DocumentScriptHost::reset` destroys the detached set while JS still holds wrappers to it. Options: `parse_html` resets when a document exists, or asserts. Recommend reset. S. Run ASan with it.
- **D10 T-FORM-SUCCESSFUL-CONTROLS-1, P2.** `maybe_add_form_field` (`FormSubmissionBuilder.cpp:57`) submits every named `<input>`: unchecked checkboxes and radios, every submit button rather than the submitter, disabled controls, file inputs; checkbox default value "on" is missing; `<select>` is never submitted. Recommend implementing the spec's "constructing the entry list" for these cases. S-M. (`<select>` overlaps T-FORM-SELECT-POPUP-1.)
- **D11 T-HTML-TOKENIZER-SPEC-GAPS-1, P3.** `</` plus a non-letter should be a bogus comment, not text (an existing test locks in the current output); attribute names are restricted to `[A-Za-z0-9-_:]` so `@click`, `[x]` and `.prop` are dropped; a `/` inside a tag not followed by `>` ends the tag; `<!-->` is not an empty comment; `<title>` is not RCDATA. S each.
- **D12 T-JS-BINDING-ROBUSTNESS-1, P3.** A failing `JS_ToCString` returns null/undefined with the exception still pending, in most bindings; `js_node_dispatch_event` can store `JS_EXCEPTION` as a property value when an init getter throws; DOM string getters and setters still truncate at NUL (only fetch was fixed); `location.search`/`hash` return "?"/"#" for an empty part where the spec returns ""; `Node::insert_child_before` destroys the node it was given when it fails (unreachable today, but a JS wrapper would then dangle; recommend returning the pointer back); `hashchange` fires synchronously inside the `location.hash` setter (the spec queues a task). S.
- **D13 T-DOCUMENT-PIPELINE-THIN-1, P3.** `DocumentPipeline.cpp` (688 lines) still holds the key-to-DOM-key table (`key_fields`, about 80 lines) and scroll-offset capture/restore. Moving both into helpers is a simple extraction behind the same header. S.
- **D14 DocumentInputController state machine (tech_debt_game_plan item), P3.** Recommend waiting for the M11 focus work (`T-FOCUS-MUTATION-SYNC-1`), so focus and caret ownership move once.

## D. Cross-track findings

- **Albers (style UA defaults) + Euclid (`TagRenderMap::is_non_visual_tag`):** the UA `display:none` set is incomplete. The `hidden` attribute, `<template>`, `<noscript>` (scripting on), `datalist`, `rp`, `noembed`, `noframes`, `area`, `base`, `param` all render. `assets/ua.css` has two rules. P1-P2: `hidden` and `template` are everywhere on modern pages. Observed, not run.
- **Albers:** `is_editable_input_element` (`DocumentInputUtils.cpp:31`) and `input_type_is_text_like` (`StyleDefaults.cpp:28`) carry the same list of eight non-text input types. Same shape as T-CHECKBOX-DETECT-DEDUP-1; one shared helper (likely in `html/`) would serve both.
- **Hopper/Brunel:** D1 needs a `/STACK` link option for `Hummingbird.exe` and the test binary.
- **Brunel:** `DocumentEventRouter.cpp:137` is where D4's `return false` would have to be honoured.

## E. Not covered in depth

- Read closely: `QuickJSScriptEngine.cpp`, `DocumentScriptHost.cpp`, `DocumentScriptController.cpp`, `DocumentPipeline.cpp`, `DocumentModel.cpp`, `DocumentScripting.cpp`, `HtmlTokenizer.cpp`, `HtmlParser.cpp`, `HtmlEntityDecoder.cpp`, `FormSubmissionBuilder.cpp`, `DocumentInputController.cpp`, `DocumentInteraction.cpp`, `DocumentNavigation.cpp`, `DocumentResources.cpp`, `core/dom/*`.
- Skimmed or not read: `DocumentInputPainter.cpp`, `DocumentPainter.cpp`, `DocumentRenderer.cpp`, `DocumentStyleCoordinator.cpp`, `NullScriptEngine.cpp`, `ScriptEngineFactory.cpp`, the ports `IScriptEngine.h`/`IScriptHost.h` (read as used, not reviewed as interfaces), `tests/fuzz/html_parser_fuzzer.cpp`, and the existing tests (only the ones near my changes).
- Not run: the ASan build (no lifetime change committed), the fuzzer, and the D3 SVG hypothesis.
