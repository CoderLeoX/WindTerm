# Source provenance ledger

This is an evidence ledger for the current checkout, not a legal opinion or a
project-wide license grant. It separates directly observed repository facts
from claims made by retained upstream documentation and from unresolved
questions. The root license remains deferred. Nothing here expands the scope
of [`src/LICENSE`](../../src/LICENSE).

## Evidence rules

- **Observed** means a path, file header, license text, build reference, or
  generated-data comment was inspected in this checkout.
- **Upstream statement** means the repository's retained README or component
  documentation makes the claim; it is not an independent provenance proof.
- **Unknown** means the checkout does not establish source ancestry, exact
  license scope, authorship, or redistribution permission.
- Git authorship and commit history are not treated as evidence that code was
  independently authored. No similarity scan or line-by-line comparison of
  the application against WindTerm source was performed, so this ledger does
  not claim to prove clean-room authorship.

## Application build dependencies

The root [`CMakeLists.txt`](../../CMakeLists.txt) links Qt Core, Gui, Widgets,
SerialPort, Network and a dynamically linked libssh target. Qt and libssh
runtime versions, plugins, and transitive libraries must still be inventoried
from each release artifact; a CMake link declaration alone does not prove a
specific final package. Version and license evidence is summarized in
[`third-party-notices.md`](third-party-notices.md).

| Component/path | Observed evidence | Provenance and release status |
|---|---|---|
| `app/` application sources | Root CMake lists the application sources and project vector targets. Current implementation and tests are described in `app/README.md` and feature-specific development documents. | This checkout does not contain a file-by-file authorship/source-origin audit for every app file. No similarity or line comparison against WindTerm was done. Root license decision is deferred. |
| Qt 5 Core/Gui/Widgets/Network | Root CMake requests Qt 5.15 imported targets; host build records Qt 5.15.19. No Qt library source is tracked in this repository. | Exact package/runtime, dynamic/static mode, plugins, transitive components, selected license path and per-platform notices remain release-time work. |
| Qt SerialPort 5.15.2 source used for local build | The prior local dependency record names official archive `qtserialport-everywhere-src-5.15.2.tar.xz`, local alias `/tmp/windterm-re-tools/downloads/qtserialport-5.15.2.tar.xz`, and a local-only SHA-256 in third-party notices. Qt license files were observed in that external archive. | Source and library are outside this checkout. The local hash was not published by Qt and is not an upstream checksum. Shipped module version/link mode and release obligations are not yet established. |
| libssh runtime 0.12.2 | SSH/SFTP CMake requires a shared libssh target with SFTP APIs; developer instructions pin official upstream 0.12.2, detached-signature verification, archive URL and local archive hash. The archive/build are external to this checkout. | Upstream `COPYING` is LGPL 2.1. Current build must use the repository patch described below; platform binaries and LGPL replacement/source delivery plan are outstanding. The app does not link `src/libssh` 0.9.5. |
| OpenSSL / optional zlib | `docs/development/ssh-v1.md` documents OpenSSL as the selected libssh crypto backend and disables zlib in its minimal build example. | Exact linked and packaged versions must be read from release artifacts. Do not infer them from build options alone. |

## Retained upstream/public-source tree not linked by the app

| Exact tracked path(s) | Directly observed evidence | What remains unknown |
|---|---|---|
| `src/libssh/COPYING`, `src/libssh/BSD`, `src/libssh/CMakeLists.txt` | CMake declares version 0.9.5. `COPYING` has LGPL 2.1 text; `BSD` includes BSD 2-clause terms and Markus Friedl attribution. `src/README.md` calls this a modified libssh tree and lists selected changes. | Per-file license mapping, exact imported upstream revision, patch ancestry, full local modifications and distribution policy. This tree is not in the app target. |
| `src/libssh/cmake/Modules/COPYING-CMAKE-SCRIPTS`; `src/libssh/cmake/Modules/*.cmake` | The standalone text contains a 3-clause BSD-style license. Several CMake module headers contain individual copyright/author lines and refer to BSD terms or `Copyright.txt`. | Which modules this standalone notice covers, whether other notices overlap, and complete author/source mapping. No blanket mapping is asserted. |
| `src/libssh/doc/that_style/LICENSE`, `README.md`, `img/doc.svg`, `img/folderclosed.svg`, `img/folderopen.svg`, `img/mag_glass.svg`, `img/nav_edge_inter.svg`, `img/nav_edge_left.svg`, `img/nav_edge_right.svg`, `img/splitbar_handle.svg`, `img/sync_off.png`, `img/sync_on.png` | The theme directory has a Doxygen-theme README and an MIT license naming Jan-Lukas Wynen, 2017. All ten image files are tracked under that directory. | The license is associated with this theme directory, but individual image source/authorship/permission was not independently checked. These retained documentation assets are distinct from root promotional images previously removed from the candidate. |
| `src/Onigmo/` | `oniguruma.h` identifies 5.13.5; `README` describes Onigmo; `COPYING` contains BSD-style and Ruby notices. | Exact upstream revision, import date, per-file local changes, and complete notice mapping. Not linked by the app. |
| `src/Pty/ConPty.cpp`, `src/Pty/ConPty.h` | Each file header says Copyright 2020 WindTerm and Apache License 2.0. | Relationship to ptyqt, retained/replaced portions, and applicable license scope are not established per file. |
| `src/Pty/Pty.cpp`, `src/Pty/Pty.h` | Each file header says Copyright 2020 WindTerm and Apache License 2.0. | Same unresolved ptyqt ancestry and per-file scope questions. |
| `src/Pty/UnixPty.cpp`, `src/Pty/UnixPty.h` | Each file header says Copyright 2020 WindTerm and Apache License 2.0. | Same unresolved ptyqt ancestry and per-file scope questions. |
| `src/Pty/WinPty.cpp`, `src/Pty/WinPty.h` | Each file header says Copyright 2020 WindTerm and Apache License 2.0. | Same unresolved ptyqt ancestry and per-file scope questions. |
| `src/Pty/ptyqt LICENSE`, `src/README.md` | The directory contains MIT text naming Vitaly Petrov, 2019. `src/README.md` says the PTY component is based on ptyqt and “almost all” code was rewritten. | The README does not identify which lines/files were rewritten or retained. The license file does not prove the eight-file mapping above. Resolve before reuse or distribution. The app's current Local Shell backend is separate and does not compile these paths. |
| `src/LICENSE` and remaining `src/` files | `src/LICENSE` contains Apache-2.0. `src/README.md` says released source except third-party components is under Apache-2.0. | The boundary between that stated scope and third-party files has not been exhaustively determined. The notice remains under `src/`; it is not a root license. |
| `benchmark/urandom_test.sh` | Tracked shell script has no visible copyright, author, source URL or license header. It reads `/dev/urandom`, creates a local benchmark data file through `base64`/`dd`, then times a read. It was not executed. | Original author/source, permission to redistribute, and whether the script is project-authored are unknown. Do not execute or redistribute pending provenance review. |

## Generated Unicode tables

| Artifact | Version and source | Generation evidence and hashes | Open item |
|---|---|---|---|
| `app/Unicode13EastAsianWidth.h` | Unicode 13.0.0 `EastAsianWidth.txt`: <https://www.unicode.org/Public/13.0.0/ucd/EastAsianWidth.txt> | Header says select W/F entries, add documented default-W unassigned CJK ranges, sort and merge. Artifact SHA-256: `b7af5e3cf284281a95186b0a855701ad6a672337331683502752b78130c47373`. Input SHA-256 downloaded from the version-pinned official URL and calculated locally: `4f822ec7a9ebbb3138ad29bade8b9688d25b39c7a3c0b7431f01e7229e4fcb6e`. | Input hash is not Unicode-published. Generator script is not tracked, so byte-for-byte regeneration remains unverified. |
| `app/Unicode13GeneralCategoryMark.h` | Unicode 13.0.0 `UnicodeData.txt`: <https://www.unicode.org/Public/13.0.0/ucd/UnicodeData.txt> | Header identifies derived Mark ranges (Mn/Mc/Me); 290 merged ranges. Artifact SHA-256: `e51b0118e6e00c7ad067880a069cb57ae0f917b39dfe51538860435d51616b09`. Input SHA-256 downloaded from the version-pinned official URL and calculated locally: `bdbffbbfc8ad4d3a6d01b5891510458f3d36f7170422af4ea2bed3211a73e8bb`. Prior ID `e22f967bbab8f2477a43533a334e21ebc0728eda` is a Git blob SHA-1, not a file SHA-256. | Input hash is not Unicode-published. Generator script is not tracked, so byte-for-byte regeneration remains unverified. |

Unicode attribution and Unicode License v3 permission text are in
[`third-party-notices.md`](third-party-notices.md). The UCD version is directly
recorded in the generated file comments and exact versioned source URLs; it is
not inferred from the Qt runtime. No full UCD files are tracked in this
checkout; the source files were fetched to `/tmp/unicode13-provenance/` only to
calculate the recorded input hashes.

## Patched upstream libssh source

`third_party/patches/libssh-0.12.2-sftp-bounds.patch` is a 557-line local
zero-context patch, SHA-256
`f7d6c8920e2eed9b7a9f9b5f50049826ffdbb97d82ee9198e00ce48570347817`. It is
replayed against the official libssh 0.12.2 archive using the commands in
[`ssh-v1.md`](ssh-v1.md); the archive's detached signature is the upstream
authenticity check, while the recorded archive SHA-256 is a local calculation.
The patch adds bounded SFTP packet/request handling and three public APIs for
bounded channel writes, rename policy, and local-only file-handle release. The
patch targets the official 0.12.2 source archive; its source relationship to
the vendored 0.9.5 tree has not been compared, so code ancestry is unverified.
No source similarity or per-line audit has been performed. The patch has no
separate explicit license grant in this checkout. Its redistribution basis
remains unknown pending root/file-level rights review; do not extend
`src/LICENSE` to it.

## Asset and release boundary

The candidate has no tracked root-level `images/` promotional asset directory;
the previously present root screenshots/icon/note were removed in an earlier
candidate commit without rewriting history. The documentation-theme images
listed above remain in `src/libssh/doc/that_style/img/` with unresolved
per-image provenance. No claim is made about trademark permissions.

Before a release, complete file-by-file provenance and rights review for all
shipped files, identify and resolve unknown permissions, select an explicit
root license only after that review, inventory each OS/architecture binary and
transitive dependency, and preserve required third-party notices/source and
relinking materials. This ledger deliberately leaves the root license
unselected.
