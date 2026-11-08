# Comparing a page against a reference browser

Use this when a page "looks wrong" and you want to know where and by how
much, or when you want a before/after picture of a layout fix. It is a
diagnostic, not a test gate: font rasterisation differs between any two
engines, so a pixel diff never reaches zero, and M10 deliberately chose
layout invariants over golden snapshots (story 10.11.3). Use the diff to find
the place; then write an invariant or a fixture for what you found.

## Running it

```powershell
scripts\build.ps1                              # the script warns on a stale binary
scripts\ref_diff.ps1 https://example.com       # Chrome, 1280x800
scripts\ref_diff.ps1 m10                       # example.dev/m10, served locally to both
scripts\ref_diff.ps1 page.html -Size 390,844 -Reference edge
scripts\ref_diff.ps1 https://news.ycombinator.com -FullPage -Tolerance 32
```

Each run gets its own folder under `runs\refdiff\` (gitignored):

| File | What it is |
| --- | --- |
| `hummingbird.png`, `reference.png` | The two screenshots, same viewport. |
| `diff.png` | Mismatched pixels in red over a faded grey copy of the reference; magenta where the sizes differ. |
| `summary.txt`, `summary.json` | Mismatch percentage, max channel delta, sizes, both exit codes, Hummingbird's result line. |
| `hummingbird.log`, `hummingbird-stdout.txt` | Hummingbird's session log and its `[headless]` result line. |
| `reference-stderr.txt`, `server.log` | The reference browser's console and, for local pages, the request log. |

## Reading the result

- **Look at `diff.png` before the number.** A thin red outline around every
  glyph is anti-aliasing. A solid red band, or text drawn twice a few pixels
  apart, is a layout difference: the band's top edge is where the two
  documents first disagree, and everything below it usually inherits the
  offset.
- **The first disagreement is the one to chase.** Vertical drift accumulates:
  one wrong margin near the top moves every later block, so the bottom of a
  page can be all red over a single root cause.
- **`hummingbird_said` matters.** Exit `3` means the page never settled; the
  line names what it was waiting for ("2 resource(s) in flight"). Exit `4`
  means Hummingbird's screenshot is its own error page, or blank when it
  refused the URL outright (a `data:` URL, for one); that exit is immediate.
- **Rerun once if a network page's result looks strange.** A slow server can
  time out one run and not the next.

## What is held equal, and what is not

Held equal: viewport size, device scale factor 1, light colour scheme (Chrome
gets `--blink-settings=preferredColorScheme=1`, because Hummingbird has no
dark mode and Windows in dark mode would otherwise change the reference), an
empty profile on both sides, the same URL. Local files and demo pages are
served over `http://127.0.0.1` by Python's `http.server`, because Hummingbird
does not load `file://`.

Not held equal, and visible in every diff:

- **Fonts.** Hummingbird draws with bundled Roboto; Chrome uses the system
  fonts the page asks for (Arial, Segoe UI). Text-heavy pages show a few
  percent of mismatch from this alone.
- **`--full-page` and `vh`.** Hummingbird's full-page capture resizes the
  viewport to the document height, so a `100vh` box grows to the whole
  document. Chrome's beyond-viewport capture keeps the window's `vh`. A page
  with viewport-height sections differs below the first screen for that reason
  alone.
- **`example.dev` URLs inside demo pages.** Only Hummingbird serves that host,
  so absolute links to it resolve in Hummingbird and fail in the reference.
- **Script-driven content** behaves as each engine's JavaScript allows; a
  missing DOM API in Hummingbird shows up as missing content.

## How the headless capture works

`Hummingbird --headless` (see `src/app/HeadlessScreenshot.cpp`) builds one
`Tab` on the real network stack with an in-memory profile, and draws into an
offscreen software canvas (`create_offscreen_graphics_context`, the same
`SDLGraphicsContext` the window uses, over an SDL surface instead of a
window). It ticks every 16 ms until `SettleTracker` reports the page settled
or the timeout passes, paints once, reads the pixels back through
`IGraphicsContext::read_pixels` and writes them with SDL_image's PNG encoder.
The settle facts come from `Tab::load_progress()`.
