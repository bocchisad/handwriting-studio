# Third-party notices

Generated (UTC): `2026-12-04T12:00:00Z`

## Project components

- **Handwriting Studio 0.1.0** — License: `GPL-3.0-or-later`; Copyright: `Copyright (C) 2026 bocchisad`; see the root `LICENSE` file.
- **Qt 6.12.0** — selected license: `LGPL-3.0-only` for dynamically linked QtCore, QtGui, QtWidgets, QtDBus, and the bundled Cocoa, offscreen, macOS style, GIF, ICO, and JPEG plugins. Qt's published module pages offer LGPLv3 or GPLv2 for these modules.
  - Qt's SDK SBOM is included at `licenses/Qt/qtbase-6.12.0.spdx.json`; it lists bundled QtBase components, third-party attributions, and license declarations.
  - The complete Qt third-party license-text set and corresponding source are not staged in this local validation package.
- This package is not for distribution.

## Installed vcpkg packages

This inventory includes every installed package recorded for the selected vcpkg triplet. It is a package-tree inventory, not a linker-derived runtime dependency trace.

### gtest 1.18.0

- Concluded license: `BSD-3-Clause`
- Declared license: `NOASSERTION`
- SPDX metadata source: `share/gtest/vcpkg.spdx.json`
- Installed copyright file: `licenses/SPDXRef-gtest-187b82d7dfc8/copyright`

### libzip 1.11.4

- Concluded license: `BSD-3-Clause`
- Declared license: `NOASSERTION`
- SPDX metadata source: `share/libzip/vcpkg.spdx.json`
- Installed copyright file: `licenses/SPDXRef-libzip-685e81cf41b7/copyright`

### nlohmann-json 3.12.0

- Concluded license: `MIT`
- Declared license: `NOASSERTION`
- SPDX metadata source: `share/nlohmann-json/vcpkg.spdx.json`
- Installed copyright file: `licenses/SPDXRef-nlohmann-json-07e59b0753f2/copyright`

### openssl 3.5.10

- Concluded license: `Apache-2.0`
- Declared license: `NOASSERTION`
- SPDX metadata source: `share/openssl/vcpkg.spdx.json`
- Installed copyright file: `licenses/SPDXRef-openssl-f600ee9a000e/copyright`

### pugixml 1.16

- Concluded license: `MIT`
- Declared license: `NOASSERTION`
- SPDX metadata source: `share/pugixml/vcpkg.spdx.json`
- Installed copyright file: `licenses/SPDXRef-pugixml-223f4191cb14/copyright`

### utf8proc 2.12.0

- Concluded license: `MIT`
- Declared license: `NOASSERTION`
- SPDX metadata source: `share/utf8proc/vcpkg.spdx.json`
- Installed copyright file: `licenses/SPDXRef-utf8proc-ad32c9efe7cc/copyright`

### zlib 1.4

- Concluded license: `Zlib`
- Declared license: `NOASSERTION`
- SPDX metadata source: `share/zlib/vcpkg.spdx.json`
- Installed copyright file: `licenses/SPDXRef-zlib-fef9290bd013/copyright`

## Generation and scope

Package records are copied from the installed port records in each local `share/<port>/vcpkg.spdx.json` file. Unknown license data remains `NOASSERTION`; this tool does not infer a license from a package name.
The document timestamp uses `SOURCE_DATE_EPOCH` when set; otherwise it records the UTC generation time. The SPDX namespace and package identifiers are content-derived and stable for the same inputs and timestamp.
