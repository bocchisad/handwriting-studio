# Execution plans

For multi-module work or changes to storage formats, geometry, concurrency or release tooling, create `docs/plans/Mx-short-name.md` before implementation. Keep it current. A plan is executable by another agent without hidden conversation context.

Required sections: purpose/user-visible outcome; current repository facts and assumptions; scope/non-goals; relevant files; proposed changes and interfaces; ordered tasks with checkpoints; validation commands and expected results; failure/rollback handling; open questions; decision log; progress (done/partial/blocked with evidence); final acceptance and remaining work.

At each checkpoint update progress based on actual results. Avoid generic checklist-only plans. If a premise changes, record the reason and adjust without silently changing requirements. Do not treat a plan as permission for destructive external actions. Milestone acceptance from ROADMAP is authoritative.

## Active milestone plan

M6 implementation and validation are recorded in [`docs/plans/M6-artistic-cursive.md`](docs/plans/M6-artistic-cursive.md); its authored context variants and ligatures, bounded anchor joins, profile presets, persistent scene IDs, reversible page-space placement edits, visual QA, and clean build matrix are complete. M7 and M8 are accepted; their designs, plans, ADRs, and nine-preset evidence are linked from `docs/QA.md` and `STATUS.md`. M9 local release hardening and the configured Ubuntu/macOS/Windows hosted CI matrix are complete. Its design, implementation plan, and ADR are [`docs/superpowers/specs/2026-12-04-m9-release-hardening-design.md`](docs/superpowers/specs/2026-12-04-m9-release-hardening-design.md), [`docs/superpowers/plans/2026-12-04-m9-release-hardening.md`](docs/superpowers/plans/2026-12-04-m9-release-hardening.md), and [`docs/adr/0010-m9-release-hardening.md`](docs/adr/0010-m9-release-hardening.md). The package was cleanly shut down from an isolated LaunchServices copy and the independent review found no Critical or Important issue; one Medium (P2) staging-path race remains a documented follow-up. Distribution terms remain unapproved, and the local package must not be distributed.
