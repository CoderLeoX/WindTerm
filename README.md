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

## Checkpoint 3 — serial hot-unplug during baud changes

After the five preceding patches, apply `patches/40-serial-hotunplug-baud.patch`. The Windows binding keeps the port lease until an in-flight native baud update settles, before invoking native close. This also covers automatic close initiated by SerialPortStream following disconnect; UI close remains bounded and cannot release the native lease prematurely. The normal no-update close path retains its original scheduling. A native close failure still quarantines the port and does not trigger automatic retries.

Six additional synthetic integrated stress tests cover 100 consecutive COM generations with 25,600 exact bytes transmitted and 25,600 exact bytes received, 30 paired concurrent reconnects, XMODEM disconnect and clean reopen, pending baud update during unplug, close failure quarantine, and a never-returning baud update with bounded UI teardown and eventual late cleanup. With the exact same six tests, the preceding checkpoint passed four and failed the two baud/unplug cases; this checkpoint passed all six. Full cloud regression increased from 113/113 to 119/119 (including the six new tests). An independent review also checked native error handling, duplicate close and stale proxy protection. These are synthetic native-binding tests, not proof of physical CH340 or Windows driver behavior. Windows package/build checks have not yet been rerun for this checkpoint; any package from the preceding source tree is a baseline candidate only, not the final release.

Reconstructed source tree (Git tree object, after all six patches): `c9cbb955bac96eb2ca9feaf973937296e00d96ac`. The preceding source tree is `810d7f7926851be066b16218e69adf90122c6739`. Verify this milestone with `sha256sum -c SHA256SUMS`, then apply patches in order on the exact upstream commit with `git apply --check --index` followed by `git apply --index` and compare `git write-tree` against the declared tree. No installer, physical device data or test logs are included here.

## Checkpoint 4 — serial configuration integrity and experimental privacy

After the six preceding patches, apply `patches/50-serial-config-integrity.patch` and `patches/60-experimental-privacy.patch`, in that order. Serial connections now reject malformed or non-positive/non-integral baud values rather than silently coercing or truncating them. A decimal-digit string remains accepted for legacy profiles. XMODEM admission uses the live serial stream's framing and software-flow-control settings rather than an edited future profile. It conservatively retains the original login-script/readline policy and checks current readline mode, since the terminal processor can change mode dynamically. Other valid framing choices are not unnecessarily restricted.

The experimental build disables the original upstream analytics collector, third-party crash reporting, and both manual and automatic upstream software updates. Analytics defaults off and an existing opt-in cannot send data without a separately configured project collector and boolean consent; no collector is shipped. The disabled update controls are labeled in the UI. Old renderer update-check IPC receives a harmless unavailable result, and update installation is a no-op. This does not alter the application identity, dependency manifests, or dependency locks. No new destination is configured.

The final exact public candidate passed **139/139** cloud automated tests with no failures or skips: the previous 119, twelve serial-configuration integrity cases (including live TerminalStreamProcessor and Node readline behavior), and eight privacy cases. The original serial-configuration candidate failed eight of those twelve cases under the same test harness; the corrected candidate passed all twelve. Additional malformed baud vectors and a valid legacy numeric-string case are included within those twelve tests. Windows build, installation, real COM/CH340 behavior, physical logging and GUI acceptance remain separate gates. A package built from the previous source tree is not final acceptance for this source milestone.

Source tree after all eight indexed patches: `f8e320d963517ab11e3f59cfe0de95b926c60266`. Previous tree: `c9cbb955bac96eb2ca9feaf973937296e00d96ac`. The same `sha256sum -c SHA256SUMS` and clean upstream `git apply --check --index`/`git apply --index` replay procedure applies. This remains a source-only milestone, not a product release.
