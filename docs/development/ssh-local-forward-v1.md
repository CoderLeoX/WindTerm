# SSH local TCP forwarding v1

SSH local forwarding is an explicit, temporary operation owned by one connected
SSH tab. The UI starts one mapping per SSH tab: `127.0.0.1:<local port>` to a
host and port reachable from the SSH server. Local port `0` asks the OS for an
ephemeral port; the button and status message show the selected port. Only IPv4
loopback is exposed. There is no reverse forwarding, SOCKS mode, persistence,
or automatic restoration after reconnect.

## Ownership and event loop

`SshWorker` remains the sole owner and caller of its libssh session, shell
channel, and all direct-tcpip channels. A 10 ms worker timer polls the listener,
raw nonblocking local TCP sockets, and nonblocking `ssh_channel_open_forward`,
channel reads and writes. The accepted descriptor, socket adapter and
direct-tcpip channel remain owned by this worker; the adapter keeps no payload
queue of its own. Windows uses Winsock and POSIX hosts use `recv`/`send`/
`shutdown` on the same state machine. Forwarded payloads use a separate
`ssh_channel`; they do not call
`ByteSession::sendBytes`, enter the shell RX queue or terminal parser, or reach
the Serial-only payload logger. A mapping cannot be started before the SSH
shell is connected, and each tab permits one mapping.

The listener binds explicitly to `127.0.0.1`. The remote host is required and
limited to 253 characters; the remote port is 1–65535. Opening a direct-tcpip
channel has a 10-second deadline. A refused or timed-out destination closes
only that local client and reports an error; it does not close the shell or the
listener. The originator address/port in the SSH request comes from the accepted
loopback socket.

TCP half-close is preserved in both directions. A local FIN is observed as a
socket read EOF; the worker drains already-read local bytes, waits for any
outstanding libssh write to flush, then sends SSH channel EOF exactly once. It
continues reading the channel and writing the response back to the still-open
local read side. After remote channel EOF and response drain, it shuts down the
local write side and retires the socket/channel. A full local socket error
instead discards that client's remaining payload and closes its channel after
any outstanding write completes; other clients and the SSH shell continue.

## Resource limits and backpressure

- At most 8 local clients per mapping. An additional accepted client is closed
  and reported; a later disconnected slot can be reused.
- The listener queues at most 8 accepted native socket descriptors for worker
  processing; overflow is closed and counted. This descriptor queue carries no
  application payload. `SshSession` exposes current/high-water pending counts,
  rejected-connection count, current/peak staged-byte counts, and a
  backpressure-event counter.
- Each client has separate 256 KiB local-to-SSH and SSH-to-local staging caps.
- Local payload uses raw nonblocking sockets, so there are no Qt socket
  read/write payload queues in this implementation. Kernel socket buffers are
  outside the application queue counters and bound below.
- At most 64 KiB of unacknowledged channel data is allowed per client; the
  worker tracks SSH channel-window adjustments before sending more.
- One 10 ms worker tick moves at most 64 KiB combined across forwarding reads
  and writes. Clients are serviced round-robin; one libssh channel write is at
  most 4 KiB.
- `SshWorker::localForwardBufferedBytes()` counts the two staging queues plus
  unacknowledged outgoing payload: at most 576 KiB per client and 4.5 MiB
  across eight clients. The peak getter covers that same application queue
  count, not libssh's receive buffers.
- The app dynamically links the required patched shared libssh 0.12.2 or newer
  (`find_package(libssh 0.12.2 CONFIG REQUIRED)`); the validated 0.12.2 runtime
  source sets `WINDOW_DEFAULT` to `64 * 32768` (2 MiB). Its receive path rejects
  a data packet larger than the remaining channel window, while `grow_window()`
  accounts for local credit and buffered stdout/stderr data before replenishing
  credit. This gives a conservative additional 2 MiB per direct-tcpip channel,
  or 16 MiB for eight channels, for this patched runtime. The numeric estimate
  is source-verified against the patched 0.12.2 build; a newer linked libssh
  with different channel-window constants requires recalculating it.
- The retained `src/libssh/` 0.9.5 tree has different window constants and is
  not linked by the app; those constants are not used for this bound. The
  payload estimate is 2.5625 MiB per active/opening channel and 20.5 MiB for
  eight channels: 512 KiB staged payload + 64 KiB unacknowledged outgoing
  payload + 2 MiB libssh receive credit/buffers. The staged/unacknowledged part
  is the application's observed queue bound; the libssh window is a source-
  derived protocol bound, not a live allocation counter. These figures exclude
  allocator/object overhead, libssh/session transient packet storage, kernel
  socket buffers, listener backlog, thread stacks, and other SSH session state.
  They are not a total process-memory bound.

When a remote or local peer is slow, reads stop when the corresponding staging
queue has no room or SSH channel credit is exhausted. No forwarding byte is
discarded to make room. A broken client/channel is removed without changing the
shell session.

## Stop and error behavior

Stopping closes the listener before aborting local sockets and closing/freeing
the per-client SSH channels. SSH disconnect, tab close, remote shell close, and
application worker shutdown all use the same cleanup path. A reconnect does not
restore a previous mapping. The UI reports listener, destination, timeout, and
connection-limit errors; the active local port is visible while running.

## Verification

`ssh-local-forward-policy-vectors` covers endpoint validation, the 8-client
limit, per-direction staging, per-tick work, channel-write and unacknowledged
window caps. On Linux, when `sshd` and `ssh-keygen` are installed, CMake also
registers `ssh-local-forward-sshd-integration`. It creates temporary keys and a
loopback-only OpenSSH peer, explicitly trusts that ephemeral host key for the
test, and uses a local echo/slow peer. The vector covers ephemeral port
selection, exact forwarding of NUL and non-UTF8 bytes, local FIN propagation and
binary response-after-EOF, eight concurrent channels, ninth-client rejection,
slot reuse after disconnect, slow-peer backpressure, destination refusal while
the shell remains interactive, explicit stop, and disconnect cleanup. It never
contacts an external SSH host.

The Windows workflow statically expects the additional cross-platform policy
vector; Windows native build/runtime and desktop acceptance remain pending.
The Linux peer vector is conditional on local OpenSSH server tools and is not a
Windows or macOS result. WindTerm 2.7.0 documents forwarding as a capability
category; this dialog and its lifecycle are this project's design and are not
claimed as target behavior or UI parity.
