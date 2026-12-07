# Session Tab Color v1

## Evidence boundary

The WindTerm 2.7.0 README publicly says tab color can be set. The target sample has not been run. Its preset palette, menu placement, default, color persistence, and display details are unknown. This feature is a clean-room project design and does not claim behavioral parity.

## Project behavior

- Each open `WorkspaceTab` may have one temporary color marker, keyed by its stable tab-instance UUID. Tabs that reference the same saved profile remain independent.
- The tab-bar context menu offers three original presets (Ocean, Forest, Amber) and **Reset Tab Color**. No upstream color values or theme assets are used.
- The marker is a small preset-color square with nested black and white outlines. One outline remains distinct on light tab backgrounds and the other on dark backgrounds; tab text keeps the native Qt style and is not recolored.
- The state exists only in memory. Closing a tab removes its entry; a closed or restarted workspace returns to the uncolored state. No profile, catalog, or workspace-autosave schema changes are made.
- Actions resolve the target by tab UUID and refuse tabs that are closing/retired or during application close. The color map does not use profile IDs or tab indexes as identity.

## Verification

`session-tab-color-vectors` is an offscreen Qt test for three presets, UUID isolation of duplicate-profile tabs, selection/reset, invalid IDs, cleanup on retirement, marker contrast, and preservation of native tab text colors under light and dark palettes. Contrast vectors independently calculate WCAG ratios and require at least 3:1 between each preset fill and one outline, plus between each light/dark tab background and one outline; they also inspect the rendered black border, white inner border, and each preset fill. The complete Linux application/test build passed and this target passed 1/1.

Windows run [#42](https://github.com/CoderLeoX/WindTerm/actions/runs/47880060079) used commit `30bc22a1e839385a8373eb23c1c1d9130136273a` on Windows Server 2022 with MSVC 19.29.30159 and SDK 10.0.26100.0. Complete application/test target compilation passed. The Windows CTest registration gate listed 25 tests; the fixed `session-tab-color-v1` suite selected `session-tab-color-vectors` and passed 1/1. Full regression and both ConPTY tests were `NOT_RUN`. This run did not exercise native desktop theme/GUI appearance. macOS and the WindTerm sample remain untested; no parity claim is made.

The Windows workflow choice `session-tab-color-v1` performs the complete application/test build before running only this fixed CTest name. The Windows registration gate is not the number of tests executed in a targeted run. Native Windows run evidence does not replace desktop GUI/theme inspection, macOS acceptance, or target-sample observation.
