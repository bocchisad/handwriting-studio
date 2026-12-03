# AGENTS.md — repository instructions

## Mission
Build Handwriting Studio, an offline C++23/Qt 6 desktop editor for creative typography from user-owned or authorized handwriting samples. Preserve source artwork. Export clearly identifiable digitally generated artwork; no signature imitation, impersonation or authenticity claims.

## Before coding
- Read README.md, SPEC.md, ARCHITECTURE.md, ROADMAP.md, STATUS.md and the relevant docs/ sections. Read PLANS.md for multi-module changes.
- Inspect existing files, git status, compiler and dependency availability. Do not overwrite unrelated work. Use the requested milestone; if absent, select the earliest incomplete milestone whose prerequisites are satisfied.
- For new architecture choices, record an ADR with motivation, alternatives, tradeoffs and validation. Do not change public formats or scope silently.

## Non-negotiable constraints
- C++23 with RAII, standard library types and explicit ownership. No mandatory Python runtime, web service, cloud, analytics or GPU.
- Domain and geometry targets must not depend on Qt or GUI types. Platform adapters may use Qt. Do not add cross-language bindings.
- Source of truth: canonical SVG + JSON. Database is a rebuildable index. Generated project contains an immutable resolved scene and enough profile data to reopen offline.
- Use one scene model for preview and export. Do not repeatedly parse SVG in render loops. Do not render each glyph as a separate QWidget.
- No global mutable RNG; generation takes explicit seed and algorithm version. Test determinism and preserve existing source files.
- Only constrained static SVG. Reject unsafe XML, external resources, unsupported features, malformed paths and archive traversal; resource limits are mandatory.
- Avoid premature GPU, broad plugin ABI, heavy dependencies and speculative optimization. Profile before optimizing.
- Keep visual typography features bounded and user-controllable; generated artwork is labeled as such, and no claims of indistinguishability from physical handwriting.

## Engineering standards
- Names: PascalCase types, snake_case functions/variables, trailing underscore private members; exceptions only for standard overrides. UTF-8 files. English identifiers; UI translatable with tr().
- Prefer value semantics, const, std::span, std::string_view only with safe lifetimes, enum class, unique_ptr. No owning raw pointers. Use std::expected or project Result at boundary; document exception strategy. No silent failure, unchecked narrowing, UB, dangling views or magic numbers.
- All geometry is finite double precision in documented units. Explicit conversions. No float comparisons without appropriate tolerance. Model validation at boundary.
- GUI objects only on GUI thread. Background jobs work on immutable snapshots; use cancellation and revision tokens to discard stale results. No unbounded queues, busy waits, detached threads.
- No network in runtime or tests. Do not download/execute arbitrary scripts. Do not weaken security checks or tests to get green builds. Do not put personal samples or secrets in repo.
- Dependency versions pinned; validate license and target names before adopting. Follow existing style; keep commits/diffs scoped. Do not commit unless requested or repository workflow explicitly permits it.

## Validation
- Add unit/regression tests with each behavioral change. Use synthetic fixtures. Build relevant CMake presets and run CTest; for UI work exercise the actual UI when possible.
- Run lint/static analysis, sanitizer or benchmark when milestone requires. Never claim unrun tests passed; distinguish skipped, failed and passed, and report exact commands and environment.
- At end update STATUS.md with milestone state, changed modules, test evidence, unresolved risks, next task. If criteria not met, mark partial/blocked. Do not advance milestone just to finish.
