# Windows native ConPTY CTest validation

The ConPTY integration target and
`app/tests/WindowsLocalShellIntegrationTests.cpp` are in the project. The
Windows workflow uses a native GitHub-hosted Windows runner. Linux
configure/build/CTest validates the platform-independent build but does not
compile Windows-only sources or execute ConPTY. Run #11 on base `5b117d4`
used Windows Server 2022/MSVC and compiled the application and test targets;
CTest passed 6/8. Runs #12 and #13 passed 7/8; only
`windows-local-shell-conpty-integration` failed. In run #13, pwsh and cmd
exited with code 0 before prompt or input (about 659 ms and 20 ms), after only
ConPTY initialization output. ResumeThread and Job assignment had succeeded;
input counters remained zero. The subsequent ReadFile error 109 occurred in
the cleanup sequence after process exit and is not evidence of the cause. The
Run #14 on `ef5b50f` compiled successfully and passed 7/9 CTest; both ConPTY
tests failed, while the other seven passed. The diagnostic test stopped in its
first no-Job control case: the child was alive for the 800 ms observation and
109 output bytes were captured, but the fixed visible token was not found, so
the remaining cases did not run. This did not establish whether the marker
write failed or the captured output differed from the expected token.

Run #15 (`47580437459`, job `145863417683`, artifact `15958732560`, commit
`6c4098c68aaba515b1b94ecb63116ba5d3b7f715`) compiled successfully and passed
7/9 CTest; all six diagnostic scenarios ran. Both control children survived
their roughly 800 ms observations and each produced 109 bytes in the harness
capture. The fixed visible token was not found there. The outer CTest log did
contain the child's marker and `WriteFile` status `ok=1 written=32 expected=32
error=0`. Thus the child write succeeded, but those bytes did not appear in
the harness's captured stream; the handle routing cause is not established.
Shell observations were: current pwsh exited 0 at 637 ms, pwsh `-NoProfile`
exited 0 at 450 ms, current cmd exited 0 at 12 ms, and `/D /K "echo
WT_CMD_DIAGNOSTIC_READY"` exited 1 at 12 ms. The production integration still
observed pwsh/cmd exiting 0 before input (about 461/20 ms; accepted/written/
pending TX counters were zero). These results do not establish a common cause.
At the time of run #15, the candidate side-channel recorded stdout handle
null/invalid state, `GetFileType`, `GetConsoleMode`, and `WriteFile` results.
The later run #17 candidate expands this record and adds a `CONOUT$` probe;
neither establishes a pipe identity or root cause.

Run #16 was a Windows Server 2022/MSVC build pass with 7/9 CTest; both ConPTY
tests failed, while all six diagnostic scenarios ran. In each control-child
case, stdout was reported as `GetFileType=3`; `GetConsoleMode` failed with
error 6; and `WriteFile` succeeded for 32/32 bytes. The fixed stdout marker
appeared in the outer CTest log but not in the harness's 109-byte
`outputRead` capture. The production pwsh/cmd integrations still exited 0
before a prompt, with no input submitted. These observations do not identify
the pipe or root cause; both remain unknown.

## Target and coverage

Windows CMake now registers nine tests when the SDK ConPTY compile check is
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
  state transitions, captured output, pipe/process diagnostics, close trigger,
  and bounded startup stage markers are printed on failure. Initial prompt
  waiting returns early if the session leaves Connected. On initial prompt
  failure, the test requests close and prints its final captured bytes only
  after the close/drain wait, labelled `drain-complete` or `drain-incomplete`;
  this label describes queue/state completion, not lossless capture. Startup stage
  markers include elapsed milliseconds and print on Connected-state timeout.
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

The Windows workflow also registers `windows-conpty-launch-diagnostic`, a
standalone Windows-only harness with no product-facing injection API. It runs
a deterministic child that writes a marker and waits under both no-Job and
`KILL_ON_JOB_CLOSE` Job configurations, then runs the current pwsh/cmd command
lines and test-only startup-script-disabled variants (`-NoProfile` for pwsh;
`/D /K "echo WT_CMD_DIAGNOSTIC_READY"` for cmd). The harness logs resolved
executable, arguments, command line, working directory, environment variable
names only, AutoRun value presence without contents, PowerShell profile paths
and existence without contents, process exit code/time, captured-output byte
count, and whether any output arrived. It does not log arbitrary shell output;
for each control child it independently reports whether the fixed stdout token
and the distinct fixed `CONOUT$` token were received in the harness capture.
Its numeric-only temporary status record includes `GetStartupInfoW.dwFlags`
and numeric `GetStartupInfoW.hStdInput`/`hStdOutput`/`hStdError` values,
plus `GetStdHandle` numeric values, null/invalid flags,
`GetFileType` result/error and `GetConsoleMode` result/error for all three
standard handles, plus `CONOUT$` open result/error and the same handle probes.
It also records attempted/success/written/expected/error fields for the
stdout and `CONOUT$` marker writes. Parent stdout handle/type/error is logged
as numeric diagnostics. No arbitrary shell output or environment values are
written. The run #17 candidate has not yet been compiled or run on Windows;
the probe's findings are pending. This distinguishes marker presence in the
captured stream from handle metadata and write results without asserting a
handle-routing cause. Event sequence numbers
and elapsed milliseconds are assigned under one shared lock;
`ClosePseudoConsole` start/return, child exit and output EOF therefore have an
auditable total order. Shell outcomes are observations, not pass/fail fixes;
only failure of the waiting-child control or a harness API operation fails
this diagnostic target. The environment comparison between the constructed
block and `lpEnvironment == nullptr` remains a later experiment.
The diagnostic target also has a 120-second CTest timeout; its budget is
separate from the 120-second integration-test timeout.

The Windows workflow registers nine CTest tests when the SDK ConPTY compile
check is available. Run #16 is partial native evidence: Windows compilation
succeeded, seven tests passed, and both ConPTY tests failed. The run #17
isolated candidate adds startup/standard-handle metadata and a `CONOUT$` marker
probe; it has not been compiled or run on Windows. Linux cannot provide
MSVC/Windows SDK compilation or ConPTY runtime evidence.

## Acceptance levels

- **Build:** native Windows MSVC compiles the application and test targets.
- **CTest:** project vectors plus this ConPTY shell integration; no visible
  desktop interaction or physical serial device.
- **GUI:** native desktop launch and manual checks for workspace tabs, terminal
  painting/input, dialogs, resize UI, and close progress.
- **Hardware/protocol:** real COM hardware and driver checks, and authorized
  SSH/SFTP peer interoperability remain separate acceptance work.
