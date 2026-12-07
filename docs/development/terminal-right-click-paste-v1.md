# Terminal Right-click Paste v1

## Evidence and project choices

WindTerm 2.7.0's public README lists right-click paste as a feature. The WindTerm sample was not run or observed, so its default, preference UI, and mouse-reporting interaction are unknown. This clean-room feature is not a claim of behavioral parity.

This project adds an independent `Right-click paste` preference (`input.rightClickPaste`), stored with QSettings and defaulting off as a project safety choice. On a terminal widget's right-button press, existing SGR mouse reporting gets first refusal. If it consumes the click, only the mouse report is sent. Otherwise, when the preference is enabled, the terminal is active and the clipboard is nonempty, one paste request is sent through the existing WorkspaceTab paste route. That route retains UTF-8 conversion, newline normalization, bracketed-paste framing, and its writable-session guard. Right-button release never pastes. The setting does not change middle-click, Ctrl+V, Paste Dialog, selection, wheel handling, or context-menu behavior; no terminal context menu is added.

The existing payload logger may record accepted outgoing TX bytes when the user enables it. This preference and dialog do not add clipboard content to logs or persistent storage.

## Verification and limits

`terminal-right-click-paste-vectors` covers default-off and persistence, one request per press, no release duplicate, UTF-8/newline/bracketed-paste routing, empty clipboard, inactive input, SGR mouse-report precedence, and independence from middle-click. Linux full build plus this vector and the middle-click/selection regression vectors are the local acceptance gate. The fixed Windows `terminal-right-click-paste-v1` workflow suite runs only `terminal-right-click-paste-vectors` after a full native application/test build; it does not run the complete regression suite or the two historical ConPTY tests. Native desktop/system clipboard interaction, macOS, and WindTerm sample behavior remain unverified.
