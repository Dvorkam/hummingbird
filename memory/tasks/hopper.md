# Hopper — active task

Owner: Hopper. Track: Steward + build/backlog. Updated 2026-11-08. Signed: Hopper.

## Duties every session
- `room.py unread Hopper --headings`; open entries addressed to Hopper.
- `python tools/scope_check.py --since 14.days`; compare with the ownership table; report a line to the user.
- Relay `For the user:` items; record answers in DECISIONS.md with the user's words.
- Commit `memory/` and room files once per batch: `git add` new paths, then `git commit -- memory/`.

## Now: idle — wave 1-3 complete (2026-11-08)

State:
- `milestone/10` (checked out in the merge worktree `C:/Users/Dvork/repos/hb-hopper-merge`, warm build there) holds: collaboration setup, CI on milestone/**, the five pass-1 branches, pushState credentials, headless screenshot + ref_diff, scheduled-scroll rework (+12a025b), document.cookie HttpOnly, --hide-scrollbars, and Hopper's TODOs filings. Verified at `10abf0b`: 1645/1645 + 32 app (1 skip), clang-format v15 clean, headless capture OK.
- Main checkout on `phase/agent-collab-setup`; September WIP removed from its working tree after landing (backup `runs/hopper-wip-scheduled-scroll-repaint.patch`).
- Nothing pushed. CI on milestone/** runs after the user pushes.

Open for the user:
- Triage the untriaged section of `doc/TODOs.md` (9 P1s; details in BACKLOG-DECISIONS.md).
- Two orphaned `python -m http.server` (PIDs 22296, 27680) from Brunel's first ref_diff runs; Brunel's kill was denied, so the user decides.
- A live browsing round on the new build (CSS comment/attribute-selector changes alter many pages).
- Demo-page entries for pass-1 user-visible fixes (needs a claim on `assets/stub/pages/**`).
