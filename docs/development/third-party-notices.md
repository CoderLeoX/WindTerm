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
