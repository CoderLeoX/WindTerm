# Terminal Color Schemes v1

This is a project-authored color picker and renderer contract. It does not claim to reproduce WindTerm 2.7.0. The sample application has not been run; packaged `.theme`/`.palette` files and public feature descriptions do not establish its colors, menu placement, persistence, or rendering behavior.

## Built-in schemes and setting

The application offers three original presets: **Default**, **Midnight**, and **Paper**. The latter two use project-created RGB values. Default keeps the current renderer's ANSI 0–15 values and uses explicit black foreground / white background. The picker appears in the main window's terminal-view controls and applies application-wide to all open terminal tabs, including tabs created later.

The selected stable ID is stored in QSettings as `appearance.terminalColorScheme`. The built-in IDs are `default`, `midnight`, and `paper`. Missing or unknown IDs resolve to `default`; the renderer never accepts arbitrary serialized color data. A successful setting change is synchronously written with QSettings before it is applied to registered widgets. This setting is application-wide, not part of a saved session profile.

## Color resolution

- A value object contains the scheme ID/name, default foreground/background, and exactly 16 ANSI colors.
- SGR default foreground/background resolve to the selected scheme's defaults. ANSI indexed colors 0–15 use that scheme's palette.
- Indexed colors 16–231 retain the existing six-level xterm cube calculation; 232–255 retain the existing grayscale calculation. These values do not vary between schemes.
- SGR RGB values pass through unchanged.
- Inverse swaps the resolved foreground/background. Selection and find highlights continue to use the Qt application highlight palette, and the cursor outline continues to use its highlight color. Those overlays remain separate from terminal colors.
- Switching schemes schedules a terminal repaint. A paused terminal regenerates its frozen image from the current model under the new scheme and updates its existing workspace memory reservation.

The picker changes only `TerminalWidget` rendering. It does not alter parser/model color semantics, Qt application chrome, opacity, fonts, profiles, or transport state. The specific preset colors and control placement are project design choices rather than observed target behavior.

## Verification and limits

`terminal-color-scheme-vectors` is a Qt offscreen CTest covering built-in validation, defaults, ANSI boundaries, indexed 16/231/232/255, RGB pass-through, unknown-ID fallback, QSettings round-trip, existing/new widget synchronization, redraw, inverse, find/selection highlight, cursor visibility, paused-frame refresh, and bounded controller registration during widget churn. It does not instantiate the complete MainWindow, verify native desktop appearance, compare with a running WindTerm sample, or establish terminal-peer interoperability. Linux build and three targeted CTests passed: `terminal-color-scheme-vectors`, `terminal-widget-selection-vectors`, and `terminal-widget-find-vectors` (3/3). Windows run [#40](https://github.com/CoderLeoX/WindTerm/actions/runs/47866818934), commit `08b43496595b7abbb840baff0448bd5da6bd80ac`, used Windows Server 2022: complete application/test-target build passed, followed by the fixed `terminal-color-scheme-v1` selection `terminal-color-scheme-vectors` (1/1). Full Windows CTest, including both ConPTY tests, was not run; native desktop GUI/readability was not checked. macOS native validation remains outstanding.
