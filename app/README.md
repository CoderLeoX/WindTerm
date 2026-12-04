# Serial Session application

This is a clean, original Qt Widgets application for a serial-session vertical slice. It does not reuse WindTerm interface code, labels, icons, or other release assets.

## Product defaults

- Serial defaults: 115200 baud, 8 data bits, no parity, one stop bit, no flow control.
- Text transmit mode encodes UTF-8 and appends one LF byte by default. The UI exposes the LF option. Hex transmit mode parses space-separated byte pairs and sends those bytes unchanged.
- Receive display decodes UTF-8 incrementally. This view is a basic text monitor, not a VT terminal emulator.
- Payload logging is off by default. The user must enable it and choose a file. When enabled, records include UTC timestamp, TX/RX direction, and the byte payload in hexadecimal. TX records mean Qt accepted the bytes into its write buffer; they do not confirm wire-level transmission or a peer response.
- Non-sensitive port parameters are stored with QSettings. No credentials are collected.
- The port list polls `QSerialPortInfo::availablePorts()` about once per second. The list is rebuilt only when port names or display descriptions change. Selection is keyed by `portName`; a removed selected device remains visible as unavailable, is never silently replaced by another port, and is matched again if it returns. QSettings continues to store the target port name. This first slice uses polling, not native hotplug notifications.
- RX retains at most 1 MiB; on overflow, newest bytes are dropped and a visible byte counter increases. UI display drains at most 64 KiB every 16 ms, so incoming packets are not queued individually to the widget. The text document is capped at 200,000 UTF-16 code units by deleting oldest text; a visible trim counter reports that loss.
- TX caps total application-pending plus Qt-buffered bytes at 1 MiB. The worker accepts bytes only while the matching connection generation is open. Closing, errors, and each new open request invalidate the previous generation and clear its TX bytes under the same mutex used by enqueue; stale-session sends are rejected even before the UI receives the queued state change. A send that would exceed the limit is rejected with an error; it is never silently queued beyond the cap.
- All `QSerialPort` object configuration, open/close, read and write operations run on a dedicated I/O thread. Port enumeration uses `QSerialPortInfo` in the UI thread. RX is copied into a mutex-protected 1 MiB queue; newest bytes are dropped on overflow and counted. The UI polls up to 64 KiB every 16 ms, so packets are not enqueued as individual UI signals.
- Queue/loss counters are polled by the UI every 250 ms; the I/O worker emits no per-read/per-write counter notifications. Session state and errors still update immediately.
- Open is asynchronous from the UI perspective and can be cancelled cooperatively. Cancel sets an atomic token directly, including while the worker is inside synchronous `QSerialPort::open()`; after that call returns, the worker checks the token and closes any opened device before reporting `Cancelled`. The UI displays Opening/Cancelling states and disables parameter changes until completion. Cancellation cannot interrupt a platform driver blocked inside `open()`; it takes effect as soon as that call returns. Application shutdown can wait for a blocked open call to return before worker cleanup completes.
- The bounded text display holds at most 200,000 UTF-16 code units even for one long line. Oldest text is removed at the cap and counted. Clear screen resets visible content; Auto-scroll can be paused or resumed. A connection summary shows the selected port and all serial parameters before opening.
- Payload log writes run on a worker thread. The bounded record queue holds at most 2 MiB/2,048 records; when full, new records are dropped, the dropped payload-byte count is shown, and serial RX/TX continue. Open/Close control records use reserved queue capacity. Closing first disables log capture under a mutex and then queues an unconditional Close behind already accepted records; on a normally writable path, the UI remains in Closing until the worker drains records in order and confirms the file is closed. If a filesystem write/flush/close call blocks for a long time, the worker and application shutdown can wait for it to return. The app does not promise to kill blocked file I/O or exit without waiting. Filesystem errors disable logging and show a retry instruction.
- TX log rows mean `QSerialPort::write()` accepted those bytes into Qt's write buffer. They are not proof of `bytesWritten`, wire transmission, or peer receipt. Bytes outstanding when a write queue is cleared are counted as abandoned/unconfirmed because some may have been transmitted. No automatic replay occurs.
- Open/configuration failures map permission, busy/unavailable resource, missing device, unsupported parameters/operation, and generic open errors to distinct guidance. Read/write/resource errors close the port and discard pending TX; retained RX remains viewable. Retry advice asks the user to check permissions/port ownership/device presence/adapter-supported parameters as applicable, reconnect, and deliberately resend after a write failure.

These are new product choices for this implementation; they are not claimed to match WindTerm defaults or internal behavior.

## Build

Qt 5.15 Core, Gui, Widgets, and SerialPort development modules are required. For the isolated Linux dependency built during this task, Qt SerialPort 5.15.2 source was compiled against the host's Qt 5.15.19 headers/private headers and runtime library; this validates the local build only and does not establish cross-platform or release-package compatibility:

```sh
cmake -S . -B /tmp/serial-session-build \
  -DCMAKE_PREFIX_PATH="/tmp/windterm-re-tools/qtserialport-install/usr;/tmp/windterm-re-tools/qtserialport-install/usr/lib/x86_64-linux-gnu/cmake/Qt5SerialPort" \
  -DQt5SerialPort_DIR=/tmp/windterm-re-tools/qtserialport-install/usr/lib/x86_64-linux-gnu/cmake/Qt5SerialPort
cmake --build /tmp/serial-session-build --parallel 2
```

The staging prefix is local to the build host. Windows and macOS builds still require their respective Qt SerialPort development modules and have not been verified here.
