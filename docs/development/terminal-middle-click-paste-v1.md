# Terminal Middle-click Paste v1

## Evidence and scope

The WindTerm 2.7.0 [README feature list](https://github.com/kingToolbox/WindTerm/blob/2.7.0/README.md) declares select-to-copy, right-click-to-paste, or middle-click-to-paste. This is a published feature statement only: the sample application has not been run, so its default preference, menu/control placement, focus rules, and priority relative to terminal mouse reporting remain unobserved. This implementation is a clean-room project design and does not claim exact WindTerm behavior.

## Project behavior

- The main window exposes a **Middle-click paste** checkbox backed by QSettings key `input.middleClickPaste`. The v1 default is off as a project safety choice, not an observed target default.
- On a middle-button press, the terminal widget emits a paste request only when the preference is on, that widget is input-active, and the clipboard text is nonempty. The release never triggers another paste.
- Existing SGR mouse reporting is checked first. If the terminal consumes the click as a mouse report, the click is reported and clipboard text is not sent.
- `WorkspaceTab` rechecks that it is still writable/current before routing the request through its existing paste path and session write queue. The existing UTF-8, CRLF/CR/LF-to-CR normalization and bracketed-paste wrappers remain authoritative. No transport worker or queue protocol is changed.
- This feature adds no clipboard logging or persistence. If the user has enabled the existing payload logger, its normal TX behavior may record outgoing bytes accepted by the session queue.
- Empty clipboard and inactive/non-writable tabs send nothing. Right-click, wheel handling, selection, and Ctrl+V behavior are unchanged. The preference is applied to current tabs when changed and to subsequently created tabs.

## Verification

`terminal-middle-click-paste-vectors` is an offscreen Qt target covering the disabled default and QSettings round-trip, policy gates for disabled/inactive/empty/mouse-report-consumed cases, UTF-8 and newline conversion through the existing paste encoder, one request per press, no release duplicate, bracketed paste, and SGR-report precedence. The Windows workflow choice `terminal-middle-click-paste-v1` performs the complete native application/test build and then runs only this fixed CTest name.

Windows run [#41](https://github.com/CoderLeoX/WindTerm/actions/runs/47874515017) used commit `e177e640f4e3c29bc0db0fee4a16a98d66c69eaf` on Windows Server 2022. The complete application and test targets built successfully; the workflow's Windows registration gate listed 24 tests, and the fixed `terminal-middle-click-paste-v1` suite passed `terminal-middle-click-paste-vectors` (1/1). Full CTest and both ConPTY tests were `NOT_RUN`. This run did not exercise the desktop GUI or real system clipboard interaction. macOS and the WindTerm 2.7.0 sample have not been tested; the published feature statement is not sample-runtime evidence or a parity claim.

Linux build and the two targeted CTests (`terminal-middle-click-paste-vectors`, `terminal-widget-selection-vectors`) passed for this candidate. A targeted pass is not full CTest acceptance; full regression includes two historically failing ConPTY tests. Native desktop UI, macOS, and target sample acceptance remain separate validation items.
