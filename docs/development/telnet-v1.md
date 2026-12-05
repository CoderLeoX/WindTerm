# Telnet v1 design and acceptance

This document specifies this project's limited Telnet client. The project intends to implement it independently. No file-by-file source-origin audit, similarity scan, or line comparison against WindTerm has been performed, so application-wide clean-room status is not independently proven. The WindTerm README is product-scope context only; it is not evidence for this implementation's behavior.

## Evidence and design boundary

- **RFC facts:** Telnet uses IAC-prefixed commands and option negotiation; BINARY and SGA are defined by the base Telnet option set; NVT defines CR handling; NAWS carries a 16-bit width and height; TTYPE is a separate option. The Q method keeps independent option state for the client and server direction and avoids negotiation loops. References: [RFC 854](https://www.rfc-editor.org/rfc/rfc854), [RFC 855](https://www.rfc-editor.org/rfc/rfc855), [RFC 856](https://www.rfc-editor.org/rfc/rfc856), [RFC 857](https://www.rfc-editor.org/rfc/rfc857), [RFC 858](https://www.rfc-editor.org/rfc/rfc858), [RFC 1073](https://www.rfc-editor.org/rfc/rfc1073), [RFC 1091](https://www.rfc-editor.org/rfc/rfc1091), and [RFC 1143](https://www.rfc-editor.org/rfc/rfc1143).
- **Existing application facts:** `ByteSession` is the transport-neutral byte interface. `RawTcpSession` owns the existing worker-thread `QTcpSocket`, bounded receive queue and connection generation. `TerminalWidget` exposes visible cell geometry. Telnet must not move the socket, `TerminalParser`, `TerminalModel`, or terminal input facade out of their current ownership threads.
- **Project decisions:** the option matrix, limited NVT mapping, size limits, no-TTYPE profile, and error behavior below are this project's interoperability choices. They are not claims about WindTerm's protocol behavior.
- **Not established:** no peer interoperability, virtual endpoint, Windows build, or macOS build has been run/verified in this slice.

## Option negotiation

Each option direction has its own RFC 1143 Q-method state (`us` and `him`) with the queued-opposite bit. On a new connection, the client requests WILL and DO BINARY, WILL and DO SGA, and WILL NAWS. Duplicate/reflected negotiation is handled by the state machine rather than by unconditional replies.

| Peer command | Option | Decision |
| --- | --- | --- |
| WILL | BINARY, SGA, ECHO | Accept with DO; ECHO means remote echo, with no local echo. |
| WILL | NAWS, TTYPE, other | Refuse with DONT. |
| DO | BINARY, SGA, NAWS | Accept with WILL; send current NAWS after acceptance. |
| DO | ECHO, TTYPE, other | Refuse with WONT. |
| WONT / DONT | Any | Apply the corresponding Q-method state transition; do not echo redundant replies. |

TTYPE is declined in both directions. The client sends no terminal-type string and does not claim that its limited parser is an `xterm`, VT, or other named profile. A later SSH or Telnet phase must choose any terminal name and capability declaration explicitly.

## Framing, subnegotiation, and recovery

The codec consumes IAC command frames across arbitrary receive chunk boundaries. `IAC IAC` becomes one application byte `0xFF`; all outgoing application `0xFF` bytes are doubled. Negotiation commands and subnegotiation framing are never passed to the terminal parser.

Subnegotiation payloads are not implemented and have no side effects. At most 1 KiB of unescaped payload is buffered; the first payload byte beyond that limit increments the oversized counter, clears the buffer, and enters discard-to-IAC-SE. Discard scanning counts consumed wire bytes, including escaped IAC pairs and malformed IAC pairs, but excludes the terminating IAC-SE. An unterminated discard is capped at 64 KiB; reaching that cap increments the close counter and transitions the session to Error/close. Malformed IAC inside a subnegotiation is counted and drained to IAC-SE. On EOF, an incomplete IAC frame is dropped and counted; an incomplete subnegotiation is separately counted. No discarded payload is displayed or interpreted.

If a required negotiation or NAWS control frame cannot enter the reserved TCP TX capacity, the session records Error/ended state and queues transport close before presenting the error. It never silently loses protocol control output. After a fatal codec error, later queued raw RX is discarded by the normal UI drain in chunks of at most 64 KiB; the codec is not fed again and no Telnet EOF flush or synthetic EOF sentinel is produced. Application bytes already decoded during the failing drain call are returned to the terminal. User terminal output is limited to 1 MiB minus a 4 KiB control reserve; Raw TCP worker capacity remains 1 MiB total.

## NVT and BINARY behavior

BINARY is negotiated independently by direction. Before the peer accepts the client's outgoing BINARY request, one terminal send is accepted only if every payload byte is ASCII. Any high-bit byte rejects the whole send. In this NVT mode CR is encoded as CR LF. After outgoing BINARY is enabled, payload is unchanged except IAC doubling.

Before the peer enables incoming BINARY, CR LF is delivered as CR LF, CR NUL is delivered as CR, and a CR pending at a chunk boundary waits for the next application byte. If another byte follows CR, the codec counts a malformed CR sequence, emits the CR, and then processes that byte normally. Incoming bytes at or above `0x80` are preserved and counted as non-NVT octets, then passed to the terminal's UTF-8 parser as a compatibility choice. With incoming BINARY enabled, bytes are passed unchanged.

## Module and thread boundary

`TelnetSession` is a `ByteSession` facade around `RawTcpSession`. `RawTcpWorker` remains the sole owner of `QTcpSocket` and all socket operations. `TelnetCodec`, its Q-method state, the single receive consumer, `TerminalParser`, `TerminalModel`, `TerminalWidget`, and calls to `sendBytes()` stay on the UI thread. The existing 16 ms UI drain consumes no more than 64 KiB of wire data per tick, then passes only decoded application bytes to the terminal. The worker retains at most 1 MiB RX and drops newest excess bytes with the existing visible count.

The Telnet codec frames terminal input and DSR replies before they enter the bounded worker queue. The terminal widget reports visible columns and rows; once the client has accepted DO NAWS, the current size is sent and subsequent geometry changes send a new 16-bit network-order width/height pair. Any `0xFF` inside the NAWS subnegotiation payload is doubled. Serial and Raw TCP remain on their existing paths; Telnet does not add another socket or receive consumer.

## Acceptance matrix

These are required future checks. No test vectors or test runs are part of the implementation task that introduced this document.

| Area | Acceptance evidence |
| --- | --- |
| Q method | Feed option negotiation in fragmented and coalesced chunks; verify independent directional state, exact WILL/WONT/DO/DONT output, duplicate replies, queued opposite requests, and no reply loop. |
| Framing | Split every IAC command and IAC-IAC pair at each byte boundary; verify only application bytes reach the terminal. |
| SB limits | Check payload lengths 1024 and 1025, escaped IAC, terminator, malformed command, 64 KiB discard close, EOF in each parser state, counters, and no payload display. |
| NVT | Check outgoing ASCII acceptance, whole-send high-byte rejection, CR LF output, IAC doubling, incoming CR LF/CR NUL/CR-other handling across chunks, BINARY transitions, and counted high octets. |
| NAWS and TTYPE | Verify no TTYPE is sent; verify initial and changed dimensions, 16-bit network order, and IAC escaping. |
| UI and thread boundary | Confirm host/port reuse, unencrypted label, one terminal RX consumer, socket operations remain on the worker, parser and sends remain on UI, and Serial/Raw TCP paths remain selectable after disconnect. |
| Platform acceptance | Build and exercise a local Telnet peer on Linux, Windows, and macOS with the platform's Qt Network package; confirm DNS, IPv4/IPv6, connect timeout, close, reconnect isolation, and visible counters on each OS. |

## Limits and remaining risks

This slice does not implement TLS, proxying, SSH, multiple sessions, TTYPE, remote clipboard, terminal image/options, or arbitrary subnegotiation payloads. The limited terminal model is not advertised to peers by a name. NVT's preservation of high-bit non-BINARY octets is intentionally tolerant but may expose invalid UTF-8 replacement behavior in the terminal parser. No live peer or platform validation is claimed yet.
