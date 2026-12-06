# Serial text transmit v1

The serial connection exposes a dedicated text command row for quick line-based
device queries. It sends the entered `QString` as UTF-8, followed by the
explicitly selected No ending, CR, LF, or CRLF. CRLF is selected by default.
The UTF-8 bytes and ending together must fit within 4096 bytes; empty commands
and oversized payloads are rejected before queueing. The feature does not
transform interior text or append an implicit extra terminator.

Only the currently selected Serial tab can use this row. A successful send
means the session accepted the complete payload into its bounded application
TX queue. It does not establish that Qt finished writing, the adapter placed
the bytes on the wire, or the device received or executed the command. Existing
TX abandoned/unconfirmed counters and serial error reporting still apply. No
payload is saved in the profile catalog.

`serial-text-payload-vectors` checks UTF-8 encoding, all four endings, empty
input, and the byte limit. The Linux PTY integration vector uses the same
production helper and verifies that a peer receives an exact UTF-8 command with
CRLF. PTY validation does not establish behavior of a real UART, adapter,
driver, device protocol, or any Windows/macOS runtime.
