# Terminal SGR Mouse Reporting v1

This document specifies this project's clean-room mouse-reporting subset. It does not claim to reproduce WindTerm 2.7.0; the packaged sample has not been run in a controllable native GUI, and its mouse behavior remains unobserved.

## Supported modes and routing

- DECSET 1000 enables normal button press/release tracking and DECSET 1006 selects SGR encoding. Reports are emitted only while both modes are enabled. Mode 1006 alone selects no active tracking; mode 1000 without 1006 is recognized but emits no legacy-format reports in v1.
- DECSET/DECRST changes are stored on each `TerminalModel`. RIS resets both modes. Separate tabs therefore keep separate mouse-reporting state.
- The supported buttons are left, middle, and right. A press uses `CSI < Cb ; x ; y M`; its release uses the same button/modifier code and lowercase `m`. Coordinates are one-based terminal cells, clamped to the visible viewport. Cb uses button values 0, 1, and 2, plus Shift=4, Alt=8, and Control=16.
- Vertical wheel input reports button code 64 for positive/up and 65 for negative/down, with the same modifier additions. Wheel reports are press reports only. Angle deltas accumulate to one report per 120 units; pixel deltas accumulate to one report per terminal cell height. Fractional deltas of opposite direction cancel within one input source. Switching between angle and pixel input clears the previous source's incomplete remainder; the two units are never combined. While reporting is active, vertical wheel input does not scroll local history, including on the alternate screen. Horizontal wheel input is ignored. With reporting inactive, existing local history scrolling is unchanged.
- Alt+left press always starts local text selection, even when reporting is active. That gesture remains local on release even if Alt is no longer held. Other supported button presses/releases are reported while both modes are active. No drag or motion reports are sent; modes 1002 and 1003 are outside v1.
- Reports call the existing widget `sendKeyBytes()` path and emit `sendRequested`; the owning tab routes those bytes through its existing session queue. The terminal widget never writes directly to a transport. A widget with inactive input follows the existing input gate.

The SGR structure, button/modifier values, and 1000/1006 mode meanings follow the public [XTerm Control Sequences: Mouse Tracking](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html#Mouse_Tracking) reference. The project's implementation and vectors are independently authored; no upstream source or asset is reused.

## Verification and limits

`terminal-core-vectors` covers mode set/reset, the 1000/1006 combination, RIS reset, and model isolation. `terminal-widget-selection-vectors` uses Qt offscreen events to check button press/release encodings, modifiers, one-based coordinates, clamping through the existing cell mapper, Alt+left selection, wheel directions and fractional thresholds, opposite-angle cancellation, angle/pixel source-switch remainder clearing, alternate-screen wheel routing, local-history behavior after disable, and widget isolation. These vectors verify event/model logic and signal output, not native desktop mouse capture, terminal emulator interoperability, or remote application behavior.

Linux build/CTest is the first acceptance layer. Windows native build/CTest and desktop interaction remain required; macOS code is maintained but has not been natively verified. The WindTerm 2.7.0 sample UI has not been observed, so no parity conclusion is made.
