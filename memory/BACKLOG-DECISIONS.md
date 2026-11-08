# Deferred decisions (waiting for the user)

Filled by Hopper from the review-pass streams. Each item: id, owner, the
question, options, the owner's recommendation, and the stream it came from.
Nothing here is implemented until the user decides. Evidence labels:
**tested** (a probe or test failed on current code), **read** (found by
reading code, not run), **hyp** (hypothesised).

## Review pass 1 (2026-11-08) — streams S002-S006

Five branches, 43 commits, all green per their authors, merging cleanly
together (text-level `git merge-tree` check by Hopper; the combined tree is not
built yet). None is reviewed or merged.

| Branch | Head | Commits | Reviewer |
| --- | --- | --- | --- |
| `phase/euclid-review1` | `4f372e2` | 9 | Albers |
| `phase/albers-review1` | `ad1ad48` | 8 | Euclid |
| `phase/gutenberg-review1` | `bc2d851` | 8 | Hermes |
| `phase/hermes-review1` | `53c88a6` | 11 | Brunel |
| `phase/brunel-review1` | `300ec21` | 7 + Hopper's test registration | Gutenberg |

### U. Decisions only the user can take

- **U1 — The September WIP** in the main checkout (scheduled scroll repaint:
  `Tab.cpp/.h`, `Tab.test.cpp`, docs, `m10.html`). Brunel assessed it (S003 §E):
  builds and passes the full suite on top of its branch, low risk; it also cuts
  two story-10.2.2 rationale comments. Recommendation: Brunel lands it as its own
  phase branch, restoring the comment text. It also blocks U3's Tab.cpp line.
- **U2 — Merge `phase/agent-collab-setup` into `milestone/10`?** (docs + tools only.)
- **U3 — Run the cross-review pass** (each reviewer reads the other's branch,
  re-runs the named tests, approves or bounces), then Hopper merges. Costs
  roughly a fifth of pass 1 per reviewer.
- **U4 — Refusing URLs with `user:pass@` (Hermes `1186b0d`).** Committed as
  part of a P1 fix but is a behaviour change. Browsers navigate such URLs
  (Chrome strips/blocks credentials for subresources). Options: keep refusing;
  accept and strip credentials before the request; accept for navigation only.
  Hopper's view: strip, so the security fix stays and pages keep working. Also
  T-URL-CREDENTIALS-1: unparseable subresource URLs still go to curl with credentials.
- **U5 — CI never builds `milestone/*`** (Hopper's own finding; `ci.yml` runs on
  `master` only). The GCC/Clang legs that catch what MSVC lets through see a
  milestone only at its release PR. Options: add `milestone/**` to push
  triggers (more CI minutes); keep as is.

### P1 — wrong output on real pages, crash, or security

| Id | Owner | What | Evidence | Recommendation | Size |
| --- | --- | --- | --- | --- | --- |
| T-SEC-LOCAL-ASSET-PROBE-1 | Hermes + Brunel | Every page's relative subresource URL is first looked up in local assets, and `AssetPath` walks up to 6 parent dirs from the cwd: a remote page can load/probe local files (`assets/config/cookies.tsv`, home dir) | read, found independently by both (S003 C1, S004 C1) | Hermes: asset lookup only for internal pages; Brunel: drop the parent walk | S each |
| T-COOKIE-SCRIPT-HTTPONLY-1 | Brunel | `Tab.cpp:157` document.cookie setter must call the new `CookieJar::store_from_script`; until then scripts can still overwrite/delete HttpOnly cookies | read (S004 D) | one line, after U1 | XS |
| T-NET-THREAD-PER-REQUEST-1 | Hermes | One thread per request, never joined until shutdown; a 300-resource page opens 300 threads/connections | read (S004 C2) | bounded pool now, curl_multi later | M |
| T-IMAGE-DECODE-SIZE-CAP-1 | Brunel | No decode-time size cap; a 30000² image allocates GBs and kills the process; unbounded float→int in SVG sizing | hyp (S003 C2) | refuse >~64 MP with a WARN, clamp SVG raster | S |
| T-JS-STACK-BUDGET-1 | Gutenberg + Hopper/Brunel | Windows main thread has 1 MiB stack; pass 1 capped JS at 768 KiB (~150 nested calls) to stop a crash | tested (S005 D1) | link with `/STACK:8388608`, raise budget to ~6 MiB; alt: script thread, or runtime limit query | S |
| T-HTML-IMPLIED-END-TAGS-1 | Gutenberg | `<td>a<td>b` nests cells; dt/dd never close; li, h1-h6, p-in-button scope gaps | read (S005 D2) | cells/rows and dt/dd first | M |
| T-SVG-ATTRIBUTE-CASE-1 | Gutenberg | DOM lowercases attributes, inline SVG is re-serialized for lunasvg which needs `viewBox` etc.: icons likely mis-scaled | read, strong (S005 D3) | spec name-case table in `serialize_svg_node` after one live check | S |
| T-LAYOUT-ATOMIC-INLINE-PERCENT-BASIS-1 | Euclid | Inline-block `width:50%` in 400px gives 8-16px, not 200px | tested (S002 D1) | lay out at container width when width/min/max is a percentage; re-run layout-cost tests | M |
| T-CSS-VAR-TEXT-SUBSTITUTION-1 | Albers | `border: 1px solid var(--c)` loses the whole declaration; flex-flow, background, font likewise | read (S006 C1) | substitute into raw text and re-parse, as whole-value vars already do | M |

### P2 — correctness gaps

- **Layout (Euclid):** T-LAYOUT-FLEX-COLUMN-DEFINITE-AFTER-FLEX-1 (`height:100%` inside a growing column item is 0; tested); T-LAYOUT-LEGACY-ALIGN-VS-TEXT-ALIGN-1 (cells move blocks for any text-align; needs an Albers computed value); T-LAYOUT-GRID-LINE-LIMIT-1 (`grid-row: 100000000` allocates per row, float→int UB in parser — clamp ±10000 in parser (Albers) and GridBox); D10 flex/grid items with z-index don't create stacking contexts.
- **Style (Albers):** T-CSS-UNKNOWN-FUNCTION-OPAQUE-1 (`linear-gradient(red, blue)` paints solid blue); T-CSS-UNKNOWN-UNIT-1 (vw/vh/pt/ch/ex silently dropped); T-STYLE-SILENT-VALUE-WARN-1 (many appliers drop unknown values silently — one shared warning helper); T-CSS-BORDER-WIDTH-KEYWORDS-1 (`thin|medium|thick` → 0; keyword part is a no-brainer left over); T-CSS-LINE-HEIGHT-NUMBER-INHERIT-1 (changes ComputedStyle, with Euclid); T-CSS-GRID-NEGATIVE-LINES-1 (`1 / -1` → span 1, with Euclid).
- **Document & script (Gutenberg):** T-JS-INLINE-EVENT-HANDLERS-1 (`this`, `event`, `return false`); T-EVENT-DISPATCH-IDENTITY-1 (dispatchEvent delivers a copy); T-JS-INTERRUPT-1 (`while(true){}` hangs the browser; no memory limit); T-HTML-NOSCRIPT-TEMPLATE-1; T-HTML-SELF-CLOSING-1; T-DOCUMENT-PIPELINE-PARSE-CONTRACT-1 (latent lifetime; ASan); T-FORM-SUCCESSFUL-CONTROLS-1 (unchecked boxes and every submit button are submitted, select never).
- **Network (Hermes):** T-URL-WHATWG-PARSER-1 (large; merge RequestFilter's `host_of`); T-NET-REDIRECT-REVISIT-1 (cookie-check bounces count as loops); T-TLS-RELEASE-HARDENING-1 (`HB_TLS_INSECURE` works in release; no TLS minimum); T-CORS-SAFELIST-VALUES-1.
- **Shell & platform (Brunel):** T-GFX-CACHE-OWNER-LIFETIME-1 (caches keyed by Tab address, never released: up to 80 MB GPU per closed tab; port change); T-GFX-BYVALUE-IMAGE-CACHE-1 (inline-SVG rasters keyed by address); T-FONT-CACHE-FACE-SHARING-1 (font file re-read per miss, failures retried per draw); T-CRASH-HANDLER-STACK-GUARANTEE-1 (stack overflow dies silently; handler can deadlock on the log mutex); T-BOOKMARKS-UNREADABLE-FILE-1 (a locked bookmarks file is treated as first run, next save overwrites it — data loss).
- **Cross-track:** UA stylesheet has two `display:none` rules, so `[hidden]`, `template`, `noscript`, `datalist`, `rp` render (Albers, from S005); `createElement("DIV")` keeps uppercase and misses `div` rules (Gutenberg, from S006, read); `DocumentPainter::can_reuse_display_list` compares trees by pointer while holding raw SVG raster pointers (Gutenberg, from S003, hyp UAF).

### P3 — debt and small gaps (owner in brackets)

Euclid: max-width wraps max-content (D2), table width box-sizing/calc/min-max
(D6), IntrinsicProbe percentage basis 0 (D7, hyp), relative % offsets basis
(D8), StackingContext px-only padding (D9), flex measuring-width percentages
(D11), atomic-inline height clamp dup + dead `TextBox` width read (D12), BlockBox
vs RenderListItem inline-flow loop dup (D13; do as one piece).
Albers: specificity is a base-10 int (new evidence for
T-CSS-INLINE-SPECIFICITY-TUPLE-1), registry lookups are linear scans and
aliases re-apply up to 5x (10.9.1 input), property names case-sensitive,
trailing-comma selector list applies, `font: 0/0 a`, `flex: 200px` doesn't grow.
Gutenberg: tokenizer gaps (D11), JS binding robustness (D12), DocumentPipeline
key table / scroll capture extraction (D13), DocumentInputController state
machine waits for M11 focus work (D14), fetch upper-cases all methods (from S004).
Hermes: cookie trailing dot, invalid attr wipes valid one, schemeful SameSite,
CORS byte-exact compares, storage file-name collisions, 204/empty 200 shown as
offline, DataUrl/UrlEncoding/HTML-escape duplicates (adds to
T-HTML-ESCAPE-DEDUP-1), CurlTlsConfig's fourth `env_truthy` copy.
Brunel: tab close doesn't notify extensions (fold into the TabController
tech-debt item), history has no entry cap, `isspace` counts vertical tab in
class/header trimming, URL-bar paste keeps newlines / Esc doesn't revert,
SDLGraphicsContext split (ImageCache first), `HB_DEBUG_*=0` enables flags.

### Process notes for pass 2 (Hopper)

- Subagents in harness worktrees cannot write the main checkout's `memory/`;
  Hopper recorded their task files from their reports. AGENTS.md says so now.
- The Bash tool refuses `powershell -File scripts/build.ps1` inside a harness
  worktree; agents built with the PowerShell tool and ran tests from Bash.
- Agents shared one scratchpad and one overwrote another's commit-message file:
  scratch files must carry the agent's name.
- Several authors split one tested tree into commits afterwards, so in-between
  commits were not built individually; Hermes had no clean baseline. The
  reviewer pass should build each branch head and spot-check that new tests
  fail without their fix.
- Demo-worthy fixes (most of Euclid's, Albers 1-7, Gutenberg 1-4, Hermes 8,
  Brunel's GIF fix) are not on the demo site yet; needs a claim on
  `assets/stub/pages/**` after merge.
- Albers' comment-skipping fix will change rendering on many real sites
  (commented-out CSS used to apply). Worth a browsing round after merge.

## From cross-review (2026-11-08)

- `phase/brunel-review1` APPROVED by Gutenberg (S003#2), merged into `milestone/10` as `8f3f0b2`.
- T-SECURITY-STATE-BEFORE-COMMIT-1 (P3, Brunel; from S003#2): during navigation the padlock now reflects the target URL's scheme before any TLS handshake; Chrome shows a neutral state until commit. Decide which.
- T-HTML-DIMENSION-PARSER-1 (P3, Gutenberg; from S003#2): `parse_float` is not HTML's dimension-value parser (`width="1e2"` → 100 here, 1 in browsers; `-5`, `.5` accepted). Callers: StyleDefaults (Albers), ReplacedElementUtils and TableColumnLayout (Euclid). Note for those owners: since `cd001e6`, `1e39` becomes 0 and VT/FF around the number no longer parse.
- `phase/euclid-review1` APPROVED by Albers (S002#2), merged as the next `merge reviewed layout` commit. Nits for Euclid's next small task: the min-content cache clamp in 9443dba has no test (removing it keeps the suite green); "border box plus overflow" is computed twice (`StackingContext.cpp:196-205`, `ScrollRouting.h:61-66`): dedupe per the AGENTS rule.
- T-LAYOUT-HEIGHT-MINMAX-ORDER-1 (P3, Euclid; from S002#2, reasoned): FlexBox `:842-851`, GridBox `:423-432` and `definite_content_height` (`LayoutMetricsUtils.h:250-258`) let max-height beat min-height; CSS 2.1 §10.7 says min wins. Same shape as width defect 9.
- `phase/albers-review1`: CHANGES NEEDED from Euclid (S006#2). The CSS tokenizer has no string token, so after a38908f/c0fa3b4 a `"/*"` or `"{"` inside a quoted value wipes every following rule (observed, regression vs f65558a). Albers fixing with new commits; Euclid re-reviews the delta. All 13 new tests observed red with fixes reversed.
- Visible change to know about at merge (S006#2): a selector list containing an attribute selector is now dropped whole (attribute selectors were never supported; before, they leaked into wrong rules). `button, [type=button] {cursor:pointer}` no longer applies to `button`. Raises the value of T-CSS-ATTRIBUTE-SELECTORS-1 (M12). Live browse advised after merge.
- T-STYLE-LINE-HEIGHT-ZERO-SENTINEL-1 (P2, Albers+Euclid; from S006#2): author `line-height: 0` computes the same as `normal` (both 0 = "use font metrics"), so it lays out at normal height. Needs a distinct "normal" in ComputedStyle; decide with T-CSS-LINE-HEIGHT-NUMBER-INHERIT-1.
- T-TEST-LOG-TEMPFILE-SHARED-1 (P3, Brunel; from S006#2): LogTest.FileLinesCarryAMonotonicTimestampAndTheConsoleStaysTerse uses a fixed `%TEMP%\hb_log_stamp_test.log`, so parallel suites (several worktrees) flake with "file in use". Use a unique temp name.
- `phase/gutenberg-review1` APPROVED by Hermes (S005#2), merged as `267a947`. Nits: keygen/basefont/bgsound/frame are also void (P3); `<optgroup>` doesn't close an open optgroup, `<option><b>A<option>` still nests (P3, fits T-HTML-IMPLIED-END-TAGS-1). JS stack: recursion between ~148 and ~200 calls used to work and now throws RangeError; a forced layout from deep JS must fit in the remaining 256 KiB (untested) — both argue for T-JS-STACK-BUDGET-1 option (a), `/STACK`.
- U4 applied by Hermes (`e302f47`, `4a2484f`): credentialed URLs load stripped; `fetch()` of one is refused as browsers do. T-URL-CREDENTIALS-1 narrowed; remainder T-NET-SUBRESOURCE-URL-GATE-1 (P3, Hermes, S): refuse non-web/unparseable subresource URLs in `request_resources` before choosing a transport. CurlNetwork's backstop strip has no test.
- `phase/hermes-review1` APPROVED by Brunel (S004#3; correct counts: 25 tests red with fixes removed, 5 commits with nits), merged as `8b9d7c1`. Untested: CurlNetwork's malformed-method refusal and backstop credential strip, body-header drop on method-changing redirect; DEBUG log lines still print credentialed URLs (P3). Nobody has browsed with it yet.
- T-URL-CREDENTIALS-PUSHSTATE-1 (P3, Gutenberg, S; from S004#3, read): `history.pushState(null,'','https://u:p@<same host>/')` passes the origin check, so the address bar and history show credentials, contradicting the README note. Spec says throw SecurityError: add `|| Core::url_has_credentials(url)` near QuickJSScriptEngine.cpp:2662.
- Albers fixed the string regression in `d98385a` (S006#3); Euclid re-reviewing. Behaviour change in it: a var()-supplied font-family is normalised like a literal one (lowercase, no space after commas).
- T-CSS-STRING-VALUE-1 (P3, Albers + Euclid; from S006#3): `Value` has no string type, so `color: "red"` is accepted as an identifier. Needs a `Stylesheet.h` change Euclid consumes.
- T-CSS-VAR-URL-1 (P3, Albers; from S006#3, read): a custom property holding `url(x)` stores only `x`, so `background: var(--bg)` loses the url.
- Hopper verified the merged `milestone/10` at `8b9d7c1` (Brunel + Euclid + Gutenberg + Hermes): full Release build clean; `HummingbirdTests` 1599/1599, `HummingbirdAppTests` 12 passed + 1 skipped (smoke). Logs: `C:/Users/Dvork/repos/hb-hopper-merge/tmp/hopper-merged-{build,tests,apptests}.log`. Tested; not browsed.
- `phase/albers-review1` APPROVED by Euclid at `d98385a` (S006#4), merged as `fae3ea6`. Euclid's withdrawn nit (var comment) does not reproduce. Non-blocking follow-ups for Albers: T-CSS-FONT-FAMILY-REJECT-JUNK-1 (P3; `font-family: 14px` or `var(--f)` with `--f:14px` yields family `px`; parser skips non-name tokens), missing-semicolon recovery keeps `color:red` after a bad string (P3, pre-existing), a `var()` fallback family loses its quotes (P3, rare).
- Hopper verified `milestone/10` at `fae3ea6` (all five pass-1 branches): build clean; `HummingbirdTests` 1621/1621; `HummingbirdAppTests` 12 + 1 skipped; clang-format v15 clean on every src file changed since `f65558a`. Logs: `C:/Users/Dvork/repos/hb-hopper-merge/tmp/hopper-merged5-*.log`. Tested; not browsed, not pushed (CI on milestone/** runs only after a push).
- September scroll WIP (`phase/brunel-scheduled-scroll-repaint` @ `21c1d32`): CHANGES NEEDED from Gutenberg (S007#2, tested with two probes). Its order (rAF, timers, then scroll flush) makes a rAF requested by a scroll listener run one frame late, against HTML "update the rendering" (scroll steps before rAF); scroll-linked effects would trail by a frame. Proposed fix: keep milestone/10's order, and after callbacks repaint (without dispatching) if a scroll container moved, using a new non-dispatching `DocumentPipeline::has_unflushed_scroll()` (Gutenberg's interface; Gutenberg offers to add it on its own branch). Hopper's default under the user's "land it if it passes review": rework, not land as-is. The user may instead choose to land as-is and accept the lag.
- Headless screenshot (`phase/brunel-headless-screenshot` @ `3b4cafb`, S009): in review by Gutenberg; Hermes asked to OK `ResourceStore::in_flight_count()`; Hopper approved the CMake registration lines. Merges cleanly onto current milestone/10 (text-level).
- New observations from the first reference diffs (Brunel, S009, observed not diagnosed; owners Albers/Euclid): UA sheet uses `body {padding:8px}` and `p {margin:4px}` instead of body margin 8px / p margin 1em 0 (so `body{margin:0}` still leaves 8px); default font is sans (Roboto) vs browsers' serif; `<dd>` lacks the 40px indent; `light-dark()` and `prefers-color-scheme` unsupported (example.com painted dark); root background doesn't fill the viewport; example.com content starts cut off at y=0 despite `padding:25vh`. Candidate ids: T-UA-SHEET-DEFAULTS-1, T-CSS-LIGHT-DARK-1, T-PAINT-ROOT-BACKGROUND-FILL-1, T-LAYOUT-VH-PADDING-1.
- `phase/gutenberg-pushstate-credentials` APPROVED by Hermes (S008#2), merged `e58593b`; T-URL-CREDENTIALS-PUSHSTATE-1 done. Nit: `https://@host/` (empty userinfo) is refused; browsers accept it; refusing kept (safer, avoids a literal '@' in the address bar).
- Hermes OK'd Brunel's `ResourceStore::in_flight_count()` (S009#2, read): Requested/Loading is the right set; a transport that never answers would pin it, covered by `--timeout`; keep it out of per-frame paths in the windowed app.
- All pass-1 findings filed in `doc/TODOs.md` section "Found by agent review pass 1 (2026-11-08) - untriaged" (`09f5881`, merged `875057c`). This file stays the detailed record.
- Headless screenshot APPROVED by Gutenberg (S009#3), merged `39240f1`. Follow-ups handed to Brunel (with the scroll rework and the cookie line): honour `--hide-scrollbars` (Gutenberg's design: `DocumentPipeline::set_scroll_indicators_visible`), exit 4 promptly for an unopenable URL, doc line on `--full-page` and `100vh`. Nits left: `write_png_file` sits in a graphics factory; no end-to-end delayed-fetch capture test.
- T-JS-WINDOW-LOAD-EVENT-1 (P2, Gutenberg; from S009#3, observed): `window.addEventListener('load')`, `window.onload` and `DOMContentLoaded` never fire; only `<body onload>` runs. Content a page builds on load is missing in the browser and in reference diffs. Needs a TODOs line at the next filing.
- Hopper verified `milestone/10` at `39240f1` (pass 1 + pushState + headless): `HummingbirdTests` 1632/1632, `HummingbirdAppTests` 29 + 1 skipped. Own headless run: m10 settled in 347 ms, exit 0, 1280x800 PNG correct; `ref_diff.ps1` on info.cern.ch vs Chrome: 7.05% (run `C:/Users/Dvork/repos/hb-hopper-merge/runs/refdiff/20261108-192320-*`). Observed new: the arrow in m10's "Same z-index → document order wins" draws as a missing-glyph box: no font fallback for glyphs the primary face lacks (T-FONT-GLYPH-FALLBACK-1, P2, Brunel: Blend2DFontCache / text drawing).
- Wave 3 merged after Gutenberg's APPROVEs: scroll rework `c8f7035` (S007#6; with 12a025b), cookie HttpOnly `9447ee6` (S010#2), --hide-scrollbars + follow-ups `cb4a00d` (S011#2). Docs updated to "reviewed by Gutenberg (S007#6)", cookie ticket ticked, and T-JS-WINDOW-LOAD-EVENT-1, T-FONT-GLYPH-FALLBACK-1, T-COOKIE-HOST-ONLY-IDENTITY-1, T-SCROLL-TIMER-EVENT-ORDER-1 filed in TODOs (`10abf0b`).
