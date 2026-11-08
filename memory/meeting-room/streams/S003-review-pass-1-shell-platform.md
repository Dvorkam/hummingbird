# S003 — Review pass 1: Shell & platform

- Kind: topic
- State: open
- Opened: 2026-11-08 by Brunel
- Next: Hopper
- Blocking: no
- Summary: Shell and platform review done: 7 commits (5 fixes incl. animated GIFs frozen since the image-cache rework, 2 dedupes), 12 decisions for the backlog, 2 test files need registering

## #1 — 2026-11-08 — Brunel

Review pass 1, shell & platform track. Labels: observed (read in code), tested (a test shows it), hypothesised.

## A. Branch and commits

`phase/brunel-review1`, cut from `milestone/10` at f65558a. Seven commits, reviewer: Gutenberg.

1. `c356cc0` fix: animated GIFs froze on their first frame. This is a regression from T-RESOURCE-REF-1 (39eb8e6). The SDL texture cache key became {ref, w, h, format}, but one ref resolves to the current frame, and every frame has the same size. The key now also holds the resolved bitmap. Guard: `SDLGraphicsContextImageCacheTest.AnimatedFramesUnderOneRefDrawTheirOwnPixels` (in `tests/platform/CacheUtils.test.cpp`) uses the real context on SDL's software renderer and reads back pixels. It failed on the unfixed code (tested). Demo-worthy: an animated GIF on a demo page.
2. `b28c36b` fix: during a navigation, the security state came from the URL being left, not the target, so going from https to http kept the padlock until commit (tested). The order flipped when the code moved into `TabNavigationState` (43f2108). The commit also merges the duplicate `security_state_for_url` (TabDocumentReadyPolicy). Guard: `TabManagerTest.NavigationInFlightReportsTheTargetsSecurityState`. It fails with the old line.
3. `41b2fae` fix: `SDLWindow::poll_event` returned false for any event it does not translate (mouse motion, most window events). That ended `BrowserApp::pump_events`' drain loop, so keys, clicks and wheel input queued behind a pointer move waited a frame each. Guard: new `tests/platform/SDLInputTranslation.test.cpp`, which needs only the event subsystem, so it runs headless. It fails with the old single-poll body (tested).
4. `cd001e6` fix: `Core::Utils::parse_float` passed text to strtof, which accepts `nan`, `inf`, `infinity` and hex. So `<td width="nan">` or `width="infinity"` reached layout as non-finite lengths, and `width="0x40"` gave 64. It now scans a decimal prefix and rejects non-finite results. Guard: new `tests/core/ParseUtils.test.cpp`. It fails on the old body per strtof's grammar (reasoned); the 1545 existing tests still pass.
5. `0312752` refactor: `should_cache_image` and `should_cache_text` were the same eleven lines, now merged; `fill_rect` had its own copy of the viewport cull.
6. `8566ca1` refactor: three copies of `env_truthy` (BrowserApp, RenderCoordinator, SDLWindow) are now one, in `core/utils/EnvFlags.h`.
7. `e9bcf06` fix: ArenaAllocator now refuses a size near SIZE_MAX (it previously wrapped both the fit test and the block size, which is latent today), deletes copy (with a user-declared destructor, `std::move(arena)` was a deep copy), and uses `data()+offset`. Guard: `ArenaAllocatorTest.ImpossibleRequestFailsInsteadOfWrapping` (fails on the old code) plus static_asserts.

**Hopper action:** two new test files are not yet registered in `tests/CMakeLists.txt` (your file). Add `core/ParseUtils.test.cpp` after `core/ArenaAllocator.test.cpp`, and `platform/SDLInputTranslation.test.cpp` after `platform/Blend2DFontCache.test.cpp`. I verified both with a local registration that I did not commit.

## B. Evidence

- Baseline (milestone/10): 1538 HummingbirdTests and 12 app tests, all green. The baseline log `tmp/brunel-baseline-test.log` shows 1540 tests (1539 passed, 1 failed) because my two new cache tests were already compiled into that build. The one failure is the GIF test running against the unfixed context, which is the regression proof for commit 1.
- Final: 1550 and 12 green with the two new files registered locally (1543 without them). Logs are `tmp/brunel-final-test.log` and `tmp/brunel-final-apptest.log` in the worktree.
- The ASan suite (`build-asan`, `-DHB_ENABLE_ASAN=ON`) with the arena change ran 1545 and was green (`tmp/brunel-asan-test.log`). To run it locally, the MSVC `bin/HostX64/x64` directory must be on PATH for `clang_rt.asan_dynamic`.
- No failures existed before I started.
- Tooling note: this harness refuses `powershell ... scripts/build.ps1` from the Bash tool in a worktree. I built with the PowerShell tool and ran the test exes from Bash.

## C. Decisions for the backlog

1. **T-SEC-LOCAL-ASSET-PROBE-1 (P1, security; Hermes + Brunel).**
   - Evidence: `ResourceLoader.cpp:1080-1100` probes every relative stylesheet/image URL of any page against the local asset provider first. `AssetPath.cpp:48-59` then resolves a relative id by walking up to 6 parent directories from the CWD.
   - Effect: `<img src="Pictures/x.png">` on any site can load a file from the user's home, and onload/onerror tells the page whether it exists. A site's own `assets/...` paths get our bundled files.
   - Status: observed by reading, not exploited.
   - Recommendation: Hermes limits the probe to internal origins (about:, the example.dev stub). Brunel drops the walk-up for runtime lookups (exe dir / HB_ASSET_ROOT only).
   - Size: S each.
2. **T-IMAGE-DECODE-SIZE-CAP-1 (P1, crash).**
   - Evidence: no decoded-size cap (`SDLImageDecoder.cpp:46`, `SvgImageDecoder.cpp:150-164`).
   - Effect: a 30000² PNG or `<svg width="30000">` allocates GBs, and `vector::resize` throws `bad_alloc`, which ends in terminate. The 65536 plausibility check only runs at draw time. `resolve_dimension` casts an unbounded float to int (UB).
   - Status: hypothesised.
   - Recommendation: refuse to decode above a pixel cap (about 64 MP) with a WARN, and clamp SVG raster size.
   - Size: S.
3. **T-GFX-CACHE-OWNER-LIFETIME-1 (P2).**
   - Evidence: the texture and text caches are keyed by the Tab's address (`Tab.cpp:562`), and nothing releases them on tab close.
   - Effect: up to 80 MB of GPU textures stay held per closed tab until exit. A new Tab at the same address inherits the old entries, and since refs restart at the same index and generation, it could draw a closed tab's image (hypothesised).
   - Recommendation: `IGraphicsContext::release_cache_owner(owner)` (a port change), called on tab close, with TabId as the owner.
   - Size: S.
4. **T-GFX-BYVALUE-IMAGE-CACHE-1 (P2).**
   - Evidence: by-value bitmaps (the inline-SVG raster, `RenderSvg::m_image` from `unique_ptr`) still key the cache on address alone, which is the original T-GFX-IMAGE-CACHE-KEY-1 failure. A rebuild reallocates same-size bitmaps at reused heap addresses, so the wrong icon can be drawn.
   - The `IGraphicsContext.h:71-75` comment "never at risk" is wrong for the cache.
   - Options: a content id or generation on `ImageBitmap` (port type), no caching for by-value bitmaps, or store-owned rasters.
   - Recommendation: a content id.
   - Size: S-M.
5. **T-FONT-CACHE-FACE-SHARING-1 (P2, perf).**
   - Evidence: `Blend2DFontCache` keys on (path, size) with 32 entries. Every miss re-reads the font file from disk (`createFromFile`). Failed loads are not cached, so a bad path costs a disk read and an ERROR line per text draw (`Blend2DFontCache.cpp:25-44,64-74`).
   - Recommendation: a face cache by path, fonts by size, and negative caching with WarnOnce.
   - Size: S.
6. **T-CRASH-HANDLER-STACK-GUARANTEE-1 (P2).**
   - Evidence: the handler names STACK_OVERFLOW but runs on the exhausted stack, where ostringstream and SymInitialize fault again, so the process dies silently, the exact case it exists for. `HB_LOG_ERROR` also takes the sink mutex, which deadlocks if the crash happened inside `emit`.
   - Recommendation: `SetThreadStackGuarantee` at install, and a mutex-free preformatted write in the filter.
   - Size: S. Not testable in the suite.
7. **T-BOOKMARKS-UNREADABLE-FILE-1 (P2, data loss).**
   - Evidence: `BookmarkStore::load` treats "exists but cannot be opened" (an AV or OneDrive lock, permissions) as first run and seeds it. The next Ctrl+D `save()` then truncates the user's file. `save()` is also not atomic, and `add()` does not sanitise tabs or newlines in the URL.
   - Recommendation: check `exists()` before seeding, and write to a temp file then rename.
   - Size: S.
8. **T-APP-TAB-CLOSE-NOTIFY-1 (P3).**
   - Evidence: `BrowserApp::close_active_tab` (BrowserApp.cpp:424-431) replaces the last tab without `notify_extension_tab_created` (new_tab sends it), and there is no tab-removed event anywhere (`ExtensionHost.h:52-54`).
   - Recommendation: fold into the planned "tab lifecycle into TabController" tech-debt item, which I left as is: still a decision, M.
9. **T-HISTORY-ENTRY-CAP-1 (P3).**
   - Evidence: `NavigationHistory` is unbounded, so a pushState loop grows memory forever.
   - Recommendation: cap at about 50 entries like Chrome.
   - Size: XS.
10. **T-UTILS-ASCII-WHITESPACE-1 (P3).**
    - Evidence: the StringUtils trim/split/token helpers use `std::isspace`, which includes VT. WHATWG ASCII whitespace excludes it, so `class="a\vb"` gives two classes here and one in browsers. The same trim is used for HTTP OWS (SP/HTAB only).
    - Callers in several tracks need different sets.
    - Size: S.
11. **T-URLBAR-PASTE-NEWLINES-1 (P3).**
    - Evidence: UrlBar pastes clipboard text verbatim, newlines included (`UrlBar.cpp:141-143`), and Esc does not revert typed text.
    - Size: XS.
12. **SDLGraphicsContext split (existing tech_debt items).**
    - Still worth doing. The image cache is now the piece with the subtle key rules (items 3 and 4), so extract `ImageCache` first.

## D. Cross-track findings

- **Hermes:** the local-asset probe at `ResourceLoader.cpp:1080-1100` (C1).
- **Hermes:** `CurlTlsConfig.cpp:16-25` is a fourth env_truthy variant and could use `Core::Utils::env_truthy`.
- **Hermes:** `ExtensionHost` has no tab-removed notification (C8).
- **Gutenberg:** `DocumentPainter::can_reuse_display_list` (`DocumentPainter.cpp:68`) checks the render tree by pointer equality. An arena rebuild at the same address passes unless every rebuild calls `invalidate_display_list`. It appears to (`DocumentRenderer.cpp:77,137`), but the retained list holds raw `ImageBitmap*` for SVG rasters, so one missed path is a use-after-free. A generation counter would be safer. Hypothesised.
- **All tracks (Euclid, Gutenberg, Brunel):** `HB_DEBUG_*` flags use `getenv != nullptr`, so `=0` turns them on, while `HB_HEADLESS` uses truthy parsing. They are inconsistent (Tab.cpp, LayoutInvariants.cpp, DocumentPipeline.cpp, RenderTable.cpp). P3.

## E. The uncommitted Tab WIP in the main checkout (user decision)

**What it does:**
- `Tab::tick` gains a defaulted `Core::Clock::time_point now`, so tests can drive timers deterministically.
- `process_scheduled_scripts` now runs timers and rAF first (split into `run_scheduled_callbacks`) and flushes scroll events after them. A scroll that only a callback made now paints in the same tick, and scrolls made by listeners get their event on the next tick.
- Six new `ScheduledScrollTabTest` cases.
- It replaces two long rationale comments (story 10.2.2) with shorter ones, which loses some of the "why".

**Status:** it applies cleanly on current milestone/10. It is based on 45762ad, and Tab.cpp has not changed since. I built it temporarily in my worktree on top of this branch, and all 1556 tests plus 12 app tests pass. I reverted it afterwards and committed nothing.

**Not verified:** that the six new tests fail without the reorder.

**Risk:** low and contained (one method's order).

**Recommendation:** land it as its own phase branch, keeping the original 10.2.2 comment text.

## F. Not covered in depth

- Tab.cpp beyond navigate, paint and tick (WIP lock), and TabLayoutState.h.
- The text shaping and rendering path in SDLGraphicsContext.
- BrowserChrome.cpp and the headers in InputEvent.h.
- Timing.h, ColorUtils.h, CompatibilityWarnings, WarnOnce.
- SDL_image animation decode details.
- tests/renderer, tests/app/SmokeMain and UrlBar tests (read only in passing).
