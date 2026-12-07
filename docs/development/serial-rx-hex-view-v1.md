# Serial RX hexadecimal view v1

The selected Serial tab can switch between the terminal and a read-only raw
receive view. Each incoming UI drain slice is formatted in rows of at most 16
bytes with a monotonically increasing byte offset, uppercase hexadecimal, and
an ASCII column (`.` for non-printable bytes). The text view retains at most
4096 rows. `Clear screen` clears the active hex capture and restarts its offset
at zero.

While hex view is active, received bytes are shown as raw data and are not fed
to the terminal parser, so terminal control-sequence responses are not
generated from those bytes. Switching between views resets the local terminal
screen and parser to avoid carrying partial escape or UTF-8 state across the
display modes. It does not reconnect the port or send data. Hex capture starts
when the user turns the view on; prior terminal output is not reconstructed.

The format follows a publicly documented WindTerm behavior input: the project's
serial issue discussion describes binary serial output as a readable offset,
hex-byte, and ASCII dump. This implementation is independently written and does
not claim complete WindTerm UI or logging compatibility. `serial-rx-hex-dump-vectors`
tests exact byte formatting, ASCII substitution, row bounds, offset continuation,
and reset. No physical device, Windows/macOS GUI, or peer protocol is covered by
that model test.
