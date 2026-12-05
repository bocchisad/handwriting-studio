# Handwriting Studio

[![CI workflow](https://img.shields.io/badge/CI-GitHub%20Actions-2088FF.svg?style=for-the-badge&logo=githubactions&logoColor=white)](https://github.com/bocchisad/handwriting-studio/actions)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C.svg?style=for-the-badge&logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/23)
[![Qt 6.12 Widgets](https://img.shields.io/badge/Qt-6.12%20Widgets-41CD52.svg?style=for-the-badge&logo=qt&logoColor=white)](https://www.qt.io/)
[![CMake 3.28+](https://img.shields.io/badge/CMake-3.28%2B-064F8C.svg?style=for-the-badge&logo=cmake&logoColor=white)](https://cmake.org/)
[![Ninja](https://img.shields.io/badge/Build-Ninja-FF6C37.svg?style=for-the-badge&logo=ninja&logoColor=white)](https://ninja-build.org/)
[![License GPL-3.0-or-later](https://img.shields.io/badge/License-GPL--3.0--or--later-6f42c1.svg?style=for-the-badge)](LICENSE)

Handwriting Studio is a native desktop application for creating vector handwriting profiles and composing expressive, editable documents from glyph artwork. It combines a C++23 typesetting engine with a Qt 6 Widgets editor; profiles and projects can be used locally without a runtime network service.

The app generates original digital artwork from SVG glyphs and user-authored variants. It keeps a visible disclosure that output is digitally generated and does not identify handwriting, verify authorship, or reproduce signatures.

## Features

- Build and edit glyph profiles from constrained SVG paths, with variants, metrics, and coverage diagnostics.
- Generate repeatable multi-page layouts from UTF-8 text using an explicit seed, contextual variants, ligatures, and bounded style controls.
- Adjust page size, margins, spacing, background, and color; preview and edit glyph placement on the page.
- Save self-contained `.hwproject` documents with the resolved profile and frozen scene, then reopen them offline.
- Export vector SVG pages and multi-page PDF, or raster PNG pages with configurable resolution.
- Create printable `.hwtemplate` sheets and optionally import reviewed scans in scan-enabled builds; this is not OCR.
- Use `hwcli` to validate profiles and generate scenes; GUI-enabled builds also provide document export commands.

## Scope

Text layout currently supports left-to-right Latin, Cyrillic, digits, and punctuation covered by the selected profile. Full right-to-left layout and complex Unicode shaping are not implemented. Scanned-template import requires review and does not recognize text or authorship.

## Quick example

After building the core preset, validate the sample profile or generate a scene as JSON:

```sh
out/build/dev/hwcli validate-profile examples/profile

out/build/dev/hwcli generate examples/synthetic-generation-profile \
  --text "hello, world!" --seed 42
```

## Build and documentation

The project uses C++23, CMake, Ninja, and manifest-mode vcpkg. Qt 6.12.0 is required for the desktop application; OpenCV is optional for scan import. See the [build guide](docs/BUILD.md) for toolchain setup and presets.

- [User guide](docs/USER_GUIDE.md)
- [Architecture](ARCHITECTURE.md)
- [Product specification](SPEC.md)
- [Formats and file limits](docs/FORMATS.md)
- [Engine and typography](docs/ENGINE.md)
- [UI overview](docs/UI.md)
- [Development status and verification](STATUS.md)

Core CI builds and tests on Ubuntu 24.04, macOS 15, and Windows 2025. Sanitizer and scan-import jobs run on Ubuntu. The desktop suite and unsigned macOS arm64 package have been validated locally; the project does not yet claim desktop-package support on every CI platform.

## На русском

Handwriting Studio — нативное настольное приложение на C++23 и Qt 6 для создания векторных профилей почерка и художественной компоновки текста из SVG-символов. Одинаковый seed даёт повторяемые варианты; движок также поддерживает контекстные формы и авторские лигатуры. Документы можно редактировать, сохранять автономно и экспортировать в SVG, PDF и PNG.

Профили и проекты работают локально. Сканирование шаблонов доступно в специальной сборке и требует ручной проверки импорта; распознавания текста и автора нет. Экспорт явно помечает цифровое происхождение композиции.

См. [руководство пользователя](docs/USER_GUIDE.md), [сборку](docs/BUILD.md) и [форматы файлов](docs/FORMATS.md).

## License

Handwriting Studio is licensed under [GNU GPL v3 or any later version](LICENSE). Qt and other bundled dependencies have separate license terms. The local macOS package is a validation artifact and is not cleared for distribution while the shipped Qt modules and packaging requirements remain under review.
