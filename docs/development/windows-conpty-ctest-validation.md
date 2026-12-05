# Windows native ConPTY CTest validation

The ConPTY integration target and
`app/tests/WindowsLocalShellIntegrationTests.cpp` are in the project. The
Windows workflow uses a native GitHub-hosted Windows runner. Linux
configure/build/CTest validates the platform-independent build but does not
compile this Windows-only source or execute ConPTY. Run #11 on base `5b117d4`
used Windows Server 2022/MSVC and compiled the application and test targets.
CTest passed 6/8; `session-catalog-vectors` and
`windows-local-shell-conpty-integration` failed. Candidate `e46db3d` contains
catalog and ConPTY test/diagnostic changes, but has not yet received a native
Windows rerun and is not recorded as accepted.

## Target and coverage

Windows CMake now registers eight tests when the SDK ConPTY compile check is
available. The new `windows-local-shell-conpty-integration` target is gated by
the same `LOCAL_SHELL_HAS_CONPTY` result used for the application, and compiles
the production `LocalShellSession` and `LocalShellWorker` sources. It links
Qt Core and Threads, applies the same Windows API definitions and Advapi32
link helper used by the application, and has a 120-second CTest timeout.

The test drives the public session API and covers:

- `pwsh.exe`: startup, selected cwd, `TERM=dumb`, command input/output, resize
  to 97x31, child process creation, final output, close, receive queue drain,
  and shell/descendant process exit.
- `cmd.exe`: startup, selected cwd, `TERM=dumb`, command input/output, and
  close/drain. A setup-complete output marker gates the cwd/TERM probe instead
  of relying on a fixed delay.
- Bounded waits for startup, command output, close/drain, and process exit;
  state transitions, shell errors, and captured output are printed on failure.
  `pwsh` may be skipped on a local machine where it is absent, but its absence
  fails on GitHub-hosted CI. The 120-second outer timeout covers the serial
  worst case across these individually bounded waits.

## Evidence limits

The tail-output case observes a final marker in the receive queue before
requesting close, then drains through `rxSealed` and `Disconnected`. The worker
does not expose a test barrier between a native pipe read and the app receive
queue, so this checks end-to-end close/drain behavior but does not deterministically
force that interleaving. Shell and child-process exit checks cover the Job close
path, but do not prove every possible OS scheduling race. A future regression
that needs deterministic pump ordering would require a test-only barrier or an
injectable backend seam.

The Windows workflow expects this eighth target and runs the full CTest suite.
The run #11 result above is partial evidence only; the updated candidate still
needs a full native Windows build/CTest rerun. Linux cannot provide MSVC/Windows
SDK compilation or ConPTY runtime evidence.

## Acceptance levels

- **Build:** native Windows MSVC compiles the application and test targets.
- **CTest:** project vectors plus this ConPTY shell integration; no visible
  desktop interaction or physical serial device.
- **GUI:** native desktop launch and manual checks for workspace tabs, terminal
  painting/input, dialogs, resize UI, and close progress.
- **Hardware/protocol:** real COM hardware and driver checks, and authorized
  SSH/SFTP peer interoperability remain separate acceptance work.
