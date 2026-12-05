# ADR 0010: Release hardening and explicit project backups

**Status:** Accepted for M9 implementation; publication remains blocked on Developer ID signing and notarization.

## Context

The accepted M8 project writer already stages and atomically replaces one `.hwproject` file. Explicit Save and Save As did not retain the prior version, while recovery autosave intentionally writes a separate application-data file. M9 also requires parser fuzzing, a local dependency inventory, measured release performance, and one locally verifiable desktop package without making unverified platform or licensing claims.

## Decision

- Keep the SVG and scene JSON fuzz targets optional and Qt-free. Use Clang libFuzzer with ASan/UBSan and synthetic seed corpora. CMake probes the full compiler/runtime combination; on AppleClang installations without the fuzzer archive, it may link a discovered Homebrew libFuzzer archive while keeping ASan/UBSan in the AppleClang runtime.
- Add bounded regular-file reads and atomic byte writes/replacement at the `hw::io` boundary. Keep the policy to create a backup in the application project store.
- For a replacement save, validate both destinations and bound/read the exact current archive and any existing backup. Atomically stage the old project bytes first, then serialize the new project to a private same-volume staging directory. Before publication, verify neither named path changed while preparation ran. Publish `.hwproject.bak`, then the new project. If project publication fails, restore the previous backup atomically; retain the staging directory and report its location if restoration itself fails. A first save does not touch a sidecar.
- Call `save_project_with_backup` only from explicit named Save/Save As actions. Keep recovery autosave on `save_project`.
- At M9 implementation time, generate package notices and SPDX from local installed package metadata, leaving app/Qt license fields unresolved until selection. The owner later selected GPL-3.0-or-later for the application; the Qt LGPL route and source-complete packaging are decided in ADR 0012.
- Keep developer sample profiles beside the executable for existing development workflows, but install package samples under `Contents/Resources/profiles`; the app selects the adjacent directory when present and otherwise resolves the bundle resource directory. This keeps non-code SVG/JSON data out of `Contents/MacOS`.
- Build and smoke only the local macOS arm64 `.app`/DMG. Do not add Developer ID signing, notarization, upload, or distribution; use CI for core test coverage on available runners without claiming unrun hosted results. The linker gives the executable an ad-hoc signature; the outer bundle has no resource seal.
- Use Qt 6.12's CMake deployment helper to discover and stage the app's frameworks and plugins. Qt's macOS deployment API does not support `INCLUDE_PLUGINS`, so install the SDK's offscreen platform plugin explicitly. `macdeployqt -no-codesign` rewrites load commands inside Qt's Developer ID-signed binaries and leaves invalid signatures; its default repair would add ad-hoc signatures. Instead, build the app with `@executable_path/../Frameworks` in its linked runpath, then restore the exact SDK framework/plugin files and original app executable after the deployment helper runs. Keep Qt vendor signatures intact and verify the runtime paths with `otool` and an isolated offscreen launch. No new identity-based signing or notarization step is added.

## Alternatives considered

- Replace the project first, then copy it to `.bak`: rejected because a backup failure would be reported after destroying the prior named version.
- Publish `.bak` before serializing the replacement: rejected because a serialization failure would overwrite an existing backup unnecessarily.
- Copy to `.bak` in place: rejected because a partial copy could corrupt the only backup.
- Use Qt `QSaveFile` for project backups: rejected because the project-store and archive layers must remain Qt-free.
- Handwrite license declarations or infer licenses from package names: rejected because the installed SPDX fragments provide the authoritative local dependency record, and application/Qt terms are unresolved.
- Publish multi-platform desktop packages now: rejected because only local macOS arm64 packaging can be built and smoke-tested in this environment.
- Rely on `INCLUDE_PLUGINS qoffscreen` in the Qt CMake deployment helper on macOS: rejected because Qt documents that keyword for Windows and Linux only, and the installed 6.12 helper did not deploy the plugin. The explicit plugin install plus SDK-binary restoration is covered by package signature checks and the isolated startup smoke.
- Let `macdeployqt` rewrite Qt's signed binaries and then request its default ad-hoc signatures: rejected because Task 5 requires a local package without a signing step. Preserve the Qt SDK-signed binaries and use the executable's link-time bundle-relative rpath instead; the cost is dependence on Qt's SDK framework layout, caught by configure/install checks and isolated runtime validation.
- Put bundled profiles in `Contents/MacOS` with the executable: rejected because these SVG/JSON files are data resources and the code-signing layout treats files in this directory as code; the bundle verifier reported an unsigned code object. `Contents/Resources/profiles` is the platform-standard data location and is covered by a tested runtime fallback.

## Consequences and limits

The previous project is bounded by the configured compressed archive limit and copied byte-for-byte. Preparation failures leave the named project and existing `.bak` unchanged. The two final renames cannot form one filesystem transaction; if publishing the new project fails after the new `.bak` is published, the previous sidecar is restored from the staged rollback copy. A catastrophic rollback failure retains the staged old bytes and reports their path for manual recovery. Recovery snapshots do not create or replace `.bak`.

The fuzzer preset needs a Clang toolchain that can link libFuzzer. On the verified AppleClang host, the Homebrew LLVM runtime supplied libFuzzer while AppleClang supplied sanitizers; using that Homebrew compiler's sanitizer runtime directly was incompatible with the installed macOS SDK/runtime and is not the configured path.

The package's offscreen plugin is copied from the selected Qt 6.12 SDK because Qt's macOS deploy helper does not honor `INCLUDE_PLUGINS`. The helper changes load commands and invalidates Qt's vendor signatures when `-no-codesign` is set, so the package restores original Qt SDK frameworks/plugins and the app executable built with its final bundle runpath. All 10 nested Qt framework/plugin signatures verify, and all 15 bundled Mach-O files have no source-tree or Qt SDK dependency paths. The app executable carries Xcode's ad-hoc linker signature; the outer bundle has no sealed resources, so `codesign --verify --deep --strict` reports `code has no resources but signature indicates they must be present`. LaunchServices started the copied bundle in the smoke run, but this session could not confirm a clean quit or inspect app data after shutdown. The artifact is not Developer ID signed or notarized and is not approved for distribution.

## Validation

Project-store tests cover first save, successful overwrite, replacement of an older sidecar, backup-path failure, project staging failure preserving primary and prior backup bytes, and symlink rejection. A Qt widget test exercises Save As, named overwrite, and recovery autosave. Exact commands and outcomes are tracked in the M9 plan and `STATUS.md` after final acceptance.
