# Decisions (append-only)

## 2026-11-08 — Agent collaboration set up (Hopper)

The user asked (verbatim): "decide on caude only agenets and the domains they
should be responsible for and which they shoudl review. After that please have
all of them run review of their respective domains. If the fixes or refactors
are no brainer, have them do them, if decisions need be made, take note of them
for backlog and deffer till after the firt review pass".

Split chosen by Hopper under that delegation (Claude only, six agents):

- **Hopper** (steward): collaboration, build/CI, backlog consolidation. Reviewed by Brunel.
- **Euclid**: layout (`src/layout/**`). Reviewed by Albers.
- **Albers**: style (`src/style/**`). Reviewed by Euclid.
- **Gutenberg**: HTML/DOM, document pipeline, JS bindings. Reviewed by Hermes.
- **Hermes**: network, resources, extensions/filtering. Reviewed by Brunel.
- **Brunel**: app shell + Tab, platform adapters + renderer, core infra. Reviewed by Gutenberg.

Why: the codebase's module boundaries (Ports & Adapters) already cut it into
these five tracks of roughly 7-14k lines each; style and layout review each
other because the computed-style → layout seam is where M10's width defects
lived; the other three form a review cycle along their real seams (document
↔ resources, resources ↔ Tab, Tab ↔ document pipeline).

Adaptation of the skill's git rule: agents work in their own worktrees on
`phase/<name>-<slug>` branches cut from `milestone/10`, because the repo's
workflow rule requires phase branches and the main checkout held six-week-old
uncommitted WIP (`phase/scheduled-scroll-repaint`, Tab scroll repaint) that
must not be touched. The collaboration files live on `phase/agent-collab-setup`.

Pass-1 rule (from the user's request): no-brainer fixes and refactors are done
and committed on the agent's review branch; anything needing a design decision
is recorded, not implemented, and goes to `BACKLOG-DECISIONS.md` for the user.
