# Tabby-based Windows terminal — development checkpoints

Independent experimental Windows terminal work, based on the public MIT-licensed [Tabby](https://github.com/Eugeny/tabby) source at commit `4f0654da4b95ed5b68a34abd09e15d268535c82d`. WindTerm is a behavioral reference only; this is not an official WindTerm release. No original WindTerm proprietary binaries, logos, reverse-engineered code or private device logs are included.

This branch stores reproducible source patches, not an installation package. Apply from a clean checkout of the exact upstream commit, in order:

1. `patches/00-existing-tabby-serial.patch` — existing text/HEX serial workbench and local build-safe adjustments.
2. `patches/10-windows-ui.patch` — desktop Windows session-tree and interaction defaults, using the existing Tabby components.
3. `patches/11-windows-ui-tests.patch` — regression checks.
4. `patches/20-serial-lifecycle.patch` — serial lifecycle, explicit CH340 recovery, delayed callbacks, and profile change safeguards.

Run `git apply --check <file>` followed by `git apply <file>` for each in order. Preserve original Tabby and third-party notices. No release or deployment workflows are enabled by this checkpoint.

Checkpoint status: UI 4/4 regression (and 9/9 isolated UI simulation); serial lifecycle 24/24 plus existing 11/11 payload tests passed on the reconstructed source with mock bindings. These do not prove physical serial-port, Windows installation, GUI/DPI, continuous recording or XMODEM acceptance. Other modules remain in development. No installer or release claim is made.
