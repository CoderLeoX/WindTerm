# Local Shell / PTY v1

This is the app's local terminal session implementation and does not compile
the retained `src/Pty/` files. The project intends to implement it
independently, but no file-by-file source-origin audit, similarity scan, or
line comparison against WindTerm has been performed; clean-room status is not
independently proven. This contract does not claim to match WindTerm behavior.

## Scope and user contract

The app has one active Local Shell session. The user selects one fixed shell ID
and a working directory in the session profile:

- Linux/macOS: `bash`, `zsh`, or `pwsh`.
- Windows: `cmd`, `powershell`, or `pwsh`.

The Windows `cmd` profile starts `cmd.exe` with `/K` so the interactive command
processor remains available for the terminal session. It does not pass `/D`;
normal per-user/system AutoRun behavior is retained. This launch change follows
the session's requirement to remain interactive and still needs native Windows
acceptance.

The executable must be installed and discoverable. A missing shell or invalid
working directory produces an error; the app never silently starts a different
shell. The child inherits the application's environment, with `TERM=dumb`
overridden. No environment values, terminal input/output payloads, passwords,
or passphrases are stored or logged. The PTY merges stdout and stderr. The
limited terminal profile does not promise xterm or full-screen TUI behavior.

Local Shell is saved in Session Catalog schema v2 using only shell ID and
working directory. A valid v1 catalog is byte-backed up and atomically upgraded
without changing profile UUIDs or the selected profile; see
[`session-catalog-v1.md`](session-catalog-v1.md). Active sessions use the
captured profile snapshot. Editing or switching a profile cannot retarget the
running shell.

The child runs as the application identity. Windows has no separate
administrator-shell UI; if the app token is elevated, the app asks before
launching a shell with that same elevated identity. Windows administrator Shell
parity remains a separate future task.

## Ownership and queues

`LocalShellSession` implements `ByteSession`. `MainWindow` owns the facade and
keeps `TerminalParser`, `TerminalModel`, and `TerminalWidget` on the UI thread.
One `LocalShellWorker` on its I/O thread owns platform process and PTY
operations. `sendBytes()` is called only by the UI thread. Each open gets a
monotonic generation; the worker-side atomic generation/open gate rejects
stale or post-close writes while holding the TX queue lock, so a close cannot
clear the queue and then accept an old-generation append.

The RX queue is capped at 1 MiB and drops newest bytes on overflow, counting
known dropped bytes. The UI's existing 16 ms timer is the only consumer and
takes at most 64 KiB per tick. The application TX queue is capped at 1 MiB;
excess input is rejected with a status error. OS PTY/pipe buffers are separate
kernel buffers and are not included in the application queue count. A closing
generation remains active until the worker has drained output and the UI has
consumed the RX queue; then `finishInput()` runs once and the generation can be
retired. A new connection resets parser and both terminal screens before RX.

## POSIX backend

Linux uses `forkpty()` from `libutil` and `<pty.h>`; macOS uses the native
`forkpty()` declaration from `<util.h>` and its `libutil`. argv, environment,
absolute working directory, and the close-on-exec startup error pipe are built
before `forkpty()`. In the child, the implementation only closes the unused
error-pipe end, calls `chdir()`, `execve()`, writes an errno value to the pipe
on failure, then calls `_exit()`. The PTY library establishes the controlling
terminal and standard descriptors. No Qt call, allocation, lock, or application
logging occurs in the child path.

The parent uses a nonblocking PTY master. It drains at most 64 KiB per 10 ms
worker tick, writes bounded queued input, polls child exit, and applies resize
through `TIOCSWINSZ`. Closing signals the shell PID, its initial process group,
and the foreground process group obtained from the PTY, after confirming the
PTY session identity. It sends SIGHUP, then SIGTERM after 1 second, then SIGKILL
after 2 seconds; after 5 seconds it reports incomplete output/possible detached
or untracked descendants and closes its PTY. There is no portable signal to an
entire session, and v1 does not enumerate arbitrary background descendants.
The implementation never signals the application's own process group or the
special `kill(-1, ...)` target.

## Windows ConPTY backend

Windows creates the process with `CREATE_SUSPENDED`, assigns it to a private
Job Object with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, and only then calls
`ResumeThread`. Assignment or resume failure terminates and waits for the
suspended child; it does not start outside the Job. If the parent application's
Job restrictions prevent safe assignment, startup fails closed.
The app resolves ConPTY entry points at runtime and reports an unavailable API
instead of failing to load on Windows releases without ConPTY.

The ConPTY input pump owns the app-to-pseudoconsole pipe write endpoint. The
output pump owns the pseudoconsole-to-app read endpoint. All four pipe handles
are non-inheritable. After `CreateProcessW` attaches the suspended child to the
ConPTY, the parent closes its copies of the two ConPTY-side endpoints before
Job assignment and `ResumeThread`; the pumps retain the app-side endpoints.
This follows Microsoft's [ConPTY process-creation guidance](https://learn.microsoft.com/en-us/windows/console/creating-a-pseudoconsole-session).
The control path is separate from both pumps and resize calls. On close, new TX
stops, queued TX is counted as discarded, the input pump closes its endpoint,
and a detached control thread calls `ClosePseudoConsole` while the output pump
continues reading. The worker clears its HPCON owner slot and captures the
handle before starting that control thread; queued resize calls are serialized
on the worker and return once the session leaves Connected. The close thread
never reads or writes the worker's HPCON slot. A delayed Job termination
requests child cleanup. Only after `ClosePseudoConsole` returns, output reaches
pipe EOF, the input pump finishes,
and the process exits does the worker report `Disconnected`. The UI continues
to consume the same closing generation's RX bytes; the receive queue is not
cleared when state becomes disconnected.

Each Windows session generation publishes a fresh backend object through an
atomic `shared_ptr` snapshot slot. UI queue accessors and worker operations
hold a local snapshot; pumps, detached close calls, and shutdown reapers retain
only the backend they captured. A retry never resets or reuses the prior
generation's completion flags or queues, so a late `ClosePseudoConsole`
completion cannot mark a newer session closed.
The Windows output pump updates the cumulative RX-drop count through a shared
atomic retained by its backend; it never dereferences the worker after detach.
The TX enqueue path checks the captured backend's immutable generation while
holding its queue mutex, then checks the shared generation/open gate before
appending. Generation handoff closes that gate under the old queue mutex before
publishing the new backend; writes during Opening remain rejected.

On Windows versions before 11 24H2, `ClosePseudoConsole` may wait indefinitely.
The worker timer and UI do not wait on that call; the session remains visibly
`Closing`, and shared backend state/handles are retained while detached threads
are alive. The main-window close coordinator keeps its non-modal progress window
and event loop active until all workers report safe completion; it does not
pretend that wrapping the blocking OS call makes shutdown bounded. The app does
not terminate a thread that still uses a PTY or free its live handles. This is
an observable platform limitation, not a bounded close-time guarantee.

## Verification

The Linux-only project integration vector uses the app's own `LocalShellSession`
and a temporary Bash PTY. It checks selected cwd, `TERM=dumb`, resize dimensions,
Ctrl-C recovery, 1 MiB RX overflow accounting, final output before close, queue
drain, cancel-before-open generation handling, unknown-shell rejection without
fallback, and foreground-process cleanup. The catalog vector checks v1 byte backup,
ID/selection preservation, v2 rewrite, and fail-closed backup mismatch.

Run from a configured Linux build directory:

```sh
cmake --build /tmp/serial-session-build --parallel 2
ctest --test-dir /tmp/serial-session-build --output-on-failure
```

Linux source build and project vectors pass. Windows run #11 on base `5b117d4`
used Windows Server 2022/MSVC and compiled the application and test targets;
CTest passed 6/8. Run #12 on `cd66daf` compiled and passed 7/8, including the
catalog vectors, but `windows-local-shell-conpty-integration` still failed for
both `pwsh.exe` and `cmd.exe`: each emitted only the initial ConPTY screen/title
sequence, accepted and wrote no input bytes, then exited with code 0 before a
prompt was observed. The pipe error counters were zero. This locates the
failure before the first prompt, but does not identify its cause. Those runs
introduced the documented endpoint ownership handoff and per-stage diagnostics
as hypotheses, not confirmed fixes. Run #20 compiled on Windows Server
2022/MSVC and passed 7/9 CTest. The diagnostic and production cmd integration
failed: no-argument, quoted `/K`, and quoted `/D /K` cmd diagnostic cases
exited 0/1/1 before canary input, and the product `/K` launch exited 1 before
prompt/input with TX=0. The cause is unknown. Run #21's quoted and unquoted
`/K` and `/D /K` diagnostic cases all exited before canary input; the quoting
A/B did not distinguish the early exit. The next unverified candidate compares
three otherwise-identical cmd `/K` launches using the same quoted argument
serialization as the product: `lpEnvironment=nullptr`, an explicit parent
environment snapshot, and a block rebuilt with `QProcessEnvironment::systemEnvironment()`
plus the diagnostic overrides. A scoped RAII override aligns parent `TERM=dumb`
and the fixed test-canary value, and boolean map-equality checks gate each
comparison. Logs include equality results, variable counts, and selected
variable names only; they contain no environment values or full-environment
hashes. A test-only variable supplies the expected canary through expansion,
so the typed command does not contain the result token. The harness records no
raw shell output. The explicit snapshot preserves `GetEnvironmentStringsW`
entry order; both production and diagnostic `QProcessEnvironment` blocks sort
by variable name before serialization. A small vector checks the
`ProgramFiles`/`ProgramFiles(x86)` prefix order. This remains an unverified
diagnostic candidate, not a confirmed cause. Native Windows acceptance remains for this candidate,
suspended creation, Job assignment failure, ConPTY pipes, resize,
closing generation tail drain, close behavior, elevation warning, and process
tree cleanup. macOS still requires native configure/build, shell discovery,
`forkpty`/libutil linkage, resize, signals, close drain, and supported shell
testing. The Windows administrator-shell/elevation workflow is not in v1. No
WindTerm sample was run.

The Windows ConPTY integration vector waits for the shell's initial prompt before
sending command probes. If initial prompt readiness fails, it requests close,
waits for the bounded close/drain path, then prints one final captured-output
snapshot labelled `drain-complete` or `drain-incomplete` so output emitted while
closing is included when available. This label reports only the session/queue
drain condition; it does not assert that no bytes were lost. If a probe fails,
its log includes app-accepted bytes,
worker-accepted bytes, bytes completed by `WriteFile`,
queued/discarded bytes, input/output pipe error codes, child exit code, close
trigger, and bounded start/done markers for pipe creation, ConPTY creation,
attribute setup, process creation, Job assignment, resume, and pump startup/end,
each with elapsed milliseconds from backend creation. Connected-state timeout
and shell-error paths also print this diagnostic record. The initial-prompt
wait also stops when the session leaves Connected. This
distinguishes startup readiness, pipe delivery, and child exit; it does not
substitute for a native Windows rerun or prove a root cause.
