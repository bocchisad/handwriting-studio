# Release package checklist

The project source is licensed under GPL-3.0-or-later. The macOS app links Qt 6.12.0 dynamically and selects Qt's LGPL-3.0-only route for QtCore, QtGui, QtWidgets, QtDBus, and the bundled QtBase plug-ins.

## Build a source-complete macOS package

The source-complete preset requires a clean Git checkout and the official QtBase source archive. It verifies the Qt source archive's published SHA-256, includes the exact Handwriting Studio commit source, copies the full Qt `LICENSES/` directory and vendor SBOM to the DMG, and adds relinking instructions. The app bundle also carries the selected LGPL text, notices, SBOM, and relinking instructions in `Contents/Resources`.

```sh
export VCPKG_ROOT="$HOME/.cache/handwriting-studio/vcpkg"
export HW_QT_ROOT="$HOME/.cache/handwriting-studio/qt/6.12.0/macos"
export HW_QT_SOURCE_ARCHIVE="$HOME/.cache/handwriting-studio/qt/sources/6.12.0/qtbase-everywhere-src-6.12.0.tar.xz"
cmake --fresh --preset macos-distribution
cmake --build --preset macos-distribution --parallel 4
cmake -E rm -rf out/packages/macos-arm64-source/stage
cmake --install out/build/macos-distribution \
  --prefix out/packages/macos-arm64-source/stage
cpack --config out/build/macos-distribution/CPackConfig.cmake \
  -G DragNDrop -B out/packages/macos-arm64-source
hdiutil verify out/packages/macos-arm64-source/HandwritingStudio-0.1.0-macOS-arm64-source.dmg
```

Inspect the DMG and verify `Source/SHA256SUMS`, `Source/SOURCE-MATERIALS.md`, `Source/RELINKING.md`, `licenses/Qt/LICENSES/LGPL-3.0-only.txt`, the Qt vendor SBOM, and the app bundle before release.

The default `macos-package` preset is a local validation build. It includes the selected LGPL text, vendor SBOM, notices, and package SPDX record, while explicitly saying that corresponding source and the complete Qt third-party license-text set are not staged and that the package must not be distributed.

## Remaining platform release gate

Both package presets produce unsigned local artifacts. A macOS release still requires a valid Developer ID signing identity and a successful notarization/submission check. Do not publish the DMG until the package has been signed, notarized, and verified on a clean macOS account.
