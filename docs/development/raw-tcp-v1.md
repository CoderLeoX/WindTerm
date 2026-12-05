# Raw TCP v1 design

This is a new single-connection byte transport. The upstream README lists Raw TCP as a product capability, but that statement is scope input only; this design does not claim to reproduce WindTerm behavior.

## Contract and ownership

- `ByteSession` is the shared transport boundary for serial and TCP: connect/disconnect state, raw `QByteArray` send, one bounded receive queue, loss counters, and pending-send counters. It does not parse terminal control sequences or change text encoding.
- `SerialSession` and `RawTcpSession` implement that byte contract. `MainWindow` selects one active session. The existing `TerminalParser`, `TerminalModel`, `TerminalWidget`, and all terminal input calls remain on the UI thread. Only `MainWindow`'s 16 ms timer consumes at most 64 KiB from the active session per tick.
- `QTcpSocket`, its timers, DNS lookup results, connect/disconnect, reads, and writes belong to the TCP worker's dedicated `QThread`. UI calls only enqueue a bounded byte write under a mutex. The worker drains at most 64 KiB at a time on its event loop; Qt's asynchronous socket signals report progress/errors without blocking the UI.
- Every connect has a monotonically increasing request/generation ID. TX admission is gated by the active connected generation. Disconnect, error, timeout, and a new connect invalidate and clear pending/outstanding TX under the same mutex. RX retains at most 1 MiB; overflow drops newest bytes and increments the cumulative dropped-byte counter. Closing first drains bytes currently readable from `QTcpSocket`, then seals that generation; delayed post-seal bytes are rejected, counted, and propagate an incomplete-RX notification to the facade. A replacement connect is refused until the old facade RX queue is drained and the closed socket has no readable residual bytes. The incomplete flag is generation-local and resets when a new generation starts. TX queued, in-progress, and Qt outstanding bytes are capped at 1 MiB; rejected sends are reported. Bytes abandoned at close/error are counted and never replayed.
- The socket read buffer is limited to 64 KiB; when the application RX queue is full, further newest bytes are dropped and counted. UI draining is bounded to 64 KiB per 16 ms tick. Terminal parsing and response writes continue only through the UI-thread session API.

## User-visible behavior

- A transport selector switches between Serial and `Raw TCP (unencrypted)`. Switching is blocked until the active session is disconnected and buffered input has drained.
- TCP accepts a host name, IPv4 or IPv6 address, and port 1–65535. Qt Network performs asynchronous name resolution and connection. The connection timeout defaults to 10 seconds and is bounded to 1–120 seconds internally. Cancel aborts a pending connection; disconnect aborts an open connection. Reconnect creates a new isolated generation.
- The connection summary marks the stream as unencrypted. TCP carries only bytes: there is no Telnet negotiation, TLS, proxy, SSH, multiplexing, or session tree in this slice. Host and port are non-secret preferences stored with QSettings.
- RX/TX are passed as bytes without UTF-8 decoding, newline conversion, or protocol framing in the transport. Terminal text behavior remains solely in the existing terminal layer.
- Serial payload logging remains available only when Serial is selected. TCP logging, including log file I/O and disclosure consent, is not part of this slice.

## Failure behavior

Connection timeout and non-remote-close socket errors move the session to Error, abort the socket, clear TX for that generation, and show a retry hint. Qt reports a peer close before its `disconnected()` notification; on `RemoteHostClosedError`, the worker first drains any bytes still readable from `QTcpSocket`, clears that generation's TX, and reports Disconnected without aborting or showing an error dialog. Bytes already in the bounded application RX queue remain available to the UI. The later `disconnected()` callback is idempotent and is ignored if a newer connection generation has started, so it cannot close the replacement connection. A user may retry after the session reaches Error or Disconnected. No automatic retry or TX replay occurs.

## Acceptance path

Linux is the first build target and uses Qt 5.15 Network. The session-lifecycle project vector now uses a local loopback peer that writes a final marker and closes; it verifies the marker remains drainable after the generation is sealed and that asynchronous shutdown completes while the facade remains alive. Broader runtime acceptance should verify IPv4, IPv6 where host support is available, and DNS, and compare fixed byte sequences in both directions including NUL and non-UTF-8 bytes. It should also exercise timeout, remote close, reconnect isolation, bounded RX overflow accounting, UI responsiveness, and the 1 MiB TX rejection boundary.

Windows acceptance must build against the selected Qt 5.15 Windows toolchain and verify IPv4/IPv6/DNS, connect timeout, close/reconnect, raw byte preservation, and queue bounds against a local peer. macOS requires the corresponding Qt 5.15 macOS build and the same peer scenarios. Neither platform is validated by a Linux build. The lifecycle loopback vector is project evidence for close-tail retention, not full protocol/platform acceptance.
