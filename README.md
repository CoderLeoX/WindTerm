# Tabby-based Windows terminal — development checkpoints

Independent experimental Windows terminal work, based on the public MIT-licensed [Tabby](https://github.com/Eugeny/tabby) source at commit `4f0654da4b95ed5b68a34abd09e15d268535c82d`. WindTerm is a behavioral reference only; this is not an official WindTerm release. No original WindTerm proprietary binaries, logos, reverse-engineered code or private device logs are included.

This branch stores reproducible source patches, not an installation package. Apply from a clean checkout of the exact upstream commit, in order:

1. `patches/00-existing-tabby-serial.patch` — existing text/HEX serial workbench and local build-safe adjustments.
2. `patches/10-windows-ui.patch` — desktop Windows session-tree and interaction defaults, using the existing Tabby components.
3. `patches/11-windows-ui-tests.patch` — regression checks.
4. `patches/20-serial-lifecycle.patch` — serial lifecycle, explicit CH340 recovery, delayed callbacks, and profile change safeguards.

Run `git apply --check <file>` followed by `git apply <file>` for each in order. Preserve original Tabby and third-party notices. No release or deployment workflows are enabled by this checkpoint.

Checkpoint status: UI 4/4 regression (and 9/9 isolated UI simulation); serial lifecycle 24/24 plus existing 11/11 payload tests passed on the reconstructed source with mock bindings. These do not prove physical serial-port, Windows installation, GUI/DPI, continuous recording or XMODEM acceptance. Other modules remain in development. No installer or release claim is made.

## Checkpoint 2 — protocol and recording integration

After the first four patches, apply `patches/30-xmodem-recording-integration.patch`.

This includes XMODEM-128 CRC/Checksum transfer, raw serial transmit/receive ownership and cancellation, calendar-day logging, bounded recording queues, profile settings, and coordinated close/flush protection. Recording is opt-in and malformed profile values cannot silently enable it. The Python XMODEM 0.4.7 peer is an independent MIT-licensed test dependency, not a runtime dependency. Its code is not included; the test harness can use the separately installed peer.

The exact combined candidate passed 113/113 automated tests independently and in the integration run, with no failures or skips. These include mock SerialPortStream/BindingMock tests, synthetic delayed I/O and actual temporary disk output, and four Python XMODEM peer interoperability scenarios. Existing Tabby SSH is retained; independent Linux native russh authentication/transport tests passed separately. Full Angular/Electron Windows production build, actual Windows COM hardware, SSH GUI and continuous physical 24-hour logging are pending. This milestone is source only, not a release.
