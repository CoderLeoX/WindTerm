# Cross-platform Terminal Client

An independent Qt Widgets terminal-session client. WindTerm 2.7.0 is used only as an external behavioral reference in compatibility research. This project is not affiliated with or endorsed by WindTerm or its maintainers.

## Current scope

- Serial connection configuration and asynchronous byte I/O.
- One active Raw TCP or limited Telnet connection.
- One active SSH interactive shell with host-key verification and transient credentials; SSH uses `TERM=dumb` and does not promise full-screen TUI compatibility.
- A separate SFTP directory browser with single-file upload/download; SCP, recursive transfer, and user-directed rename/delete are not implemented.
- A single-window named session catalog for supported transports.
- Local Shell/PTY v1 for an explicitly selected shell, using the application identity and a limited `TERM=dumb` terminal profile.
- A bounded terminal parser/model/widget with a documented limited profile.

There is one active session. Multi-tab sessions, administrator-shell/elevation UI, port forwarding, proxy support, SCP, and broad terminal-protocol compatibility are not implemented. Linux Local Shell PTY vectors are part of the project CTest suite. The ConPTY implementation and macOS backend require native builds and runtime acceptance before claiming Windows/macOS support.

## Build and validation status

The recorded Linux CMake build uses Qt 5.15 and a dynamically linked patched libssh 0.12.2 or newer. The app CMake API/ABI compile-link gate and all four project CTest targets pass, including the local SFTP transfer API vector and Local Shell PTY integration. No SFTP peer or GUI acceptance has been run for transfer v1. Windows and macOS have not had native builds or runtime acceptance in this workspace. Linux compilation does not establish serial-hardware, SSH/SFTP-peer, GUI, or cross-platform behavior.

See [`app/README.md`](app/README.md) for developer setup and [`docs/development/third-party-notices.md`](docs/development/third-party-notices.md) for dependency, source, and license evidence.

## License and assets

The root project license is deferred until a file-by-file source and rights audit is complete. [`src/LICENSE`](src/LICENSE), together with [`src/README.md`](src/README.md), describes the license scope of the separately released public source in `src/`; it does not automatically license the application or the entire repository.

The upstream screenshots, icon, and image note have been removed from this version pending separate redistribution and trademark-permission evidence. No upstream promotional material or replacement product images are included.
