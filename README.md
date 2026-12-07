# Cross-platform Terminal Client

This Qt Widgets terminal-session client uses WindTerm 2.7.0 only as an external behavioral reference. File-level provenance and similarity audits of the current application are incomplete, so independent authorship has not been verified. This project is not affiliated with or endorsed by WindTerm or its maintainers.

## Current scope

- Serial connection configuration and asynchronous byte I/O.
- Up to eight independent Serial, Raw TCP, Telnet, SSH, and Local Shell terminal tabs.
- Independent SSH interactive shells with host-key verification and transient credentials; SSH uses `TERM=dumb` and does not promise full-screen TUI compatibility.
- Explicit temporary SSH local TCP forwarding from IPv4 loopback to an SSH-reachable destination; one mapping per connected SSH tab.
- A separate SFTP directory browser with single-file upload/download; SCP, recursive transfer, and user-directed rename/delete are not implemented.
- A single-window named session catalog for supported transports.
- Temporary per-session-tab color markers with project-authored presets and Reset; colors are keyed by tab instance and are not persisted.
- Autosaved open-session profile references and selected-tab restoration (`LastSessions`); credentials and terminal output are excluded.
- Local Shell/PTY v1 for an explicitly selected shell, using the application identity and a limited `TERM=dumb` terminal profile.
- A bounded terminal parser/model/widget with a documented limited profile.
- An application-wide picker for three project-authored terminal color schemes; each terminal tab shares the selected scheme.
- Optional middle-click paste for the active writable terminal, disabled by default as a project safety choice; terminal mouse reports take precedence.

Each terminal tab has its own transport, profile snapshot, parser, terminal model, and widget. Background tabs continue parsing and can send their own terminal-protocol replies; keyboard input and visible resize apply only to the selected tab. Frozen frames are limited to 8 MiB per tab and 32 MiB for the workspace. During application close, Stay cancels only exit intent; no new tab or connection can start until the close wave retires all tabs. The Linux policy vectors cover workspace capacity, routing, budgets, and close barriers, but the GUI has not been exercised. Administrator-shell/elevation UI, reverse/dynamic forwarding, proxy support, SCP, and broad terminal-protocol compatibility remain out of scope. Windows requires native build/CTest and ConPTY desktop acceptance; macOS source compatibility remains in scope but has no native test host here.

## Build and validation status

For the Terminal Color Schemes v1 candidate, the complete Linux application/test build passed and the offscreen `terminal-color-scheme-vectors`, `terminal-widget-selection-vectors`, and `terminal-widget-find-vectors` CTests passed 3/3. Windows run [#40](https://github.com/CoderLeoX/WindTerm/actions/runs/47866818934) on Windows Server 2022 compiled the complete application and test targets, then passed the fixed `terminal-color-scheme-v1` suite (`terminal-color-scheme-vectors`, 1/1). It did not run full CTest or either ConPTY test. Linux full CTest, native desktop appearance/readability, macOS, and WindTerm sample behavior have not been tested for this candidate.

For Terminal Middle-click Paste v1, Windows run [#41](https://github.com/CoderLeoX/WindTerm/actions/runs/47874515017) on Windows Server 2022 compiled the complete application and test targets. The Windows registration gate listed 24 tests; the fixed `terminal-middle-click-paste-v1` suite passed `terminal-middle-click-paste-vectors` (1/1). Full CTest and both ConPTY tests were `NOT_RUN`. The run did not exercise desktop GUI or real system clipboard interaction; macOS and the WindTerm 2.7.0 sample remain untested.

For Session Tab Color v1, the complete Linux app/test build passed and the offscreen `session-tab-color-vectors` CTest passed 1/1. Windows run [#42](https://github.com/CoderLeoX/WindTerm/actions/runs/47880060079) on Windows Server 2022 (MSVC 19.29.30159, SDK 10.0.26100.0) compiled all application/test targets, then passed the fixed `session-tab-color-v1` suite (`session-tab-color-vectors`, 1/1). The registration gate listed 25 tests; full regression and both ConPTY tests were `NOT_RUN`. Native desktop theme/GUI appearance, macOS, and WindTerm sample behavior remain untested.

The recorded Linux CMake build uses Qt 5.15 and a dynamically linked patched libssh 0.12.2 or newer. The autosave baseline registered 21 Windows tests (19 shared targets and two Windows ConPTY tests); close-right added one shared vector and this color-scheme slice adds one, for 23 Windows tests. Linux full CTest on the close-right base passed 23/23 with the previously approved localhost-bind access. The first default-sandbox run failed only the existing `session-lifecycle-vectors` and `ssh-local-forward-sshd-integration` localhost-bind tests; the authorized rerun passed all 23. Linux CMake conditionally adds serial PTY, non-Apple Unix sshd, and Unix forkpty integrations. The SSH peer vector uses temporary keys and localhost sshd/echo peers; it covers binary forwarding, limits/backpressure, refusal isolation, and teardown. This is Linux evidence only. Workspace policy vectors cover deterministic routing/budget/close decisions; an offscreen Qt integration vector covers per-tab SFTP ownership and asynchronous shutdown. Windows run #39 on Windows Server 2022 compiled all application/test targets and passed only `workspace-close-right-vectors` (1/1); it did not run the full suite or either ConPTY test. The two ConPTY tests remain historical full-suite failures. No SFTP peer or multi-tab GUI acceptance has been run. Desktop GUI and macOS acceptance remain required. Linux compilation does not establish serial-hardware, SSH/SFTP interoperability beyond the local peer, GUI, or cross-platform behavior.

The manual Windows workflow defaults to a complete native build and all registered tests (25 in this candidate). The `terminal-mouse-reporting`, `application-state-autosave-v1`, `close-right-tabs-v1`, `terminal-color-scheme-v1`, `terminal-middle-click-paste-v1`, and `session-tab-color-v1` choices still build the complete application and test targets, then run only their fixed CTest subset. The close-right choice runs `workspace-close-right-vectors`; the color-scheme choice runs `terminal-color-scheme-vectors`; middle-click paste runs `terminal-middle-click-paste-vectors`; session tab color runs `session-tab-color-vectors`. Each targeted CTest result is reported separately from the full native build. Run #40 used the targeted color-scheme choice; full Windows CTest and both ConPTY tests were `NOT_RUN`. The two historically failing ConPTY tests remain part of a full run; a targeted pass does not waive or replace the full suite.

See [`app/README.md`](app/README.md) for developer setup, [`docs/development/windows-conpty-ctest-validation.md`](docs/development/windows-conpty-ctest-validation.md) for Windows ConPTY validation scope, [`docs/development/third-party-notices.md`](docs/development/third-party-notices.md) for dependency notices, and [`docs/development/source-provenance-ledger.md`](docs/development/source-provenance-ledger.md) for path-level source evidence and unresolved provenance.

## License and assets

The root project license is deferred until a file-by-file source and rights audit is complete. [`src/LICENSE`](src/LICENSE), together with [`src/README.md`](src/README.md), describes the license scope of the separately released public source in `src/`; it does not automatically license the application or the entire repository.

The upstream screenshots, icon, and image note have been removed from this version pending separate redistribution and trademark-permission evidence. No upstream promotional material or replacement product images are included.
