# Multi-session workspace v1

This contract describes the new application implementation. It is not evidence
about WindTerm behavior. Every tab captures a value copy of its selected
`SessionProfile`; later catalog selection or edits do not redirect an existing
session. A workspace contains at most eight non-retired tabs, including tabs
that are closing.

## Ownership and routing

`WorkspaceTab` owns one `TerminalWidget` and its parser/model, plus only the
primary transport facade selected by its immutable profile snapshot. SSH tabs
can lazily own one independent SFTP facade; other tabs do not create SFTP. Facades
for unselected transports are not constructed, so they create no idle worker
threads. `MainWindow` no longer keeps a second set of legacy singleton
facades. Each terminal parser response is bound directly to that tab's
facade. Parser responses such as DSR therefore continue to reach their source
connection when its tab is in the background. Keyboard and paste input are
accepted only by the selected tab.
Only the selected tab forwards visible cell geometry to Telnet NAWS, SSH PTY,
or Local Shell resize; Serial and Raw TCP have no remote resize operation.

The UI drain timer runs every 16 ms. Each frame is planned round-robin from a
rotating tab index, with at most 64 KiB per tab and 512 KiB total. A 4 ms soft
wall-time budget stops further slices in the current frame. The next frame
starts at the next tab, so a slow parser does not pin the first tab at the head
of the schedule. Existing transport RX queues remain bounded at 1 MiB per
session; newest overflow is counted by the owning facade and displayed when
that tab is selected. The workspace scheduler itself does not drop bytes.
Paused display frames are charged by actual `QImage::sizeInBytes()`, with an
8 MiB per-tab limit and a 32 MiB workspace total. A snapshot is scaled before
allocation when needed to stay within the per-tab bound. If no workspace
reservation remains, pausing is refused, auto-scroll stays enabled, and the UI
reports the limit; no snapshot allocation is retained.

An SSH tab creates its independent SFTP session only when its browser is first
opened, then retains that session and browser for the tab lifetime. MainWindow
and the Qt integration vector use the same `SftpWorkspaceBindings` controller
for tab binding, browser open/close, prompt lifecycle, state/error routing, and
retirement. It composes the per-tab browser router and prompt coordinator; a
repeat open returns the same tab-mapped browser. The coordinator tracks
host-key/credential dialogs by tab and request ID; leaving `Opening`, receiving
an error, closing the tab, or closing the application closes the matching SFTP
prompt and clears its password field. Credential and host-key replies are
accepted only for the current request while the SFTP facade is exactly in
`Opening`, so a cancelled request cannot later consume a stale dialog response.
SSH shell prompts remain independently owned.
Each
browser admits one active listing or transfer; the workspace gate admits at
most two active operations total. A third request is visibly rejected before
the SFTP facade is called and can be retried after a slot is released. Listing
pagination retains the same browser lease until completion or cancellation.

The maximum terminal grid is 500×200 cells per screen, with primary and
alternate screens. On this Linux ABI, `sizeof(TerminalCell)` is 56 bytes, so
the two pre-sized grids across eight tabs account for about 85.5 MiB of cell
objects before QString scalar storage and container/allocation overhead. The
size was checked with a small translation unit including `app/TerminalModel.h`
and printing `sizeof(TerminalCell)` using the host C++17 compiler and Qt 5 Core.
The workspace can reserve up to another 32 MiB for paused images and up to 16 MiB
for eight primary facades each simultaneously holding 1 MiB RX and 1 MiB TX.
That gives an approximate 133.5 MiB subtotal; it excludes Qt/widget/model
overhead, queued event data, libssh/SFTP state, socket/kernel buffers, worker
stacks, and variable text allocations. `sizeof(TerminalCell)` and allocator
costs must be measured on Windows and macOS before making a cross-platform
memory claim. SFTP session/worker memory is created only for opened SSH
browsers and remains excluded from this subtotal.

## Close and profile rules

Closing a tab disables its input, requests SFTP and primary transport close,
drains retained terminal RX after `RxSealed`, calls `finishInput()` once, and
waits for every facade worker's asynchronous `shutdownFinished` before removing
the tab and destroying its facades. SFTP is a child resource of its SSH tab:
closing the tab closes both; terminal SSH termination closes that tab's SFTP;
an SFTP error does not close the shell. A profile cannot be deleted while any
tab referencing its ID is not retired, including a closing tab.

Application close requests tab close in parallel and leaves the UI event loop
running behind a non-modal progress dialog. “Stay in app” cancels only the
application exit; it does not revive sessions already closing. There is no
thread termination. Existing transport limits still apply: DNS, serial driver
open/close, SFTP or local file I/O, and older Windows `ClosePseudoConsole` may
wait without a fixed total deadline.
While that close wave remains active, new tabs and connect/reconnect actions
stay disabled even after Stay is selected. This keeps every live tab inside the
original drain/shutdown barrier; new sessions become available only after the
wave has fully retired its tabs.

## Project vectors and remaining acceptance

`session-workspace-policy-vectors` exercises the eight-tab boundary, active
input and resize routing, parser-response ownership independent of selected
tab, profile deletion protection, round-robin/per-tab/workspace RX budgets,
soft-budget behavior, paused-frame 8/32 MiB accounting, close-wave gating
including Stay behavior, and close/seal/drain/finish/worker-retirement barriers.
`session-workspace-sftp-integration` runs Qt offscreen with real `WorkspaceTab`,
`SftpSession`, `SftpWorkspaceBindings`, browser router, prompt coordinator, and
`SftpBrowserDialog` objects but no SSH server. An injected shell-ready predicate
and connect callback replace only the remote-primary connection prerequisite;
the test still calls the same `bindTab()` and `openBrowser()` methods that
MainWindow uses. It checks idempotent per-tab routing, lazy creation, the
two-slot admission path, that a rejected third callback does not dispatch,
error/cancel-driven automatic lease release, browser close dispatching cancel
for the active nonzero operation ID while retaining the dialog and lease until
the matching operation result arrives, and prompt clearing through the
`SftpSession → WorkspaceTab → bindings` signal route, stale prompt rejection,
tab/app prompt close, retirement cleanup, asynchronous worker stop, and the
cancelled-browser reconnect callback. It does not instantiate the complete
MainWindow or validate real server replies or desktop prompt presentation.
Linux CMake/CTest evidence must be recorded separately from GUI and peer
acceptance. Windows run #12 on base `cd66daf` compiled all application and test
targets on Server 2022/MSVC and passed 7/8 CTest; only the ConPTY integration
failed, with pwsh and cmd exiting before prompt/input. The current local
candidate changes parent ConPTY endpoint closure timing and adds elapsed stage
diagnostics; cause remains unconfirmed pending a native rerun. After that
rerun, desktop acceptance remains necessary, especially multiple
ConPTY tabs, Job cleanup, prompt ownership, tab close, and application
Stay/close. macOS remains in the source compatibility scope but has no native
test host in the current environment.
No real SSH/SFTP peer, serial hardware, or multi-window GUI result follows from
these policy vectors or a Linux build.
