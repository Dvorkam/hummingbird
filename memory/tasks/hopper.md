# Hopper — active task

Owner: Hopper. Track: Steward + build/backlog. Updated 2026-11-08. Signed: Hopper.

## Duties every session
- `room.py unread Hopper --headings`; open entries addressed to Hopper.
- `python tools/scope_check.py --since 14.days`; compare with the ownership table; report a line to the user.
- Relay `For the user:` items; record answers in DECISIONS.md with the user's words.
- Commit `memory/` and room files once per batch: `git add` new paths, then `git commit -- memory/`.

## Now: wave 2 (cross-review, user decisions, headless feature)
Started 2026-11-08 after the user's answers (DECISIONS.md, same date).

Done:
- `phase/agent-collab-setup` merged into `milestone/10` (`c828780`); CI on `milestone/**` merged (`2d91257`). Merge worktree: `C:/Users/Dvork/repos/hb-hopper-merge` (on `milestone/10`).
- WIP backup patch: `runs/hopper-wip-scheduled-scroll-repaint.patch`.

Merged into milestone/10 (all reviewed): brunel-review1 `8f3f0b2`, euclid-review1 `bae92e8`, gutenberg-review1 `267a947`, hermes-review1 `8b9d7c1`. Merged tree verified at `8b9d7c1`: 1599/1599 + 12 app. albers-review1 merged `fae3ea6` after S006#4; tree verified at `fae3ea6`: 1621/1621 + 12 app, format clean. Then pushState `e58593b`, TODOs filing `875057c`, headless `39240f1`; verified at `39240f1`: 1632/1632 + 29 app; own headless + ref_diff runs OK.

Running (wave 3): Brunel units A (scroll rework on 12a025b), B (cookie HttpOnly), C (--hide-scrollbars + nits); all to Gutenberg for review.

Running:
- Albers reviews Euclid (S002), Euclid reviews Albers (S006), Gutenberg reviews Brunel review1 (S003), in the authors' warm worktrees.
- Hermes: strips URL credentials instead of refusing + README note (S004, then --next Brunel), then reviews Gutenberg (S005).
- Brunel (own isolated worktree): lands the September WIP on `phase/brunel-scheduled-scroll-repaint`, then builds the headless PNG export + `scripts/ref_diff.ps1` on `phase/brunel-headless-screenshot`; both to Gutenberg for review.

Next (wave 3):
- Brunel reviews Hermes's branch (after Hermes's U4 commit).
- Gutenberg reviews the WIP branch and the headless branch.
- Merge every APPROVED branch into `milestone/10` (`merge reviewed ...`), build + full suite on the merged tree before telling the user.
- After the WIP branch merges: restore the 8 WIP files in the main checkout (backup patch kept), with a note to the user.
- Then the Tab.cpp:157 `store_from_script` line (Brunel, needs Hermes merged) and the demo-page claim for pass-1 fixes.
