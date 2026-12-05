# Rebuilding and relinking the macOS application

The macOS source-complete package contains the exact Handwriting Studio source archive and the QtBase 6.12.0 source archive used for the bundled runtime. The Qt frameworks and plug-ins are dynamically linked. These steps describe how to build a modified Qt 6.12.0 and relink the application with it.

## Verify and unpack the sources

From the package's `Source` directory:

```sh
shasum -a 256 -c SHA256SUMS
tar -xzf HandwritingStudio-0.1.0-source.tar.gz
tar -xf qtbase-everywhere-src-6.12.0.tar.xz
```

The matching Qt license texts are in `../licenses/Qt/LICENSES/`. The vendor Qt SBOM is in `../licenses/Qt/qtbase-6.12.0.spdx.json`.

## Build a compatible Qt

Use an arm64 macOS machine with the Xcode command-line tools, CMake 3.28 or newer, Ninja, Python 3, and the Qt source requirements documented by Qt. Build a modified copy of Qt 6.12.0 and install it to a new prefix:

```sh
mkdir qt-build
cd qt-build
../qtbase-everywhere-src-6.12.0/configure \
  -prefix "$PWD/qt-install" \
  -release \
  -nomake tests \
  -nomake examples
cmake --build . --parallel 4
cmake --install .
```

Keep the public Qt module interfaces used by the application compatible. The modified build should provide QtCore, QtGui, QtWidgets, QtDBus, and the Cocoa, offscreen, macOS style, GIF, ICO, and JPEG plug-ins.

## Rebuild the application bundle

Install the project's pinned vcpkg baseline as described in [BUILD.md](BUILD.md), then configure against the replacement Qt prefix:

```sh
cd HandwritingStudio-0.1.0
export VCPKG_ROOT="$HOME/.cache/handwriting-studio/vcpkg"
export HW_QT_ROOT="/absolute/path/to/qt-build/qt-install"
cmake --fresh --preset macos-package
cmake --build --preset macos-package --parallel 4
cmake --install out/build/macos-package --prefix out/relinked/stage
```

The resulting app bundle uses the Qt frameworks and plug-ins from `HW_QT_ROOT`. It is an unsigned local build. A modified bundle may need a local ad-hoc signature before macOS will launch it; ad-hoc signing does not provide Developer ID signing or notarization.

The CMake package step expects an SPDX SBOM in the Qt prefix at `sbom/qtbase-6.12.0.spdx.json`. Keep the modified Qt source, its build configuration, and its license changes with the relinked build so recipients can identify what changed.
