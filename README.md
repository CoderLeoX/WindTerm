# Cross-platform Terminal Client

This Qt Widgets terminal-session client uses WindTerm 2.7.0 only as an external behavioral reference. File-level provenance and similarity audits of the current application are incomplete, so independent authorship has not been verified. This project is not affiliated with or endorsed by WindTerm or its maintainers.

## Current scope

- Serial connection configuration and asynchronous byte I/O.
- Up to eight independent Serial, Raw TCP, Telnet, SSH, and Local Shell terminal tabs.
- Independent SSH interactive shells with host-key verification and transient credentials; SSH uses `TERM=dumb` and does not promise full-screen TUI compatibility.
- A separate SFTP directory browser with single-file upload/download; SCP, recursive transfer, and user-directed rename/delete are not implemented.
- A single-window named session catalog for supported transports.
- Local Shell/PTY v1 for an explicitly selected shell, using the application identity and a limited `TERM=dumb` terminal profile.
- A bounded terminal parser/model/widget with a documented limited profile.

Each terminal tab has its own transport, profile snapshot, parser, terminal model, and widget. Background tabs continue parsing and can send their own terminal-protocol replies; keyboard input and visible resize apply only to the selected tab. Frozen frames are limited to 8 MiB per tab and 32 MiB for the workspace. During application close, Stay cancels only exit intent; no new tab or connection can start until the close wave retires all tabs. The Linux policy vectors cover workspace capacity, routing, budgets, and close barriers, but the GUI has not been exercised. Administrator-shell/elevation UI, port forwarding, proxy support, SCP, and broad terminal-protocol compatibility remain out of scope. Windows requires native build/CTest and ConPTY desktop acceptance; macOS source compatibility remains in scope but has no native test host here.

## Build and validation status

The recorded Linux CMake build uses Qt 5.15 and a dynamically linked patched libssh 0.12.2 or newer. CTest targets are platform-conditional: Windows registers eight targets, including `windows-local-shell-conpty-integration`; Linux registers the seven platform-independent targets plus `local-shell-pty-integration` when `forkpty` is available. Workspace policy vectors cover deterministic routing/budget/close decisions; an offscreen Qt integration vector covers actual per-tab lazy SFTP facade creation, browser leases, two-operation admission, third-operation rejection before dispatch, slot reuse, and asynchronous shutdown. The Windows ConPTY target is designed to exercise native shell input/output, cwd/TERM, resize, process-tree close, and receive-tail draining; it does not prove desktop GUI behavior and is still awaiting native Windows validation. No SFTP peer or multi-tab GUI acceptance has been run. Native Windows build/CTest and desktop acceptance remain required; macOS has no native test host in this workspace. Linux compilation does not establish serial-hardware, SSH/SFTP-peer, GUI, or cross-platform behavior.

See [`app/README.md`](app/README.md) for developer setup, [`docs/development/windows-conpty-ctest-validation.md`](docs/development/windows-conpty-ctest-validation.md) for Windows ConPTY validation scope, [`docs/development/third-party-notices.md`](docs/development/third-party-notices.md) for dependency notices, and [`docs/development/source-provenance-ledger.md`](docs/development/source-provenance-ledger.md) for path-level source evidence and unresolved provenance.

## License and assets

The root project license is deferred until a file-by-file source and rights audit is complete. [`src/LICENSE`](src/LICENSE), together with [`src/README.md`](src/README.md), describes the license scope of the separately released public source in `src/`; it does not automatically license the application or the entire repository.

The upstream screenshots, icon, and image note have been removed from this version pending separate redistribution and trademark-permission evidence. No upstream promotional material or replacement product images are included.
