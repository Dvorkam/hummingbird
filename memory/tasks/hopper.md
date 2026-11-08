# Hopper — active task

Owner: Hopper. Track: Steward + build/backlog. Updated 2026-11-08. Signed: Hopper.

## Duties every session
- `room.py unread Hopper --headings`; open entries addressed to Hopper.
- `python tools/scope_check.py --since 14.days`; compare with the ownership table; report a line to the user.
- Relay `For the user:` items; record answers in DECISIONS.md with the user's words.
- Commit `memory/` and room files once per batch: `git add` new paths, then `git commit -- memory/`.

## Now: run review pass 1
Objective: all five tracks review their domains, fix no-brainers on their own
`phase/<name>-review1` branches, and send deferred decisions to Hopper.

Acceptance:
- Five streams posted (one per track) with branch, commits, test evidence.
- `memory/BACKLOG-DECISIONS.md` consolidated; `doc/TODOs.md` gets the agreed `T-*` entries after the user decides.
- Each review branch reviewed by its reviewer before Hopper merges it into `milestone/10`.

Interim progress:
- 2026-11-08: collaboration set up on `phase/agent-collab-setup`; five reviewers launched as subagents in worktrees.

Open questions for the user:
- The main checkout carries uncommitted WIP from 2026-09-27 (scheduled scroll repaint in `src/engine/tab/Tab.*`, its test, docs and demo). It is Brunel's domain. Who finishes it, and may it be committed to its own branch?
- Merge `phase/agent-collab-setup` into `milestone/10`?
