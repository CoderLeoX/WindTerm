# Historical Windows ConPTY diagnostic record

This file preserves evidence from earlier candidates, including the
ETW-backed `windows-conpty-launch-diagnostic` experiment. Both
`windows-conpty-launch-diagnostic` and the functional
`windows-local-shell-conpty-integration` remain registered in this candidate's
full CTest suite. The package-only workflow choice builds only the application
target and skips CTest, so neither test runs in that mode. Historical test
counts and ETW observations below refer to the candidates and runs named in
their sections.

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

Run #17 (`936a079`) also compiled successfully on Windows and passed 7/9
CTest; the diagnostic and shell integration tests failed. All six diagnostic
scenarios completed. In both control-child cases the `GetStartupInfoW` flags
and `hStdInput`/`hStdOutput`/`hStdError` values were zero, while
`GetStdHandle` returned 8/12/16 for stdin/stdout/stderr. All three reported
`GetFileType=3` and `GetConsoleMode` error 6. The two stdout markers were
visible in the outer CTest log but absent from `outputRead`; both `CONOUT$`
markers were captured by `outputRead`. `CONOUT$` opened as file type 2, accepted
`GetConsoleMode`, and wrote 24/24 bytes. The parent harness stdout was also a
pipe with `GetConsoleMode` error 6. The production pwsh/cmd shells still exited
before prompt with zero input. These results establish different observed
stdout and console-buffer paths, but not the identity of the pipe or the cause
of shell exit.

Run #18 on Windows compiled both test executables and passed 7/9 CTest; the
diagnostic and production ConPTY integration tests failed. In the diagnostic,
the control child's stdin handle was object-identical to parent stdin, and its
stdout and stderr handles were each object-identical to parent stdout. The
fixed stdout token was absent from the ConPTY capture while the `CONOUT$` token
was present. The bounded input
write succeeded for 23/23 bytes, but the child stdin read returned zero bytes
with error 109. Production pwsh/cmd startup still failed its prompt checks.
Both production and diagnostic `STARTUPINFOEX.StartupInfo.dwFlags` were zero.
This strongly supports a standard-handle setup problem; the cause still needs
confirmation by a native rerun.

Run #19 on Windows Server 2022/MSVC compiled successfully and passed 7/9 CTest.
The diagnostic target failed because its assertion incorrectly required the
child's `GetStartupInfoW`-reported `hStdInput`/`hStdOutput`/`hStdError` values
to remain null. The parent `STARTUPINFOEX` supplied to `CreateProcessW` did have
`STARTF_USESTDHANDLES` set and all three fields null; in the child, those
reported fields were non-null. The control's stdout and `CONOUT$` markers were
captured, the bounded stdin probe completed with the expected token, and the
child standard handles did not alias the valid parent standard handles. The
current candidate asserts the parent startup structure configuration; the
child's reported startup flag and `hStd*` values are observations only. It
preserves the marker, input, and handle-identity checks.

The production ConPTY integration test was the other failure in run #19. The
pwsh case passed. The `cmd.exe` case reached Connected but exited with code 0
about 18 ms later, before prompt or input; accepted/written/pending TX stayed
zero. Its launch used `C:\Windows\system32\cmd.exe` with no arguments
(command line `"C:/Windows/system32/cmd.exe"`). The diagnostic's current cmd
case likewise used no arguments and exited 0 at about 13 ms; the test-only
`/D /K "echo WT_CMD_DIAGNOSTIC_READY"` case exited 1 at about 13 ms. These
observations did not explain the cmd exit or establish whether `/K` fixes it;
the startup cause remained unknown. Run #19 reported both AutoRun registry
entries absent. Run #20 compared test-only no-argument, `/K`, and `/D /K`
launches without a startup command string, through the same ConPTY path. At
300 ms, a still-running process received a fixed canary command; only write
status and marker match were logged. Raw shell output was not logged. This
measured cmd persistence in that runner environment and avoided the quoted
startup-command confound in run #19. Since both AutoRun registry entries were
absent in run #19, this did not test AutoRun execution; that requires a
controlled temporary AutoRun entry. Run #20 also tested product `/K`, which
did not keep cmd alive through the initial prompt. See the Run #20 result below.

The corrected diagnostic assertion was test-only. Run #20 compiled and ran
that candidate; Linux CTest does not compile or execute the Windows-only code.

Run #20 on Windows Server 2022/MSVC compiled successfully; CTest passed 7/9.
The diagnostic's three cmd command lines were `"cmd.exe"`, `"cmd.exe" "/K"`,
and `"cmd.exe" "/D" "/K"`. The first exited 0 and the latter two exited 1,
each at about 15 ms, before the typed canary. The production integration
launched cmd with the product `/K` argument, exited 1 about 27 ms after
Connected, and sent no TX bytes. Thus the product `/K` change did not resolve
the prompt failure. The diagnostic's control scenarios passed; its two
quoted-switch persistence cases failed their canary checks. The cause remains
unconfirmed.

Run #21 compared quoted and cmd-compatible unquoted `/K` and `/D /K` switch
serialization. All switch cases exited before canary input, so the quoting
hypothesis was not supported; the cause remains unknown.

Run #22 failed during Windows/MSVC compilation at the diagnostic's
`CreateProcessW` call because its environment pointer was const. The next
candidate used a mutable vector buffer for `lpEnvironment`. Run #23 on Windows
Server 2022/MSVC compiled successfully and passed 7/9 CTest; the diagnostic and
production cmd integration failed. The diagnostic's control cases and both
pwsh cases passed. Its no-argument cmd exited 0 after about 12 ms. Three
product-quoted `/K` cases using inherited, explicit-snapshot, and production
`QProcessEnvironment` delivery each exited 1 after about 12 ms, before canary
input; the `/D /K` case did likewise. All environment comparisons passed with
198 variables and equal maps/critical values. Each switch case emitted “The
system cannot find the path specified.” Thus the environment-delivery modes
did not distinguish cmd's exit. The production `/K` integration reached
Connected, exited 1 about 13 ms later before prompt or input, and retained TX=0;
its captured output included the same path error. The later ReadFile error 109
was observed after process exit during cleanup. Run #21 had already compared
quoted and unquoted switch forms without distinguishing the exit. The root
cause remains unknown.

Run #24 on Windows Server 2022/MSVC compiled successfully and passed 7/9 CTest;
`windows-conpty-launch-diagnostic` and
`windows-local-shell-conpty-integration` failed. The two cmd `/K` ConPTY cases
with `STARTF_USESTDHANDLES` on/null and off/null produced the same result:
`CreateProcessW` succeeded, the executable and temporary cwd probes passed,
then cmd exited 1 after about 13 ms and emitted “The system cannot find the
path specified.” before canary input. The product cmd integration likewise
exited 1 shortly after Connected with no TX. Both control scenarios, stdin
probe, PowerShell cases, and the other seven project tests passed. The flag
comparison did not distinguish the failure; the cause remains unknown.

The next diagnostic candidate keeps exactly two cmd `/K` cases: the existing
ConPTY path and a plain stdio-pipe path. Both use the same resolved executable,
product-quoted command line, cwd, production `QProcessEnvironment` block,
Job policy, bounded observation, and canary. The plain case uses a child stdin
read handle plus separate stdout/stderr write handles, marks only those three
child endpoints inheritable, and supplies them through
`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`; parent ends are noninheritable and output
pumps drain stdout and stderr concurrently. It sets `STARTF_USESTDHANDLES` with
those valid handles. This compares two launch architectures, not a strict
single-variable change; conclusions are limited to whether the observed error
is specific to the ConPTY path or also occurs with the common cmd, environment,
and cwd inputs. No product shell behavior changes. The new probe has not yet
been compiled or run on Windows.

The earlier standard-handle hypothesis was informed by the redirected-parent
behavior discussed in [Microsoft Terminal issue #11276](https://github.com/microsoft/terminal/issues/11276)
and by the current [ConptyConnection startup code](https://github.com/microsoft/terminal/blob/main/src/cascadia/TerminalConnection/ConptyConnection.cpp),
which sets `STARTF_USESTDHANDLES`. The [official ConPTY walkthrough](https://learn.microsoft.com/en-us/windows/console/creating-a-pseudoconsole-session)
documents the pseudoconsole process-creation path. Run #24 showed no difference
between the flag-on/null and flag-off/null ConPTY cases, so this remains an
unconfirmed hypothesis rather than an established cause.

## Workflow dispatch test selection

The Windows workflow remains manual-only (`workflow_dispatch`) with
`permissions: contents: read`. Its `test_suite` input is a GitHub `choice`,
with `full` as the default and `terminal-mouse-reporting` and
`application-state-autosave-v1` as the targeted alternatives. The selected
choice is validated in PowerShell; callers cannot provide an arbitrary CTest
name or regular expression.

All choices run the same pinned dependency setup, CMake configure, the
exact-name Windows CTest registration gate, and the complete native
application/test-target build. The choice affects only the CTest invocation.
The gate is checked against the frozen autosave CMake snapshot; the full-suite
count is recorded from that configured CTest listing.

- `full` runs all 21 registered Windows tests and is the default full
  regression. The workflow records `NATIVE_BUILD_RESULT` separately from
  `FULL_CTEST_RESULT` and preserves the CTest console and `LastTest.log` in the
  run artifact.
- `terminal-mouse-reporting` runs only the fixed, anchored selection
  `^(terminal-core-vectors|terminal-widget-selection-vectors)$`. It records
  `NATIVE_BUILD_RESULT` and `TARGETED_CTEST_RESULT` as separate step outcomes,
  logs the two selected names, and explicitly reports
  `FULL_REGRESSION_RESULT=NOT_RUN` plus both ConPTY tests as `NOT_RUN`. A pass
  here proves the native build and these two vectors only; it is not a full
  regression pass.
- `application-state-autosave-v1` runs only the fixed, anchored selection
  `^(workspace-state-store-vectors|workspace-state-policy-vectors)$`. It logs
  the two selected names and reports `AUTOSAVE_CTEST_RESULT` separately from
  `NATIVE_BUILD_RESULT`; the full regression and both ConPTY tests are
  `NOT_RUN` for this choice.

The historically failing `windows-conpty-launch-diagnostic` and
`windows-local-shell-conpty-integration` are never waived. In `full` mode the
workflow records each named test's result separately alongside the aggregate
21-test `FULL_CTEST_RESULT`; a failure in either test remains a full-suite
failure. Report the full-suite outcome, both ConPTY outcomes, and any other
failed names as distinct facts. In targeted mode those ConPTY tests do not run
and must be described as `NOT_RUN`, not as pass or failure. Existing
Actions cache and run-artifact steps remain the only CI persistence actions;
the workflow does not write repository contents, push, deploy, or reference
secrets.

## Target and coverage

For the frozen autosave candidate based on `df61da4`, Windows CMake registers
21 tests when the SDK ConPTY compile check is available. Nineteen targets are
shared with Linux; the two remaining targets are Windows ConPTY tests. The
workflow checks the exact Windows name list and count after configure and before
building. CMake also has three conditional Linux/Unix integrations outside the
Windows list: Linux serial PTY, non-Apple Unix sshd (when sshd and ssh-keygen
are found), and Unix forkpty local shell. The engineer reports Linux CTest
22/22 for this snapshot. The current Windows names are:

- `session-catalog-vectors`
- `serial-baud-options-vectors`
- `serial-hex-payload-vectors`
- `serial-text-payload-vectors`
- `serial-rx-hex-dump-vectors`
- `session-tree-vectors`
- `paste-dialog-vectors`
- `terminal-core-vectors`
- `terminal-widget-scroll-vectors`
- `terminal-widget-selection-vectors`
- `terminal-widget-find-vectors`
- `sftp-transfer-api-vectors`
- `native-handle-transfer-vectors`
- `session-lifecycle-vectors`
- `session-workspace-policy-vectors`
- `workspace-state-store-vectors`
- `workspace-state-policy-vectors`
- `ssh-local-forward-policy-vectors`
- `session-workspace-sftp-integration`
- `windows-conpty-launch-diagnostic`
- `windows-local-shell-conpty-integration`

The `windows-local-shell-conpty-integration` target is gated by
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
lines and test-only startup variants (`-NoProfile` for pwsh and exactly two
cmd `/K` cases). The cmd cases use the same product-quoted command line,
production-style environment block, cwd, Job policy, observation window, and
canary. One uses the product-style ConPTY startup; the other launches without a
pseudoconsole using dedicated stdin, stdout, and stderr pipes. The stdio case
sets `STARTF_USESTDHANDLES`, puts only the three child pipe endpoints in
`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`, and marks the parent endpoints
noninheritable. This is an architecture comparison, not a strict
single-variable change; the inference is limited to whether the path error is
specific to ConPTY or also occurs with the same cmd, environment, and cwd.
The diagnostic environment block adds one fixed canary variable for all child
scenarios; the cmd input asks for its expansion, so the expected output bytes
are absent from the typed command. Only a boolean assertion records whether
the input contained the result token.
The harness logs the resolved executable and complete command line. Before
launch it records whether the executable is a file and whether the requested
cwd exists and has the directory attribute; it also records the actual
`CreateProcessW` result. Each scenario logs the cwd it passes. Environment
maps are compared in memory; logs show only equality booleans, variable counts,
and selected variable names, never values or hashes. AutoRun value presence is
recorded without contents, as are PowerShell profile paths/existence without
contents. Process exit code/time, captured-output byte count, and whether any
output arrived are logged. It does not log arbitrary shell output;
for each control child it independently reports whether the fixed stdout token
and the distinct fixed `CONOUT$` token were received in the ConPTY capture.
Its numeric-only temporary status record includes `GetStartupInfoW.dwFlags`
and numeric `GetStartupInfoW.hStdInput`/`hStdOutput`/`hStdError` values,
plus `GetStdHandle` numeric values, null/invalid flags,
`GetFileType` result/error and `GetConsoleMode` result/error for all three
standard handles, plus `CONOUT$` open result/error and the same handle probes.
It also records attempted/success/written/expected/error fields for the
stdout and `CONOUT$` marker writes. Parent stdout handle/type/error is logged
as numeric diagnostics. No arbitrary shell output or environment values are
written. Run #17 observed stdout markers only in the outer CTest log and
`CONOUT$` markers in the ConPTY capture; run #18 adds identity and stdin probes
to distinguish their routes. Neither candidate claims a specific pipe
identity or shell-exit cause. Event sequence numbers
and elapsed milliseconds are assigned under one shared lock;
`ClosePseudoConsole` start/return, child exit and output EOF therefore have an
auditable total order. The pwsh cases record shell survival as observations.
Each interactive cmd `/K` case fails unless the process survives the observation window,
the canary write completes, and the fixed marker appears in captured output.
The cmd `/C` case instead fails unless the process exits with code 0 and the
decoded capture contains the fixed marker.
Each control scenario fails unless its waiting child survives, the fixed stdout
and `CONOUT$` markers are both found in the harness capture, and the status
record confirms both writes completed with the expected byte counts. The
stdin-probe control additionally fails unless the child completes its bounded
read and the fixed input token matches. Harness/API failures also fail the
scenario.

The parent temporarily sets only the diagnostic canary and `TERM=dumb`,
preserving previous values with an RAII restorer. It captures the parent
environment and builds one production-style block through
`QProcessEnvironment::systemEnvironment()` plus those overrides. The maps are
compared in memory before launch and checked against the parent again for each
scenario. The expected canary is supplied through test-only environment
expansion, so the typed input does not contain the result token. The Run #26
candidate also allowed a COMSPEC-only override when the original differed from
the resolved executable; Run #27 found them equal and skipped that case.
The diagnostic target has a 240-second CTest timeout; the integration test
retains its separate 120-second timeout. A conservative serial worst-case
budget for up to eleven diagnostic scenarios is:

| Scenarios | Per-scenario bounded waits | Subtotal |
| --- | --- | ---: |
| Two output controls | status 1.5s + observe 0.8s + close grace 1s + process wait 5s + close wait 6s + EOF wait 6s | 40.6s |
| One stdin control | status 1.5s + input 1.2s + observe 0.8s + close grace 1s + process wait 5s + close wait 6s + EOF wait 6s | 21.5s |
| Up to eight shell cases (two pwsh, five fixed cmd cases, one conditional COMSPEC case) | observe 1.4s + close grace 1s + process wait 5s + close wait 6s + EOF wait 6s | 155.2s |
| **Maximum bounded waits** |  | **217.3s** |

The 240-second target timeout leaves about 22.7 seconds beyond those per-scenario
waits for setup, logging, and cleanup. Cmd's 300 ms survival check and marker
wait run inside each existing 1.4-second observation window, so they add no
separate timeout budget. The Windows workflow prints the same 240-second
diagnostic timeout; the job-level 120-minute timeout is unchanged.

At Run #23, the Windows workflow expected nine CTest tests. That historical
run compiled successfully on Windows Server 2022/MSVC;
CTest passed 7/9, with `windows-conpty-launch-diagnostic` and
`windows-local-shell-conpty-integration` failing. The diagnostic controls and
both pwsh cases passed. All three environment-delivery modes reported equal
198-variable maps and critical values, but each quoted `/K` launch exited 1
about 12 ms after creation, before canary input; `/D /K` behaved the same and
no-argument cmd exited 0. Each failing switch case emitted “The system cannot
find the path specified.” Production cmd `/K` reached Connected, exited 1
about 13 ms later, and accepted/wrote no input. The cause remains unknown.
Run #24 compared `STARTF_USESTDHANDLES` on/null and off/null; both cmd ConPTY
cases still exited 1 after about 13 ms with the same path error, while the
other seven CTest tests passed.

Run #25 on Windows Server 2022/MSVC compiled successfully and passed 7/9 CTest.
The cmd `/K` diagnostic exited with code 1 after about 28–29 ms under both the
ConPTY and ordinary stdio-pipe launch architectures. The production cmd
integration reached Connected, then exited before its prompt with no TX. The
architecture comparison did not distinguish the failure; the startup cause
remains unknown.

Run #27 on Windows Server 2022/MSVC compiled the application successfully and
passed 7/9 CTest. The temporary-cwd and `C:\Windows\system32` cmd `/K` cases
both exited 1 about 13 ms after CreateProcess; the `/C echo` case also exited 1
about 13 ms later without its marker. COMSPEC already matched the resolved
executable, so its override case was skipped. The production integration
reached Connected, then exited before the prompt with code 1 and no TX; its
captured output included “The system cannot find the path specified.” The cause
remains unknown.

Run #28 on Windows Server 2022/MSVC built successfully and passed 7/9 CTest;
`windows-conpty-launch-diagnostic` and `windows-local-shell-conpty-integration`
failed. The `/C echo %WT_CONPTY_DIAGNOSTIC_CANARY%` full-environment case used
207 variables, exited 1, and did not capture the fixed marker. Its paired
13-variable minimal-environment case also exited 1 but did capture the marker.
The production integration exited 1 with “The system cannot find the path
specified.” before a prompt and accepted no TX. The cause remains unknown: marker
capture and process exit status are separate observations, and a marker does not
mean the child completed successfully.

Run #29 on Windows Server 2022/MSVC hit the dependency cache, built successfully,
and passed 7/9 CTest. The full 207-variable `/C echo` environment included `=D:`;
it exited 1 without the fixed marker. The 13-variable minimal case exited 1
with the marker. A 206-variable case that removed only `=D:` also exited 1 but
captured the marker. The production `/K` integration still exited 1 with the
path-not-found message before its prompt and accepted no TX. This suggests the
`=D:` entry may affect the `/C` output difference, but it did not resolve the
nonzero exit or the interactive shell failure.

Run #30 on Windows Server 2022/MSVC hit the dependency cache and built the
application successfully; CTest passed 7/9. The `/K` ConPTY baseline and the
same `/K` launch with only the single `=D:` entry removed both exited 1 after
about 27 ms, emitted 92 bytes including “The system cannot find the path
specified,” and exited before input. Removing `=D:` therefore did not fix the
interactive shell. HKLM and HKCU AutoRun entries were absent. Runs #21–24 had
already compared `/D /K` and startup-handle flags; Run #23 compared inherited,
explicit-parent, and production-style environment delivery; Run #25 compared
ConPTY with ordinary stdio pipes; Run #27 compared working directories; and
Runs #29–30 compared the full environment with the `=D:` removal. These routes
are not repeated in the next candidate.

Run #31 on Windows Server 2022/MSVC built successfully and passed 7/9 CTest.
The production `CreateProcessW` environment audit passed every check:
`pass=1`, `double-nul=1`, `utf16=1`, `parsed=1`, `map-match=1`, with 206
expected and parsed entries. The production `cmd.exe` still exited 1 about
27 ms after creation, before input, so the environment-block serialization
path is not the cause established by this evidence.

Run #32 on Windows Server 2022/MSVC compiled successfully and passed 7/9 CTest.
The quoted argv[0] `/K` baseline and its unquoted argv[0] comparison both
exited 1 after about 28/27 ms before the canary. This rules out only that
specific quoting distinction; the production cmd cause remains unknown.

Run #34 on Windows Server 2022/MSVC built successfully, registered the
expected 15 CTest targets, and passed 13/15. The new terminal-widget-find
vectors passed natively. Only the ConPTY launch diagnostic and Local Shell
integration failed. Product-style `/K`, the `=D:`-removed `/K` comparison, and
unquoted argv[0] still exited 1 within about 16–32 ms without input. The two
`/C echo %WT_CONPTY_DIAGNOSTIC_CANARY%` environment cases printed the expected
marker but still exited 1. Earlier ordinary-stdio-pipe and PowerShell controls
also failed in their reported cases. This evidence does not isolate a root
cause; the next diagnostic is the bounded ETW observation below, not another
copy of an already-tested launch-variable matrix.

The current candidate uses the system ETW FileIo provider around only the existing
quoted `cmd.exe /K` baseline. It starts a uniquely named, real-time system
logger session owned by this diagnostic; it never opens, modifies, or stops an
existing session, writes no ETL, and does not install tools/drivers or accept
licenses. If session creation, real-time consumption, property decoding, PID/
IRP correlation, buffer-loss checks, owned-session cleanup fails, or
`ProcessTrace` does not return `ERROR_SUCCESS`, the observer reports
`evidence=invalid` and leaves the underlying cmd scenario's pass/fail result
unchanged. ETW [FileIo_Create](https://learn.microsoft.com/en-us/windows/win32/etw/fileio-create)
supplies the IRP and open path; [FileIo_OpEnd](https://learn.microsoft.com/en-us/windows/win32/etw/fileio-opend)
supplies the correlated NTSTATUS. The probe is limited to failed
file-create/open operations in the target PID, a 2.5-second capture window,
8,192 delivered events, 128 pending IRPs, and 16 reported failures. It requests
64 KiB buffers with a minimum of 2 and maximum of 4, and sets
`EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING` so the minimum is not multiplied by
logical processor count. Immediately after `StartTraceW`, it queries and
records the accepted buffer size, minimum, maximum, and allocated count; if the
query fails or ETW adjusts those values outside the requested bounds, evidence
is invalid. This verifies the queried logger buffer-pool configuration, not
total Windows/ETW memory consumption; ETW may adjust session properties on
some systems.
Only fixed broad path classes are printed (`system-dir`, `windows-root`,
`user-profile`, `temporary-directory`, or `unclassified`); no path component or
leaf name is emitted. A Windows-only in-process privacy vector sends both a
safe-looking and an unusual synthetic System32 filename through the same
classifier and failure-line formatter, then asserts neither leaf appears in
the formatted record. No arbitrary shell output, environment values, or raw
ETL are stored. A failed create with a matched OpEnd can reveal whether cmd is
opening a missing path; absent/lost/unmatched records are inconclusive.

This candidate has not been compiled or executed on Windows. Linux builds do
not compile this Windows-only source. Native Windows build/CTest and a review of
the ETW API lifecycle remain required before dispatch; macOS validation is not
relevant to this Windows-only diagnostic. The observer opens one uniquely
named system-logger session and only stops the handle returned by its own
`StartTraceW`; a name collision, access denial, or exhausted system-logger
capacity is reported as invalid evidence without querying or stopping another
session. The temporary session consumes a system-logger slot and adds a short
system-wide FileIo observation window, so the operating system can refuse it.
Windows 8/Server 2012 and later multiplex at most eight SystemTraceProvider
logger sessions; this observer may consume one slot briefly and is unavailable
if the OS cannot grant a slot or the required access
([Microsoft session documentation](https://learn.microsoft.com/en-us/windows/win32/etw/configuring-and-starting-a-systemtraceprovider-session)).
Its controller calls (`StartTraceW`, `ControlTraceW`, and `CloseTrace`) are
synchronous Win32 APIs. The capture timer starts before `StartTraceW`; the
deadline thread uses the remaining time to request stop at 2.5 seconds. The
report fields are `capture-window-ms`, `stop-to-finish-ms`, and
`start-to-finish-ms`; the latter two end when `finish()` returns. They do not
include the `TraceState` destructor's fallback stop attempt, which may occur
after the report and only emits a fixed numeric failure record if it fails.
None of these timers can interrupt a stalled synchronous OS call. The
240-second CTest timeout is the only process-level protection; it is not a
function-level ETW deadline. `finish()` makes a fixed number of stop attempts
and reports their status.
If every `ControlTraceW` stop attempt fails, the named system-logger session
may remain active and consume a slot until the runner VM is torn down. A
stalled synchronous call can also hold this diagnostic until the outer 240
second CTest timeout. These are explicit limitations, not successful cleanup
or evidence; a non-`ERROR_SUCCESS` stop is always invalid evidence. Native
Windows review must confirm the lifecycle before dispatch.

## Acceptance levels

- **Build:** native Windows MSVC compiles the application and test targets.
- **CTest:** project vectors plus this ConPTY shell integration; no visible
  desktop interaction or physical serial device.
- **GUI:** native desktop launch and manual checks for workspace tabs, terminal
  painting/input, dialogs, resize UI, and close progress.
- **Hardware/protocol:** real COM hardware and driver checks, and authorized
  SSH/SFTP peer interoperability remain separate acceptance work.


Run #35 on Windows Server 2022/MSVC built successfully and passed 16/19 CTest.
The failures were `paste-dialog-vectors`, `windows-conpty-launch-diagnostic`, and
`windows-local-shell-conpty-integration`. The paste assertion compared a test
fixture preview through Qt's text document against a non-ASCII UTF-8 source
literal. The run log did not expose the actual preview value, so the exact prior
mismatch is unconfirmed. The candidate builds the full expected preview from
Unicode code points, compares it exactly with `PasteDialog::visiblePreview()` for
the fixed synthetic snapshot, and normalizes CRLF/CR returned by the text document
before the widget comparison. The exact code-point vector passed on Linux; native
Windows confirmation remains pending. This removes dependence on a non-ASCII
expected source literal without changing product rendering.

The ETW privacy-vector root cause was confirmed by read-only review: Qt 5
`QDir::cleanPath()` normalizes separators to `/`, while the path-prefix boundary
checks use `\`. `normalizedWindowsPath()` now converts the cleaned path back to
backslashes before those checks. The original redaction assertions remain; on a
vector failure, the test prints only fixed boolean fields (never input paths or
filenames). A vector failure remains a CTest failure, but the bounded diagnostic
scenarios continue so the existing cmd baseline ETW probe still runs and reports
redacted evidence.

The cmd integration failure remains unresolved: CreateProcess succeeded with the
resolved system cmd.exe, existing temporary working directory, and audited
production-style environment block; cmd exited with code 1 about 30 ms after
resume, before input, and emitted “The system cannot find the path specified.”
The candidate does not change shell launch behavior. The next Windows run should inspect the fixed privacy-vector result and the
existing cmd baseline's redacted ETW report. It also adds one paired `/K` launch
that changes only `lpEnvironment`: the explicit sorted UTF-16/double-NUL
production-style block versus `nullptr` inheritance. Before launch, the harness
checks and logs the inherited parent snapshot against the explicit block using
variable count, case-insensitive name/value map equality, and critical-value
equality; it never logs values. The diagnostic matrix replaces the previously
covered argv[0] quote variant, so the scenario count and 240-second CTest budget
do not increase. A differing result only implicates environment-block delivery
as a whole; it does not identify a variable. ETW is diagnostic-only; absent,
lost, or invalid ETW evidence cannot establish a cause.
