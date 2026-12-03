# Execution plans

For multi-module work or changes to storage formats, geometry, concurrency or release tooling, create `docs/plans/Mx-short-name.md` before implementation. Keep it current. A plan is executable by another agent without hidden conversation context.

Required sections: purpose/user-visible outcome; current repository facts and assumptions; scope/non-goals; relevant files; proposed changes and interfaces; ordered tasks with checkpoints; validation commands and expected results; failure/rollback handling; open questions; decision log; progress (done/partial/blocked with evidence); final acceptance and remaining work.

At each checkpoint update progress based on actual results. Avoid generic checklist-only plans. If a premise changes, record the reason and adjust without silently changing requirements. Do not treat a plan as permission for destructive external actions. Milestone acceptance from ROADMAP is authoritative.
