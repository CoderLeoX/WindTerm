# Third-party dependency notes

## Qt SerialPort 5.15.2

- Official source archive: `https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtserialport-everywhere-src-5.15.2.tar.xz`
- Local file: `/tmp/windterm-re-tools/downloads/qtserialport-5.15.2.tar.xz` (local alias; its bytes are the archive at the URL above).
- Local SHA-256 calculated for that downloaded file: `59c559d748417306bc1b2cf2315c1e63eed011ace38ad92946af71f23e2ef79d`. This is a local calculation, not a hash published by Qt.
- The source archive contains the Qt LGPLv3, GPLv2/GPLv3 exception, and documentation license texts. Qt documents the SerialPort module as available under LGPLv3, GPLv2, or commercial terms. A release must select a licensing path, preserve the applicable notices/source obligations, and review distribution compliance; this note is not a legal determination.
- The application links the Qt SerialPort library dynamically. No Qt source, library, or headers are vendored in this repository. The local Linux staging build is under `/tmp/windterm-re-tools/qtserialport-install`.
- The local module build used the 5.15.2 module source with the host's Qt 5.15.19 public/private development headers and QtCore runtime. It proves this Linux build can link; it does not prove binary compatibility for other platforms or shipped Qt patch levels.
- Qt SerialPort provides serial-port configuration and I/O APIs; text encoding and terminal display are application responsibilities.

References: [Qt Serial Port module and licenses](https://doc.qt.io/qt-6.12/qtserialport-index.html), [official Qt 5.15.2 source archive](https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtserialport-everywhere-src-5.15.2.tar.xz).

## Qt Network 5.15

- The application links the Qt Network module dynamically as `Qt5::Network` for the Raw TCP and Telnet socket transports. Telnet reuses the `RawTcpSession` worker implementation; no additional protocol library, Qt Network source, or binary is vendored here. The module is part of the Qt 5.15 Essentials set.
- Qt documents Qt Network under commercial terms, LGPLv3, or GPLv2. Any distribution must select and follow the applicable Qt licensing path and preserve required notices/source obligations. Raw TCP and Telnet in this slice are unencrypted and do not use TLS or an OpenSSL backend; enabling secure transports later requires a separate dependency and distribution review.
- The installed Qt package's exact build configuration and any bundled third-party components must be inventoried when preparing a distributable package; this repository note does not certify a binary distribution.

References: [Qt 5.15 Network module, CMake linkage, and license options](https://doc.qt.io/archives/qt-5.15/qtnetwork-index.html), [Qt 5.15 module availability](https://doc.qt.io/archives/qt-5.15/qtmodules.html).

## libssh 0.12.2 or newer

- Required runtime dependency: dynamically linked libssh shared library, ABI SONAME `libssh.so.4` on Linux (`libssh.4.dylib` on macOS and the corresponding DLL on Windows). CMake requires the upstream `ssh` shared target at version 0.12.2 or newer. Do not link the WindTerm-modified `src/libssh` 0.9.5 tree.
- Official source archive: [libssh-0.12.2.tar.xz](https://www.libssh.org/files/0.12/libssh-0.12.2.tar.xz). Detached signature: [libssh-0.12.2.tar.xz.asc](https://www.libssh.org/files/0.12/libssh-0.12.2.tar.xz.asc). The archive signature was verified with the release key fingerprint `88A2 28D8 9B07 C2C7 7D0C 7809 03D5 DF8C FDD3 E8E7` published by the libssh download page. The downloaded archive's locally calculated SHA-256 is `49560f677d96e3706a904ac2de1116e25f3680937d51e5c92198fcba4a1c1e9f`; the official release directory provides a detached signature, not a standalone SHA-256 file.
- Local source/build/install paths used for Linux validation: `/tmp/windterm-re-tools/downloads/libssh-0.12.2/libssh-0.12.2`, `/tmp/windterm-re-tools/build/libssh-0.12.2`, and `/tmp/windterm-re-tools/libssh-0.12.2-install`. No package or system file was changed, and no libssh source or binary is included in this repository.
- Upstream `COPYING` is GNU LGPL version 2.1. A distributor must preserve the license and notices, provide or offer the corresponding libssh source and any modifications as required, and preserve users' ability to replace/relink the shared library under the LGPL terms. The app is designed for shared linking; release packaging and legal review remain necessary. This note is not a legal determination.
- The SSH v1 build disables libssh server, SFTP, GSSAPI, examples, tests, exec/proxy-command support, and compression. OpenSSL is the selected cryptographic backend. The dependency and platform setup route is documented in [`ssh-v1.md`](ssh-v1.md).

References: [official libssh source releases and release signing keys](https://www.libssh.org/get-it/), [libssh 0.12.2 security release](https://www.libssh.org/2026/07/28/libssh-0-12-2-security-release/), [LGPL 2.1 license text](https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html).

## Unicode 13.0 East Asian Width data

- The generated app/Unicode13EastAsianWidth.h table is derived from the Unicode 13.0.0 East Asian Width property file: [official Unicode 13.0.0 EastAsianWidth.txt](https://www.unicode.org/Public/13.0.0/ucd/EastAsianWidth.txt). The data was retrieved from the Unicode Consortium's [unicodetools 13.0.0 mirror](https://github.com/unicode-org/unicodetools/blob/main/unicodetools/data/ucd/13.0.0-Update/EastAsianWidth.txt).
- Generation method: select rows whose property is W or F; add the file's documented default-W unassigned CJK ranges (3400..4DBF, 4E00..9FFF, F900..FAFF, 20000..2FFFD, 30000..3FFFD); sort and merge overlapping or adjacent ranges. This keeps only code point ranges needed by the application and does not copy the full UCD file.
- The Unicode 13.0.0 source file identifies itself as Copyright 2020 Unicode, Inc. The derived table is modified/condensed data.
- Copyright © 2020 Unicode, Inc.
- Permission is hereby granted, free of charge, to any person obtaining a copy of data files and any associated documentation (the “Data Files”) to deal in the Data Files without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, and/or sell copies of the Data Files, and to permit persons to whom the Data Files are furnished to do so, provided that either (a) this copyright and permission notice appear with all copies of the Data Files, or (b) this copyright and permission notice appear in associated Documentation.
- The Data Files are provided “AS IS”, without warranty of any kind, express or implied. The full Unicode License v3 applies: https://www.unicode.org/license.txt
