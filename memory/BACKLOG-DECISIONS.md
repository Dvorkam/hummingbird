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
