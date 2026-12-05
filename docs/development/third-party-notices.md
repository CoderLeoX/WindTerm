# Third-party dependency and source-provenance notices

This ledger distinguishes dependencies used by the current app build from upstream source retained elsewhere in the checkout. It is not legal advice or a conclusion that the root project has a selected license. Release packaging must inventory the exact binaries, plugins, transitive libraries, copyright notices, and source-offer obligations for each platform.

## Current app link dependencies

| Component | Version/source evidence | Build use and observed linkage | License evidence and unresolved items |
|---|---|---|---|
| Qt Core, Gui, Widgets | `CMakeLists.txt` requests Qt 5.15 and links `Qt5::Core`, `Qt5::Gui`, `Qt5::Widgets`. The host used for the recorded Linux build has Qt 5.15.19; the exact Qt runtime to ship is not pinned in this repository. | CMake links the imported Qt modules. The recorded Linux build uses the host Qt runtime; source/binaries are not vendored. Static/shared linkage and packaged modules must be confirmed from each release artifact. | Qt's module/deployment license options depend on the Qt release and distribution path (including commercial and applicable open-source terms). Preserve the selected distribution's notices and required source/relink information. Exact runtime build, plugins, bundled third-party components, and selected compliance path remain to be inventoried. |
| Qt SerialPort | App requires Qt 5.15 SerialPort. The local module source archive was `qtserialport-everywhere-src-5.15.2.tar.xz`; its local downloaded alias was `/tmp/windterm-re-tools/downloads/qtserialport-5.15.2.tar.xz`. Local SHA-256: `59c559d748417306bc1b2cf2315c1e63eed011ace38ad92946af71f23e2ef79d` (locally calculated, not a Qt-published checksum). | CMake links `Qt5::SerialPort`; the local Linux staging module was built from 5.15.2 source against host Qt 5.15.19 headers/runtime. This is not a cross-platform compatibility result or proof of the final package linkage mode. | Archive contains Qt license texts; Qt documentation lists applicable LGPL/GPL/commercial paths. Exact shipped module/runtime version and chosen distribution path remain open. Source archive: [Qt 5.15.2 SerialPort](https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtserialport-everywhere-src-5.15.2.tar.xz). |
| Qt Network | `CMakeLists.txt` requests Qt 5.15 and links `Qt5::Network`; exact runtime patch level not pinned. | `Qt5::Network`, dynamically linked for Raw TCP/Telnet sockets. No TLS is implemented by those transports. No Qt Network source or binary is vendored. | Qt Network is part of Qt 5.15; applicable module license options and obligations follow the selected Qt distribution. Exact deployed module/plugin/transitive inventory remains open. References: [Qt 5.15 Network](https://doc.qt.io/archives/qt-5.15/qtnetwork-index.html), [Qt 5.15 modules](https://doc.qt.io/archives/qt-5.15/qtmodules.html). |
| Upstream libssh, patched 0.12.2+ | Official archive: [libssh-0.12.2.tar.xz](https://www.libssh.org/files/0.12/libssh-0.12.2.tar.xz), with detached signature. The recorded local archive SHA-256 is `49560f677d96e3706a904ac2de1116e25f3680937d51e5c92198fcba4a1c1e9f`; the upstream release uses signature verification rather than publishing this SHA-256. | Required `ssh` shared target, dynamically linked. The app requires SFTP and the repository patch `third_party/patches/libssh-0.12.2-sftp-bounds.patch` (557 lines; SHA-256 `f7d6c8920e2eed9b7a9f9b5f50049826ffdbb97d82ee9198e00ce48570347817`). It caps one inbound SFTP packet at 8 MiB, adds bounded blocking-request deadlines and channel writes, and adds `sftp_rename_no_replace`, `sftp_rename_replace`, and the no-network `sftp_file_release_local` API. SFTP Transfer v1 uses blocking file read/write, not libssh AIO. The packet cap is not a total process memory limit. The zero-context patch is replayed with `git apply --unidiff-zero`; the app CMake compile/link gate and project API vector check the new APIs. | The official source `COPYING` is LGPL 2.1. Distribution of the modified shared library requires preserving notices and satisfying the applicable source and relinking/replacement terms. The patched 0.12.2 source/build is outside the repository; it is **not true that no libssh source exists in this checkout**: a separate modified 0.9.5 tree is retained under `src/libssh`, but the app does not link it. The patch must be replayed against the exact upstream release and built for each target platform. This is not a legal determination. |
| OpenSSL / zlib (libssh build-time/transitive) | `docs/development/ssh-v1.md` records OpenSSL as the selected libssh crypto backend and says zlib is disabled for the documented minimal build. The app itself does not link OpenSSL directly. | OpenSSL runtime libraries may be transitive dependencies of the selected libssh build. The exact platform binary linkage and packaged version have not been inventoried in this candidate. zlib is optional and disabled in the documented build. | Record the exact OpenSSL distribution/version and its license/notices for each release; do not infer the shipped library from CMake configuration alone. |

## Source retained but not linked by the app

These paths are present in the public-source checkout but are not dependencies
of the current app target. Paths, headers and license texts are evidence of
what is present; they do not establish authorship, complete per-file license
scope, or permission to redistribute the whole checkout.

| Path(s) | Observable source/license evidence | Scope and unresolved points |
|---|---|---|
| [`src/libssh/`](../../src/libssh/), [`src/libssh/COPYING`](../../src/libssh/COPYING), [`src/libssh/BSD`](../../src/libssh/BSD) | `src/libssh/CMakeLists.txt` declares libssh 0.9.5; [`src/README.md`](../../src/README.md) describes local changes. `COPYING` carries LGPL 2.1 text. `BSD` contains BSD 2-clause text and Markus Friedl attribution. | The repository app CMake does not build/link this tree. `BSD` does not itself map covered source files; exact file-level applicability, local patch provenance and distribution policy remain unverified. The app instead requires the separate, patched upstream 0.12.2+ shared library described above. |
| [`src/libssh/cmake/Modules/COPYING-CMAKE-SCRIPTS`](../../src/libssh/cmake/Modules/COPYING-CMAKE-SCRIPTS) and `src/libssh/cmake/Modules/*.cmake` | The standalone notice contains a 3-clause BSD-style text. Several module headers name authors and refer to BSD terms or `Copyright.txt`. | The notice file does not name its author. Its exact file mapping and any overlapping `Copyright.txt` obligations require a file-by-file review; do not assume it covers every CMake module. |
| [`src/libssh/doc/that_style/`](../../src/libssh/doc/that_style/) | The directory contains [`LICENSE`](../../src/libssh/doc/that_style/LICENSE) (MIT, Jan-Lukas Wynen, 2017) and a README describing a Doxygen theme. | Retained theme assets include `img/doc.svg`, `folderclosed.svg`, `folderopen.svg`, `mag_glass.svg`, `nav_edge_inter.svg`, `nav_edge_left.svg`, `nav_edge_right.svg`, `splitbar_handle.svg`, `sync_off.png`, and `sync_on.png`. The directory license is evidence associated with the theme, but provenance/permission for each image has not been independently verified. These are not the upstream promotional images deleted from the repository root. |
| [`src/Onigmo/`](../../src/Onigmo/) | `src/Onigmo/oniguruma.h` identifies 5.13.5; `README` describes Onigmo (Oniguruma-mod); [`COPYING`](../../src/Onigmo/COPYING) contains BSD-style and Ruby notices. | Not linked by the app target. Exact upstream revision/import date and modifications remain unverified. |
| [`src/Pty/`](../../src/Pty/) | Eight source/header files are tracked: `ConPty.cpp/.h`, `Pty.cpp/.h`, `UnixPty.cpp/.h`, and `WinPty.cpp/.h`. Each currently begins with a 2020 WindTerm copyright and Apache 2.0 header. [`ptyqt LICENSE`](../../src/Pty/ptyqt%20LICENSE) contains MIT text with Vitaly Petrov, 2019. [`src/README.md`](../../src/README.md) says this component is based on ptyqt and that almost all code was rewritten. | The README and directory license do not identify which code was retained, rewritten, or derived. Do not conclude that one notice cleanly covers every line or that the ptyqt license covers all eight files. Per-file origin and license-scope review is still required before reuse or distribution. The app uses its separately written Local Shell implementation, not these files. |
| [`benchmark/urandom_test.sh`](../../benchmark/urandom_test.sh) | The script has no author or license header. Its visible behavior creates benchmark data from `/dev/urandom` and reads it with `dd`; it was not run during this audit. | Origin and redistribution basis are unknown. Do not run or redistribute it until its source and permission are established. |
| [`src/LICENSE`](../../src/LICENSE) and remaining `src/` files | [`src/README.md`](../../src/README.md) says released public source except third-party code is Apache-2.0; Apache 2.0 text is stored at `src/LICENSE`. | This statement and file stay under `src/`; neither is a root license grant. Which remaining files are within the stated public-source scope versus third-party material has not been exhaustively mapped. |

## Generated Unicode 13.0.0 data

The application contains two condensed tables derived from the Unicode 13.0.0
UCD: [`Unicode13EastAsianWidth.h`](../../app/Unicode13EastAsianWidth.h) and
[`Unicode13GeneralCategoryMark.h`](../../app/Unicode13GeneralCategoryMark.h).
The source URLs are the versioned official files [EastAsianWidth.txt](https://www.unicode.org/Public/13.0.0/ucd/EastAsianWidth.txt)
and [UnicodeData.txt](https://www.unicode.org/Public/13.0.0/ucd/UnicodeData.txt).
The first table selects W/F records, includes the file's documented default-W
unassigned CJK ranges, then sorts and merges ranges. The second selects
General_Category Mn, Mc and Me records (including UnicodeData First/Last
ranges), then merges adjacent code points. These steps are described in the
generated headers; no generator script or complete source UCD file is tracked.

Current generated-artifact SHA-256 values:

- `app/Unicode13EastAsianWidth.h`: `b7af5e3cf284281a95186b0a855701ad6a672337331683502752b78130c47373`
- `app/Unicode13GeneralCategoryMark.h`: `e51b0118e6e00c7ad067880a069cb57ae0f917b39dfe51538860435d51616b09`

The UnicodeData mirror identifier previously recorded as
`e22f967bbab8f2477a43533a334e21ebc0728eda` is a Git blob SHA-1, not a UCD
file SHA-256. Version-pinned input files fetched from the official URLs during
this audit have locally calculated SHA-256 values: EastAsianWidth.txt
`4f822ec7a9ebbb3138ad29bade8b9688d25b39c7a3c0b7431f01e7229e4fcb6e` and
UnicodeData.txt `bdbffbbfc8ad4d3a6d01b5891510458f3d36f7170422af4ea2bed3211a73e8bb`.
These are not Unicode-published checksums. The exact data release is 13.0.0;
generated-table hashes do not substitute for source-file hashes, and a
byte-for-byte regeneration check remains open because the generator script
is not tracked.

Copyright © 2020 Unicode, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy of data files and any associated documentation (the “Data Files”) to deal in the Data Files without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, and/or sell copies of the Data Files, and to permit persons to whom the Data Files are furnished to do so, provided that either (a) this copyright and permission notice appear with all copies of the Data Files, or (b) this copyright and permission notice appear in associated Documentation.

The Data Files are provided “AS IS”, without warranty of any kind, express or implied. The full Unicode License v3 applies: https://www.unicode.org/license.txt

## Repository patch to upstream libssh 0.12.2

[`third_party/patches/libssh-0.12.2-sftp-bounds.patch`](../../third_party/patches/libssh-0.12.2-sftp-bounds.patch)
is a 557-line, zero-context local patch. Its current SHA-256 is
`f7d6c8920e2eed9b7a9f9b5f50049826ffdbb97d82ee9198e00ce48570347817`. The
replay instructions pin the official 0.12.2 archive URL and record the local
archive SHA-256/signature-verification procedure in this file and
[`ssh-v1.md`](ssh-v1.md); the exact archive bytes remain outside the checkout.
The patch changes upstream libssh source and adds exported APIs. The upstream
archive's `COPYING` is LGPL 2.1. The patch does not carry a separate explicit
license grant for the patch itself; its redistribution status is unknown until
the root project/file-level rights decision is complete. Do not infer that
`src/LICENSE` licenses this patch.

## Provenance boundary

The path-level audit and evidence classifications are in
[`source-provenance-ledger.md`](source-provenance-ledger.md). No root project
license is selected here. The application has not undergone a similarity scan
or file-by-file line comparison against WindTerm; this notice does not claim
that such an audit proves clean-room authorship. Commit/author history is not
treated as proof of source independence.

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
