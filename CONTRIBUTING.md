# Contributing

Thanks for helping improve Handwriting Studio. Before starting a larger change, check the open issues and discuss its scope in a GitHub issue so work does not overlap.

## Build and test

The project uses C++23, CMake 3.28 or newer, Ninja, and manifest-mode vcpkg pinned by the repository. See [docs/BUILD.md](docs/BUILD.md) for toolchain setup and platform notes.

For the Qt-free core:

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev --output-on-failure
```

For the desktop application, set HW_QT_ROOT to a Qt 6.12.0 prefix and use gui-dev. The optional scan-import presets require OpenCV 4.14.0 and are documented in the build guide.

## Change guidelines

- Keep the engine, geometry, Unicode, and document use cases independent of Qt.
- Preserve the validated SVG subset and strict file-format boundaries described in [docs/FORMATS.md](docs/FORMATS.md).
- Keep generation deterministic for the same profile, settings, and seed.
- Update user or technical documentation when behavior, formats, or build steps change.
- Add focused tests for changed behavior and run the relevant CTest preset before opening a pull request.
- Do not include private handwriting samples, personal documents, build output, or generated package artifacts.
- Use .clang-format for C++ formatting and keep changes focused on the stated purpose.

## Pull requests

Describe the user-facing change, implementation area, and verification commands. Note platform-specific behavior and any checks that could not be run. Include screenshots for visible UI changes when practical, and do not claim platform support based only on shared source code.

Handwriting Studio is distributed under [GPL-3.0-or-later](LICENSE). Review that license and the third-party terms before contributing.
