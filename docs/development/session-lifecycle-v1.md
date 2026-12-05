# Session lifecycle v1

This document records the application's asynchronous close and receive-seal
contract. It describes current project code only. It is not evidence about
WindTerm 2.7.0. The application now applies this contract independently to up
to eight terminal tabs; see [multi-session workspace v1](multi-session-workspace-v1.md).

## Receive lifecycle

Each terminal connection generation follows:

`Open → ClosingRequested → TransportClosing → RxSealed → RxDraining → FinishInput → WorkerStopping → WorkerStopped → Retired`

`RxSealed` means the transport has stopped accepting input for that generation
and has placed all tail bytes it can safely retain into its facade queue. No
later callback may append bytes to that sealed generation. If a transport error,
timeout, queue overflow, or platform close boundary makes some tail unavailable,
the facade marks RX incomplete; known dropped bytes remain in the existing
counter. Dropped-byte counters accumulate across generations for the lifetime
of a worker, while `incompleteRx` is reset for each new generation and records
loss only in that generation. Bytes whose size cannot be measured are described
as unknown.

An empty queue before `RxSealed` is temporary and does not mean EOF. The UI is
the only terminal RX consumer and drains round-robin every 16 ms: at most 64
KiB per tab and 512 KiB across the workspace, with a 4 ms soft time budget.
Only a sealed generation with a zero byte queue may call that tab's
`TerminalWidget::finishInput()`.
`ReceiveDrainGate` keys this decision by a monotonically increasing UI generation
and permits it once. The final screen remains visible after disconnect.

The next connection is not opened until the previous terminal queue is drained.
Transport workers reject post-seal writes to RX, and stale generation signals
cannot seal or finish the next terminal generation.

## Close coordinator

Closing a tab disables its input/actions, requests closure of its primary
transport and independent SFTP worker, drains retained terminal bytes, calls
`finishInput()` once, and then requests asynchronous shutdown of every facade
worker owned by that tab. The tab/widget/facades remain alive until every worker
reports completion. Closing the application displays a non-modal progress
dialog and requests close on all tabs in parallel. There is no
`QThread::terminate()` path.

The **Stay in app** action only cancels the final window-exit request. Tabs
whose close has begun remain closed and are removed after safe worker shutdown.
Once every tab is retired, a still-requested exit closes the window. Otherwise
the controls are restored and new tabs can be opened.

## Transport boundaries

- **Serial:** the parentless `SerialPortWorker` is moved to `m_ioThread`; its
  `initialize()` creates the `QSerialPort` and timer on that thread. The log
  worker is a separate thread-safe service pointer, not the serial worker's
  QObject parent. Cancellation is cooperative around the synchronous platform
  `QSerialPort::open()` call. If a driver blocks inside open, RX sealing and
  worker completion wait for it to return. Enabled payload logging drains and
  closes on its own worker; a blocked filesystem call can delay completion.
- **Raw TCP:** `QTcpSocket` stays in its I/O thread. The worker drains socket
  bytes before abort/close and before sealing. Remote orderly close waits for
  Qt's disconnected notification after the earlier remote-close error; if Qt
  reports known unread bytes after the socket is no longer readable, those
  bytes are counted as dropped and RX is marked incomplete. If a delayed read
  callback delivers bytes after sealing, they are rejected from the queue,
  counted, and the facade is notified that this generation is incomplete. DNS
  remains an asynchronous Qt lookup; a pending resolver may delay worker shutdown.
- **Telnet:** owns the Raw TCP facade and drains wire bytes through its codec.
  It finalizes the codec only after the Raw TCP receive queue is sealed and
  drained. A protocol failure discards queued wire bytes in bounded chunks and
  marks the terminal stream incomplete.
- **SSH:** the worker drains channel output within its existing bounded close
  rules. Unmeasurable tail output marks RX incomplete. The shell's SFTP session
  is independent; it is cancelled on primary SSH termination and its worker
  completion is awaited separately. Cancelling an opening SSH request may seal
  its request ID before the queued close request runs; the worker emits a seal
  for each new request ID so the facade and UI can finish the close-generation
  drain. SFTP status/errors do not close the shell.
- **Local Shell:** POSIX PTY close drains output until EOF or its existing
  bounded child-close timeout, then reports any incomplete tail. On Windows,
  the output pump remains active while a separate control thread calls
  `ClosePseudoConsole`. RX is sealed incomplete after five seconds without
  output EOF, but the worker and native resources remain alive until the close
  API/pumps/process can be safely retired. No thread is killed. Older Windows
  versions may therefore leave the progress dialog waiting indefinitely.
- **SFTP:** has no terminal RX seal, but its independent worker is shut down
  asynchronously and the window waits for its completion. Request cancellation
  remains cooperative at the current bounded operation boundary.

Other possible waits include a serial driver blocked in open, a DNS resolver,
SFTP or local file I/O, and payload log file I/O. The progress dialog stays
visible and the UI event loop stays active; the application makes no guarantee
of a fixed total exit deadline. It does not destroy a facade underneath a live
worker.

## Current acceptance evidence

Linux build and project vectors include `session-lifecycle-vectors` (the
generation-scoped drain gate, once-only finish, stale-seal rejection, SSH
cancel/close request-ID handoff, actual `SerialSession` worker affinity,
post-seal Raw TCP late-byte rejection/incomplete notification, and a loopback
peer that latches the Connected state before writing a final marker and closing,
plus a two-generation check that keeps the dropped-byte total cumulative while
clearing incomplete status for the new empty generation) and the existing Local
Shell PTY integration vector. These vectors do not prove Windows or macOS native
behavior or serial hardware operation.

Windows native acceptance is still required for ConPTY close/pump completion,
serial-driver cancellation, SFTP shutdown, and the visible close/Stay flow.
There is no macOS test host yet; `forkpty`, serial shutdown, and native Qt
network behavior remain unverified there. No target WindTerm sample was run.
