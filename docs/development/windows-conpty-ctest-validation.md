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

Run #25 later executed the ConPTY-versus-stdio-pipe architecture comparison.
Both product-quoted cmd `/K` launches exited 1 after about 28–29 ms; the pipe
case captured only “The system cannot find the path specified.” The comparison
did not distinguish the launch architectures. This route is historical
evidence and is not repeated in the current candidate.

The earlier standard-handle hypothesis was informed by the redirected-parent
behavior discussed in [Microsoft Terminal issue #11276](https://github.com/microsoft/terminal/issues/11276)
and by the current [ConptyConnection startup code](https://github.com/microsoft/terminal/blob/main/src/cascadia/TerminalConnection/ConptyConnection.cpp),
which sets `STARTF_USESTDHANDLES`. The [official ConPTY walkthrough](https://learn.microsoft.com/en-us/windows/console/creating-a-pseudoconsole-session)
documents the pseudoconsole process-creation path. Run #24 showed no difference
between the flag-on/null and flag-off/null ConPTY cases, so this remains an
unconfirmed hypothesis rather than an established cause.

## Target and coverage

For the integrated search candidate, Windows CMake registers 15 tests when the
SDK ConPTY compile check is available. Thirteen `BUILD_TESTING` targets are
cross-platform; two more are Windows ConPTY targets. The Windows workflow
checks both the exact names and
count before building, so keep that expected list in sync when adding a CTest
target. The Linux-only serial/local-shell PTY tests are not part of the Windows
list. The current names are:

- `session-catalog-vectors`
- `serial-baud-options-vectors`
- `serial-hex-payload-vectors`
- `serial-text-payload-vectors`
- `terminal-core-vectors`
- `terminal-widget-scroll-vectors`
- `terminal-widget-selection-vectors`
- `terminal-widget-find-vectors`
- `sftp-transfer-api-vectors`
- `native-handle-transfer-vectors`
- `session-lifecycle-vectors`
- `session-workspace-policy-vectors`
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
The harness logs fixed placeholders for the executable and cwd. Its displayed
command line preserves safe switches and fixed command text while replacing
the executable, absolute path arguments, and the control child's temporary
status-file path with fixed placeholders. The child still receives the
original paths; only logging is redacted. Before launch it records whether the
executable is a file and whether the requested cwd exists and has the directory
attribute; it also records the actual `CreateProcessW` result. Environment
maps are compared in memory; logs show only equality booleans, variable counts,
and selected variable names, never values or hashes. AutoRun value presence is
recorded without contents. PowerShell profile probes log only the count and
presence bits; profile paths and contents are not logged. Process exit
code/time, captured-output byte count, and whether any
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
budget for up to ten diagnostic scenarios is:

| Scenarios | Per-scenario bounded waits | Subtotal |
| --- | --- | ---: |
| Two output controls | status 1.5s + observe 0.8s + close grace 1s + process wait 5s + close wait 6s + EOF wait 6s | 40.6s |
| One stdin control | status 1.5s + input 1.2s + observe 0.8s + close grace 1s + process wait 5s + close wait 6s + EOF wait 6s | 21.5s |
| Up to seven shell cases (two pwsh; five cmd cases: minimal `/K`, generic quoted-args `/K @echo` startup-marker, raw cmd-tail `/K @echo` startup-marker, minimal `/C`, and minimal-plus-`=D:` `/C`) | observe 1.4s + close grace 1s + process wait 5s + close wait 6s + EOF wait 6s | 135.8s |
| **Maximum bounded waits** |  | **197.9s** |

The 240-second target timeout leaves about 42.1 seconds beyond those per-scenario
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

Run #34 was based on `c8ddece` on Windows Server 2022. The native application
build succeeded and CTest passed 13/15; only
`windows-conpty-launch-diagnostic` and
`windows-local-shell-conpty-integration` failed. In the production integration,
`cmd.exe /K` was created and resumed, then exited with code 1 about 27 ms later
before input (`accepted=0`, `written=0`); the captured text included
`The system cannot find the path specified.`. The diagnostic's product-style
`/K` baseline also exited 1 after about 28 ms. Its `/C echo` full-environment
and minimal-environment cases both exited 1, although only the minimal case
captured the fixed canary marker. The full-environment `/K` case with exactly
`=D:` removed also exited 1. These results do not identify the failing path.

The run8–run13 fixes are already ancestors of `c8ddece`; replaying them would
not change this baseline. Prior Windows runs have also compared cwd,
environment inheritance and constructed blocks, `COMSPEC`, `=D:`, `/D`,
argv[0] quoting, startup handles, and ConPTY versus ordinary stdio pipes. The
Run #44 on Windows Server 2022/MSVC built successfully and passed 13/15
CTests; only `windows-conpty-launch-diagnostic` and
`windows-local-shell-conpty-integration` failed. The `=C:` comparison ran: the
production environment had 207 entries and no `=C:` entry; the cwd existed on
C:, and the scenario added an entry matching that cwd, producing 208 entries
with all other values equal. The `/K` baseline and this changed block both
started `cmd.exe` successfully, then exited 1 after about 13 ms before canary
input; each captured 92 bytes. Thus adding this exact `=C:` value did not
rescue startup and does not support it as a sufficient cause. The prior `=D:`
removal comparison also exited 1. `COMSPEC` already matched the resolved
executable and was correctly skipped. For `/C echo %WT_CONPTY_DIAGNOSTIC_CANARY%`,
the full environment exited 1 without the marker; the minimal environment
reached the marker but also exited 1. The production `/K` integration exited 1
about 18 ms after `CreateProcessW`, accepted/wrote no input, and captured “The
system cannot find the path specified.” The root cause remains unknown.

Run #45 on Windows Server 2022/MSVC built successfully and passed 13/15 CTests;
only `windows-conpty-launch-diagnostic` and
`windows-local-shell-conpty-integration` failed. The dependency cache missed,
provisioning completed, and the workflow saved the cache for a later run. This
is the historical full-environment comparison. With 207 variables, `/K` exited 1 after about
28 ms, captured 92 bytes, and exited before canary input. Full-environment
`/C echo %WT_CONPTY_DIAGNOSTIC_CANARY%` exited 1 without its marker. The
existing 13-variable minimal environment also produced `/K` exit 1 before
input; its `/C` case captured the marker but still exited 1. The production
integration reported `The system cannot find the path specified.` and accepted
no input. These results show environment-dependent `/C` output but do not
explain the common `/K` early exit.

Run #46 used the exact dependency-cache hit and built successfully; CTest again
passed 13/15, with only the diagnostic and Local Shell integration failing.
Its strict minimal-versus-minimal-plus-`=D:` preflight passed: the full snapshot
had exactly one `=D:` item, minimal had none, other mappings were equal, and
the copied value matched. Both `/K` cases exited 1 after about 12 ms, captured
92 bytes, and failed before typed canary input with `path-not-found`. For `/C`,
minimal did not emit the fixed marker (140 bytes), while minimal plus `=D:` did
(267 bytes); both still exited 1 with the same fixed error class. The
production integration exited 1 before input, with zero accepted input bytes
and ConPTY read EOF (`winerr=109`). Thus `=D:` changed the `/C` marker result in
this controlled pair but did not explain or change `/K` early exit.

Run #48 repeated those `/C` outcomes on a cache hit. The native app/test build
passed and CTest passed 13/15; only the diagnostic and Local Shell integration
failed. The generic quoted-args `/K @echo` startup-marker scenario exited 1
after about 13 ms, captured 141 bytes, and did not emit its marker before the
fixed path error. The minimal `/K` baseline exited 1 after about 12 ms with
92 bytes before typed input. The production integration exited 1 before input,
with zero accepted input bytes and ConPTY read EOF (`winerr=109`).

The next diagnostic-only candidate uses at most ten scenarios: three controls,
two pwsh cases, and five cmd cases. It retains both the minimal `/K` baseline
and the generic quoted-args `/K @echo` startup-marker scenario, then adds a
paired cmd-specific raw command-tail scenario. The generic and raw-tail cases
use the same explicit `lpApplicationName` and executable, cwd, minimal
environment, ConPTY, Job, startup flags, observation and input/canary gates.
Both intend the same command text; the command line passed to `cmd.exe` differs,
so its actual parsing result is what the experiment measures. Only
command-line serialization changes: the generic
case quotes every argument token, while the raw-tail case uses a quoted
executable followed by the raw `/K @echo WT_CMD_INITIAL_COMMAND_MARKER` tail.
The fixed startup marker remains distinct from the typed-input canary. The raw
tail and its arguments are redacted from logs; the harness reports marker
presence/order, typed-canary state, exit/time/byte count and fixed error class.
Existing survival, typed-input, startup-marker and typed-canary failure gates
remain unchanged. `before-path-error` is `yes`/`no` only when both tokens are
present, otherwise `not-applicable`.

The two `/C` cases retain the controlled environment comparison: minimal versus
minimal plus the one `=D:` entry copied from the full snapshot. A strict
preflight requires exactly one `=D:` entry in the full snapshot, none in the
minimal snapshot, identical mappings for every other variable, and a matching
copied value. If any check fails, both `/C` comparison cases are omitted and
the report explicitly makes no causal claim. Run #45 remains the historical
full-environment baseline; the candidate does not repeat its full-environment
`/K` or `/C` scenarios, nor the previously tested `=C:`, `=D:`-removal or
COMSPEC comparisons.

Results include exit code, elapsed time, fixed-marker/canary match, captured
byte count, and a fixed output classification: `path-not-found`, `other-output`,
or `no-output`. No raw shell text, raw command arguments, environment values,
executable/cwd paths or command-line paths are emitted. Behavioral
prompt/canary/marker failures remain CTest failures and are reported separately
from harness setup/create/drain/close failures. The scenario maximum is ten,
the conservative bounded-wait budget is 197.9 seconds, and the diagnostic CTest
timeout remains 240 seconds, leaving 42.1 seconds beyond the bounded waits for
setup, logging, and cleanup. The Windows-only source still requires native
compilation and execution; Linux does not compile it, and macOS has not been
natively verified.

## Production LocalShell launch-site telemetry

The production `LocalShellWorker` now records a redacted snapshot immediately
before `CreateProcessW`. This complements the diagnostic harness: the harness
constructs its own process call from the CTest thread, while the product call
runs through the actual worker path. The record compares the serialized first
application token with the known `lpApplicationName` using a boolean only; it
also records creation/startup flags, whether the ConPTY attribute was added,
whether each supplied standard handle is null, `bInheritHandles`, and whether
the selected working directory exists. Environment evidence reuses the
existing double-NUL, UTF-16, parse, map-match, and entry-count audit. It does
not emit executable/cwd paths, command-line text, environment names or values,
or native handle values.

The worker also reports the current thread impersonation-token state as
`present`, `none`, or `unavailable`. Parent stdin/stdout/stderr are summarized
by handle type (`null`, `invalid`, `char`, `pipe`, `disk`, or `unknown`) and a
`GetConsoleMode` result (`yes`, `no`, or `unavailable`). These fields can reveal
whether the real worker thread or parent standard-handle context differs from
the harness without identifying a handle or path. `unavailable` means the
query could not be made reliably; it is not inferred from another field.

Existing startup stages retain the Job assignment and `ResumeThread` result;
the output pump adds the first read byte count and elapsed time from backend
startup (or records that no bytes arrived before the pump ended). The first
observed child exit records the exit code when the query succeeds, otherwise
`unavailable`, and elapsed time from the same startup origin. No output bytes
or shell text are logged. This instrumentation is diagnostic only: it does
not change process arguments, handles, flags, environment, ordering, or error
handling. It has not yet been compiled or run on Windows; Linux validation
cannot compile this Windows-only path.

## One-run FileIo ETW diagnostic spike

The baseline is commit `1ddee0e8b82ceed2953c279bd0a9d1f0de657dd1`. In hosted
Windows Run #50, the native app/test build succeeded and CTest passed 13/15;
the only failures were `windows-conpty-launch-diagnostic` and
`windows-local-shell-conpty-integration` ([run #50](https://github.com/CoderLeoX/WindTerm/actions/runs/48965056732)).
The LocalShell audit reported a matching application token, valid environment
block, ConPTY attribute present, null standard handles, and no impersonation
token. `ResumeThread` returned prior suspend count 1; the first captured output
was 92 bytes after 14 ms; the child exited with code 1 at 19 ms before input,
and the output pump then observed EOF (`winerr=109`). These observations have
not identified the failing path access or its cause.

The current isolated spike adds a test-only ETW observer to the existing
`windows-conpty-launch-diagnostic` CTest. It starts one named system-trace
session before the selected minimal `/K` child is created. A session is treated
as owned only after `StartTraceW` succeeds; if start fails because of access,
capacity, or a name collision, the observer does not query or stop that
session. The child is created suspended, its PID is assigned to the observer,
and only then is `ResumeThread` called. This is intended to include startup
file activity without changing the production `LocalShellWorker` launch.

The observer consumes the system FileIo stream in memory and processes only
FileIo Create (opcode 64) and OpEnd (opcode 76) records for that child PID.
Provider, version, opcode, event metadata and required property names/types
are checked before reading fields; malformed or unexpected schema makes the
evidence invalid. Create and completion records are correlated by IRP. Bounded
limits are 8,192 pre-PID callbacks, 1,024 target-PID events, 128 pending creates,
16 failure records and 64 KiB per TDH property/metadata request. Any callback
or ETW-reported event/buffer loss, limit overflow, unresolved create or failed
stop/close invalidates the evidence.

The session requests 64 KiB buffers, two minimum/four maximum buffers and
`EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING`, then queries the actual properties.
The reported configured buffer-pool ceiling is computed from the actual
buffer size and maximum count, and evidence is invalid if the returned mode or
values exceed the requested bounds. This is a bound on the configured ETW
buffer pool only; it is not a claim about total OS or process memory. Microsoft
documents that no-per-processor buffering changes the minimum reservation to
at least two buffers, while ordinary mode can reserve two per logical
processor, and that ETW may adjust requested buffer settings ([buffer
properties](https://learn.microsoft.com/en-us/windows/win32/api/evntrace/ns-evntrace-event_trace_properties)).
The named system-provider session model and its custom logger name/GUID follow
the documented approach ([SystemTraceProvider
session](https://learn.microsoft.com/en-us/windows/win32/etw/configuring-and-starting-a-systemtraceprovider-session)).
FileIo event fields and the 64/76 opcodes follow Microsoft's [FileIo
schema](https://learn.microsoft.com/en-us/windows/win32/etw/fileio), [Create
record](https://learn.microsoft.com/en-us/windows/win32/etw/fileio-create) and
[OpEnd record](https://learn.microsoft.com/en-us/windows/win32/etw/fileio-opend).
Session creation can be denied by runner privileges or system logger limits;
the spike does not elevate, alter security settings, or install a driver, and
such a denial is reported as unavailable evidence.

Only a fixed coarse path category, NTSTATUS and counts may be reported. The
observer does not log a path, leaf name, PID, handle, environment value, raw
shell output or command line, and it does not write an ETL file. Path text is
used transiently in memory only to select a category. The trace callback
continues until the owned session is stopped; it has no cancellation path.
`finish()` issues at most one stop for the owned session, requests consumer
close, and joins the consumer thread. [`CloseTrace`](https://learn.microsoft.com/en-us/windows/win32/api/evntrace/nf-evntrace-closetrace)
returning `ERROR_CTX_CLOSE_PENDING` is treated as an accepted close request; validity
still requires the consumer thread to finish and `ProcessTrace` to return
`ERROR_SUCCESS`. `ERROR_CANCELLED` is not accepted as successful processing. A
failed stop/close or incomplete join yields invalid/no evidence; the code does
not retry stop, detach a thread, or act on an unowned session. Path-category
matching normalizes separators before checking the `SystemRoot` alias and
emits only a fixed category.

Timing reports the capture window separately from stop/close/join cleanup and
start-to-finish elapsed time. The 2.5-second capture-window threshold only
invalidates a late result; it cannot interrupt a synchronous ETW API call.
The existing 240-second CTest process timeout is the only outer process-level
limit. If ETW stop or close blocks until that timeout, hosted-runner teardown
contains the attempt but does not prove the logger was cleanly stopped. This
spike is intended for one disposable hosted Windows run only; it is not a
user-machine diagnostic and must not be retried if session cleanup is
uncertain.

This candidate has not been compiled or run on Windows. Linux cannot compile
the Windows-only observer. Native validation must verify API behavior,
privilege/session availability, actual queried buffer settings, schema fields,
callback loss reporting, and successful owned-session cleanup. Until then,
the ETW result is unverified and cannot establish a root cause.

## Acceptance levels

- **Build:** native Windows MSVC compiles the application and test targets.
- **CTest:** project vectors plus this ConPTY shell integration; no visible
  desktop interaction or physical serial device.
- **GUI:** native desktop launch and manual checks for workspace tabs, terminal
  painting/input, dialogs, resize UI, and close progress.
- **Hardware/protocol:** real COM hardware and driver checks, and authorized
  SSH/SFTP peer interoperability remain separate acceptance work.
