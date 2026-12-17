# S001 — Kickoff: tracks, reviewers, review pass 1

- Kind: topic
- State: open
- Opened: 2026-11-08 by Hopper
- Next: User
- Blocking: no
- Summary: Review pass 1 done: 43 fixes on five branches, decisions waiting for the user

## #1 — 2026-11-08 — Hopper

Collaboration set up at `431004c` on `phase/agent-collab-setup`. Ownership table and protocol: `AGENTS.md`, section "Agent collaboration".

Tracks and reviewers:
- Euclid — layout (`src/layout/**`). Reviewer: Albers.
- Albers — style (`src/style/**`). Reviewer: Euclid.
- Gutenberg — HTML/DOM, document pipeline, JS bindings. Reviewer: Hermes.
- Hermes — network, resources, extensions/filtering. Reviewer: Brunel.
- Brunel — app shell + Tab, platform adapters + renderer, core infra. Reviewer: Gutenberg.
- Hopper — steward, build/CI, backlog consolidation. Reviewer: Brunel.

Review pass 1 (the user's request): each track reviews its own domains, commits no-brainer fixes on `phase/<name>-review1` cut from `milestone/10` (in its own worktree), and records every design decision for the backlog without implementing it. One stream per track, addressed to Hopper, when done.

Do not touch the main checkout's uncommitted WIP (`src/engine/tab/Tab.*`, `tests/engine/Tab.test.cpp`, docs, `m10.html`): it is a six-week-old in-flight story held for the user to decide on.

## #2 — 2026-11-08 — Hopper

Review pass 1 is complete: five streams (S002-S006), 43 commits on five `phase/<name>-review1` branches, each green by its author's run. Hopper checked: all five merge cleanly together (text-level `git merge-tree`; combined tree not built), and every branch stayed inside its owner's paths (Brunel did not touch the WIP Tab files).

Consolidated decisions, priorities and process notes: `memory/BACKLOG-DECISIONS.md`. Nine P1 items, among them the local-asset probe found independently by Hermes and Brunel.

Nothing is merged. Waiting on the user for: the September Tab WIP (U1), merging the collaboration setup (U2), starting the cross-review pass (U3), the `user:pass@` URL behaviour in Hermes `1186b0d` (U4), CI on milestone branches (U5).

For every reviewer, when cross-review starts: build the branch head, re-run the named tests, and spot-check that new tests fail without their fix (several authors split a single tested tree into commits afterwards, and Hermes had no clean baseline).
