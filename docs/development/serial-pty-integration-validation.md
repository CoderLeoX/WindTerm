# Serial PTY integration validation

The Linux `serial-port-pty-integration` CTest target exercises the real
`SerialSession` and `SerialPortWorker` against a kernel PTY pair. The test
opens the PTY slave through Qt SerialPort and uses the master as a deterministic
byte-stream peer. It checks 4 KiB binary vectors in both directions, including
NUL and high-bit values; failure to open a nonexistent path; recovery to a
valid port; exact production hex-TX and UTF-8 text-TX payload bytes; close and
receive-generation sealing; and reconnect to the same slave as a new generation.
All waits are bounded. No serial sample, REA, or
external device is accessed.

Run from the repository root with the same Qt SerialPort and shared libssh
dependencies used for the application:

```sh
cmake -S . -B /tmp/windterm-serial-pty-build \
  -DCMAKE_PREFIX_PATH="/path/to/patched-libssh;/path/to/qtserialport-install/usr" \
  -Dlibssh_DIR=/path/to/patched-libssh/lib/cmake/libssh \
  -DQt5SerialPort_DIR=/path/to/qtserialport-install/usr/lib/x86_64-linux-gnu/cmake/Qt5SerialPort
cmake --build /tmp/windterm-serial-pty-build --target serial-port-pty-integration-tests --parallel 2
ctest --test-dir /tmp/windterm-serial-pty-build --output-on-failure -R '^serial-port-pty-integration$'
```

The local acceptance snapshot was remote `master` commit
`0ea7b6c436f10954fe7f96bb5eb13836ca6426dc`, plus this isolated test change.
The target configured and built with GNU C++ 15.3.0, CMake 4.3.4, the staged
Qt 5.15 SerialPort module, and the shared patched libssh install. Its CTest
passed (1/1). The full Linux build also completed; the full CTest run passed
8/9. The unrelated `session-lifecycle-vectors` test reported that its local TCP
loopback listener did not start (`loopback listen error: Unknown error`). This
run does not establish why the listener failed; the new PTY test itself passed,
as did the other seven tests. Full-suite log:
`/tmp/windterm-serial-pty-0ea-full-ctest.log`.

This validates byte transport and session lifecycle through the Linux kernel's
PTY implementation. It does not validate UART electrical levels, parity/stop
bit behavior on a wire, modem-control lines, USB bridge drivers, device
hotplug, real flow control, physical disconnect behavior, or interoperability
with a particular serial instrument. PTYs are not serial hardware emulators.

Windows virtual-COM validation needs an installed virtual serial driver that
publishes a pair of COM-port endpoints. The driver package must support the
runner's Windows version and architecture, and satisfy that machine's driver
signing policy; test-signed kernel drivers require a test configuration and
restart. The test should enumerate both endpoints, open them simultaneously,
send byte-exact vectors in both directions, close/reopen one side, and verify
the expected access/error behavior. Microsoft documents COM-port publication
through `GUID_DEVINTERFACE_COMPORT` and provides virtual-serial driver samples;
this validation has not yet been implemented or run on Windows.

Virtual COM testing still does not replace a hardware acceptance run. That
requires the target adapter/instrument, its production driver, the intended
electrical loopback or peer protocol, representative line settings and flow
control, and explicit checks for attach/detach and reconnect behavior.
