# ADR 0012: Qt LGPL route and source-complete package

- Status: accepted for macOS package engineering; signing/notarization remains blocked
- Date: 2026-12-05

## Context

The M9 local macOS DMG bundles Qt 6.12.0 Core, Gui, Widgets, and DBus frameworks plus the Cocoa, offscreen, macOS style, GIF, ICO, and JPEG plug-ins. The libraries are dynamically linked, but the original local package included neither a Qt source copy nor Qt's SPDX SBOM and license texts. The application source is GPL-3.0-or-later.

## Decision

- Keep the application license as GPL-3.0-or-later with copyright `Copyright (C) 2026 bocchisad`.
- Select Qt's LGPL-3.0-only route for the distributed Qt modules. The Qt 6.12 documentation lists LGPLv3 or GPLv2 options for the QtBase modules used here; the application uses dynamic Qt frameworks so users can replace compatible libraries.
- Keep the existing `macos-package` preset as a local validation package. Its notices and SPDX metadata must say that it lacks corresponding source and is not for distribution.
- Add `macos-distribution`, which requires a clean Git revision and the Qt 6.12.0 QtBase source archive with the official SHA-256. It stages application source for the exact commit, QtBase source, the Qt SDK SBOM, all top-level Qt `LICENSES/` texts, checksums, and relinking instructions into the DMG. The app Resources also contain the Qt LGPL text, notices, SBOM, and relinking instructions for in-app access.
- Preserve third-party license data from the installed vcpkg package metadata and Qt's vendor SBOM. Unknown vcpkg license fields remain `NOASSERTION`.
- Do not label either package as ready for public macOS distribution until a Developer ID identity is available, signing succeeds, notarization succeeds, and the final DMG is verified.

## Consequences

- The source-complete package is approximately 50 MB larger because it includes the QtBase 6.12.0 source archive.
- Release source staging fails if the checkout is dirty, the source revision changes, the Qt archive name/hash differs, or the archive lacks Qt's LGPLv3 license text.
- The local machine currently has zero valid code-signing identities. Signing and notarization therefore remain external release blockers; no credentials are embedded or requested by the build.
- The source bundle and license materials improve technical compliance evidence, but they do not replace a complete review of the exact files included in a future release.

## References

- [Qt 6.12 licensing](https://doc.qt.io/qt-6.12/licensing.html)
- [Qt Core 6.12 licenses](https://doc.qt.io/qt-6.12/qtcore-index.html)
- [Qt GUI 6.12 licenses](https://doc.qt.io/qt-6.12/qtgui-index.html)
- [Qt Widgets 6.12 licenses](https://doc.qt.io/qt-6.12/qtwidgets-index.html)
- [Qt D-Bus 6.12 licenses](https://doc.qt.io/qt-6.12/qtdbus-index.html)
- [Qt Image Formats 6.12 licenses](https://doc.qt.io/qt-6.12/qtimageformats-index.html)
- [Qt LGPL/GPL obligations](https://www.qt.io/development/open-source-lgpl-obligations)
- [QtBase 6.12.0 source archive](https://download.qt.io/archive/qt/6.12/6.12.0/submodules/qtbase-everywhere-src-6.12.0.tar.xz)
