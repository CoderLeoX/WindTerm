# Third-party dependency and source-provenance notices

This ledger distinguishes dependencies used by the current app build from upstream source retained elsewhere in the checkout. It is not legal advice or a conclusion that the root project has a selected license. Release packaging must inventory the exact binaries, plugins, transitive libraries, copyright notices, and source-offer obligations for each platform.

## Current app link dependencies

| Component | Version/source evidence | Build use and observed linkage | License evidence and unresolved items |
|---|---|---|---|
| Qt Core, Gui, Widgets | `CMakeLists.txt` requests Qt 5.15 and links `Qt5::Core`, `Qt5::Gui`, `Qt5::Widgets`. The host used for the recorded Linux build has Qt 5.15.19; the exact Qt runtime to ship is not pinned in this repository. | CMake links the imported Qt modules. The recorded Linux build uses the host Qt runtime; source/binaries are not vendored. Static/shared linkage and packaged modules must be confirmed from each release artifact. | Qt's module/deployment license options depend on the Qt release and distribution path (including commercial and applicable open-source terms). Preserve the selected distribution's notices and required source/relink information. Exact runtime build, plugins, bundled third-party components, and selected compliance path remain to be inventoried. |
| Qt SerialPort | App requires Qt 5.15 SerialPort. The local module source archive was `qtserialport-everywhere-src-5.15.2.tar.xz`; its local downloaded alias was `/tmp/windterm-re-tools/downloads/qtserialport-5.15.2.tar.xz`. Local SHA-256: `59c559d748417306bc1b2cf2315c1e63eed011ace38ad92946af71f23e2ef79d` (locally calculated, not a Qt-published checksum). | CMake links `Qt5::SerialPort`; the local Linux staging module was built from 5.15.2 source against host Qt 5.15.19 headers/runtime. This is not a cross-platform compatibility result or proof of the final package linkage mode. | Archive contains Qt license texts; Qt documentation lists applicable LGPL/GPL/commercial paths. Exact shipped module/runtime version and chosen distribution path remain open. Source archive: [Qt 5.15.2 SerialPort](https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtserialport-everywhere-src-5.15.2.tar.xz). |
| Qt Network | `CMakeLists.txt` requests Qt 5.15 and links `Qt5::Network`; exact runtime patch level not pinned. | `Qt5::Network`, dynamically linked for Raw TCP/Telnet sockets. No TLS is implemented by those transports. No Qt Network source or binary is vendored. | Qt Network is part of Qt 5.15; applicable module license options and obligations follow the selected Qt distribution. Exact deployed module/plugin/transitive inventory remains open. References: [Qt 5.15 Network](https://doc.qt.io/archives/qt-5.15/qtnetwork-index.html), [Qt 5.15 modules](https://doc.qt.io/archives/qt-5.15/qtmodules.html). |
| Upstream libssh, patched 0.12.2+ | Official archive: [libssh-0.12.2.tar.xz](https://www.libssh.org/files/0.12/libssh-0.12.2.tar.xz), with detached signature. The recorded local archive SHA-256 is `49560f677d96e3706a904ac2de1116e25f3680937d51e5c92198fcba4a1c1e9f`; the upstream release uses signature verification rather than publishing this SHA-256. | Required `ssh` shared target, dynamically linked. The app requires SFTP and the repository patch `third_party/patches/libssh-0.12.2-sftp-bounds.patch`. The patch limits one inbound SFTP packet to 8 MiB and adds bounded blocking-I/O APIs/deadlines. It does not set a total process memory limit. | The official source `COPYING` is LGPL 2.1. Distribution of the modified shared library requires preserving notices and satisfying the applicable source and relinking/replacement terms. The patched 0.12.2 source/build is outside the repository; it is **not true that no libssh source exists in this checkout**: a separate modified 0.9.5 tree is retained under `src/libssh`, but the app does not link it. The patch must be replayed against the exact upstream release and built for each target platform. This is not a legal determination. |
| OpenSSL / zlib (libssh build-time/transitive) | `docs/development/ssh-v1.md` records OpenSSL as the selected libssh crypto backend and says zlib is disabled for the documented minimal build. The app itself does not link OpenSSL directly. | OpenSSL runtime libraries may be transitive dependencies of the selected libssh build. The exact platform binary linkage and packaged version have not been inventoried in this candidate. zlib is optional and disabled in the documented build. | Record the exact OpenSSL distribution/version and its license/notices for each release; do not infer the shipped library from CMake configuration alone. |

## Source retained but not linked by the app

| Path | Version/origin evidence | License evidence | Status / unresolved items |
|---|---|---|---|
| `src/libssh/` | `src/libssh/CMakeLists.txt: project(libssh VERSION 0.9.5)`; [`src/README.md`](../../src/README.md) calls it a modified libssh 0.9.5 version and describes changes. | [`src/libssh/COPYING`](../../src/libssh/COPYING) contains LGPL 2.1. | Not referenced by the app's root CMake target. Do not confuse it with the dynamically linked, separately patched upstream 0.12.2 dependency. Per-file patch provenance and distribution policy should be reviewed before migrating or shipping this tree. |
| `src/Onigmo/` | [`src/Onigmo/oniguruma.h`](../../src/Onigmo/oniguruma.h) identifies 5.13.5; `src/Onigmo/README` describes Onigmo (Oniguruma-mod). | [`src/Onigmo/COPYING`](../../src/Onigmo/COPYING) includes Onigmo/Oniguruma BSD-style notices and Ruby BSD terms. | Not referenced by the app CMake target. Exact upstream commit/import date and any local modifications require per-file provenance review. |
| `src/Pty/` | [`src/README.md`](../../src/README.md) says the PTY component is based on ptyqt and that most code was rewritten. | [`src/Pty/ptyqt LICENSE`](../../src/Pty/ptyqt%20LICENSE) contains an MIT license notice for ptyqt. | Not referenced by the app CMake target. The license file alone does not prove every current PTY file's provenance, copyright, or the scope of rewritten portions; trace files and authorship before reuse/distribution. |
| `src/LICENSE` and other retained `src/` modules | [`src/README.md`](../../src/README.md) says released public source except third-party code is Apache-2.0; `src/LICENSE` contains Apache-2.0 text. | Apache-2.0 text is present only under `src/`. | This evidence is not a root license grant and does not settle whether each file qualifies as released source or third-party material. Do not copy or relabel it as root `LICENSE` without per-file scope review. |

## Generated Unicode data

`app/Unicode13EastAsianWidth.h` contains merged W/F code point ranges plus the Unicode 13.0 file's default-W unassigned CJK ranges, from [EastAsianWidth.txt](https://www.unicode.org/Public/13.0.0/ucd/EastAsianWidth.txt). `app/Unicode13GeneralCategoryMark.h` contains merged Mn/Mc/Me ranges generated from [UnicodeData.txt](https://www.unicode.org/Public/13.0.0/ucd/UnicodeData.txt); the recorded upstream mirror blob is `e22f967bbab8f2477a43533a334e21ebc0728eda`. The complete UCD files are not included. Generation method details remain in [terminal-emulation-v1.md](../reverse-engineering/terminal-emulation-v1.md).

Copyright © 2020 Unicode, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy of data files and any associated documentation (the “Data Files”) to deal in the Data Files without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, and/or sell copies of the Data Files, and to permit persons to whom the Data Files are furnished to do so, provided that either (a) this copyright and permission notice appear with all copies of the Data Files, or (b) this copyright and permission notice appear in associated Documentation.

The Data Files are provided “AS IS”, without warranty of any kind, express or implied. The full Unicode License v3 applies: https://www.unicode.org/license.txt

## Qt and libssh references

- [Qt SerialPort module and license information](https://doc.qt.io/qt-6.12/qtserialport-index.html)
- [Official Qt SerialPort 5.15.2 source archive](https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtserialport-everywhere-src-5.15.2.tar.xz)
- [Qt Network 5.15 documentation](https://doc.qt.io/archives/qt-5.15/qtnetwork-index.html)
- [libssh release archive/signing keys](https://www.libssh.org/get-it/)
- [LGPL 2.1 text](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html)

## Release checklist still required

1. Pin the exact Qt and libssh source/runtime builds per OS/architecture and generate an SBOM from the shipped artifacts, including Qt plugins and transitive libraries.
2. Choose a root license only after confirming the rights and provenance of every file included in the intended release.
3. Include matching LGPL source, local patches, notices, and replacement/relink instructions where required by the chosen distribution.
4. Treat screenshots, icons, product marks, and other images as separate assets with separate provenance and permission records; source-code license statements are not evidence of image/trademark rights.
