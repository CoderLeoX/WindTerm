# SSH v1 core contract

This milestone adds the project's SSH byte-session design alongside Serial, Raw TCP, and Telnet. The project intends to implement it independently, but no file-by-file source-origin audit, similarity scan, or line comparison against WindTerm has been performed; this document is not proof of clean-room authorship.

## Scope and thread ownership

- One active SSH v2 interactive shell session. The dedicated `SshWorker` thread exclusively owns its libssh session, channel, and socket. All libssh calls, host-key checks, authentication, PTY requests, reads, writes, resize requests, and cleanup stay on that worker.
- `SshSession` is the UI-thread `ByteSession` facade. MainWindow displays host-key and credential requests in modeless dialogs; every response carries the current generation ID, and stale dialog responses are ignored. Closing the host-key prompt rejects that key; dismissing the credential prompt cancels opening.
- Connect, authentication, channel open, PTY request, and shell request run with libssh nonblocking mode and advance on the worker event loop. The worker checks an independent connection generation/cancel marker every 10 ms. The network-operation timeout excludes time waiting for explicit host-key/credential input and restarts when credentials are submitted. Cancel is cooperative: libssh's first connect call may perform synchronous name resolution inside the worker; cancellation cannot interrupt a resolver already in progress, though it does not block the UI thread. Application shutdown can wait for that call to return.
- Initial PTY is 80×24, TERM is `dumb`, and later sizes are clamped to 1–500 columns and 1–200 rows. The terminal implementation is deliberately limited; full-screen TUI applications may not behave correctly. Do not advertise `xterm` or `xterm-256color` support from this milestone.
- Password and private-key authentication are supported. Keyboard-interactive, agent, GSSAPI, ControlMaster, config-file proxy commands, SCP, forwarding, multiple sessions, and multi-tab UI are out of scope. The separately scoped read-only SFTP browser uses another SSH session and worker; it does not alter this shell session's behavior. SSH config parsing and libssh logging are disabled for this connection path.
- MainWindow reuses the shared host/port controls and adds username, auth mode, and private-key path/Browse. Only host, port, username, auth mode, and key path are persisted. Passwords and private-key passphrases are never saved or payload-logged; the UI clears the entry immediately after handing the transient value to `SshSession`. SSH payload logging remains disabled.
- New host keys are shown with host, port, key type, and SHA-256 fingerprint plus an instruction to verify it through a trusted independent channel. The modeless prompt offers Reject, Trust once, and Trust and save. Credentials are requested only after the host key is accepted or matches the app-specific known-hosts file. The UI labels the remote profile `TERM=dumb` and warns that full-screen TUI compatibility is limited; it does not claim xterm compatibility.

## Host identity and secrets

- The worker uses a dedicated `ssh/known_hosts` file below `QStandardPaths::AppConfigLocation`; it does not read or modify the user's OpenSSH known-hosts file. POSIX builds apply owner-only directory/file modes. Windows uses native security APIs to set and read back a protected DACL containing only the current user SID, verifies the owner and directory child-inheritance flags, and fails closed on any mismatch. The native Windows path still requires Windows-host validation.
- A known matching key proceeds. An unknown key triggers a UI request containing host, port, key type, and SHA-256 fingerprint. The UI must offer trust once, trust and save, or reject. Trust once is memory-only. Trust and save uses libssh's known-host update API; persistence failure aborts before credentials are requested.
- Changed keys, conflicting key types, malformed/unreadable storage, and all verification errors fail closed. There is no ignore/override path. A changed key must be corrected by an explicit user/admin operation outside the connection prompt.
- Credentials are requested only after host verification. Password and private-key passphrase values are transient and never written to QSettings, payload logs, or application messages. The worker clears its byte buffer after authentication/import and frees the imported key after authentication. Qt/libssh and OS internals may create transient copies, so this is best-effort memory clearing, not a guarantee that every copy is erased.

## Queue and generation contract

- RX application storage is capped at 1 MiB. The worker reads stdout and stderr, no more than available queue space and at most 64 KiB per worker tick; when the queue is full it stops reading, allowing SSH channel flow control to backpressure the peer. MainWindow is the only RX consumer and drains at most 64 KiB per 16 ms tick into the UI-thread terminal parser. Bytes still held inside libssh/socket buffers are separate bounded protocol buffers. If a forced close discards bytes already reported available by the channel, they increase the visible RX-dropped count.
- The TX invariant is `application queue + bytes accepted by libssh but not yet flushed from its pending output <= 1 MiB`. The worker submits at most one 4 KiB application batch to `ssh_channel_write`; it retains that accepted byte count until public API `ssh_blocking_flush(session, 0)` returns `SSH_OK`, and will not submit another batch while it returns `SSH_AGAIN`. The zero timeout keeps this check nonblocking. This bounds user payload retained by the application plus libssh to 1 MiB, with at most one additional bounded packet's protocol framing. Kernel socket buffers and peer receipt acknowledgments are outside this accounting; a flushed byte is not proof the peer consumed it.
- Queue acceptance is guarded by the worker-side generation/open gate, not only facade state. Close, error, cancel, and each new generation disable sends and clear pending TX under the queue mutex; discarded queued/in-flight bytes are counted and never replayed into a later connection.
- RX queue full is backpressure, not drop-newest. Forced close/error cleanup polls and drains both stdout and stderr while preserving the 1 MiB RX cap. If known pending bytes do not fit or are discarded during cleanup, their count is added to `receivedBytesDropped()`. When a follow-up poll explicitly reports no unread bytes, any positive remainder from the previous pending count is reconciled as discarded; if that conflicts with the previous count or a poll/read error prevents reliable measurement, cleanup marks the final amount unknown. The counter never invents an unreported byte count.

## Failure behavior

Connection timeout, host-key rejection, storage failure, auth refusal, unsupported private-key format/passphrase, channel/PTY/shell rejection, read/write error, and worker scheduling failure produce an Error state with actionable non-secret guidance. Cancellation produces Cancelled. A remote EOF/close enters a dedicated draining phase and changes the facade to Closing; it retains the channel across worker ticks, alternates stdout/stderr reads within the 64 KiB/tick and 1 MiB queue bounds, and waits while the UI queue is full. It completes Disconnected only after a read returns SSH_EOF or closed/EOF polls for both streams confirm no unread libssh bytes. A drain read/poll error starts a 5-second recovery window. Successful data progress resets that window; a full RX queue suspends it, so waiting for UI consumption cannot cause a timeout. If errors persist for 5 seconds, the worker closes the channel and enters visible Error; final output may be lost and the exact byte count is unknown. Forced cleanup counts only pending bytes reported by libssh; when polling or reading prevents a reliable count, the Error message states that tail loss is possible and the exact amount is unknown. Reconnect is accepted only after the old generation is retired and the facade RX queue is drained. Pending TX is discarded on every terminal transition; callers must deliberately resend after reconnect.

## Dependency and build setup

The application requires the **shared libssh CMake target, version 0.12.2 or newer** (`find_package(libssh 0.12.2 CONFIG REQUIRED`, target `ssh`). It intentionally does not link the WindTerm-modified vendored 0.9.5 tree. The official source archive and detached signature are listed in [third-party notices](../development/third-party-notices.md). Build with `BUILD_SHARED_LIBS=ON` and `WITH_SFTP=ON` for the separate read-only browser; the SSH shell itself does not call SFTP. Disable server, GSSAPI, examples, tests, exec/proxy-command support, and optional compression when those components are not needed. Apply the SFTP packet-limit patch and follow [`sftp-browse-v1.md`](sftp-browse-v1.md). OpenSSL 1.1.1 or newer is required by the selected backend; zlib is optional when compression is disabled.

### Linux

With the official libssh 0.12.2 source extracted to `$LIBSSH_SRC` and OpenSSL development files available, verify the downloaded archive as described in [third-party notices](third-party-notices.md), then apply the repository patch at the source root. Build the patched shared library into a user-owned prefix:

```sh
sha256sum -c <<'EOF'
49560f677d96e3706a904ac2de1116e25f3680937d51e5c92198fcba4a1c1e9f  /path/to/libssh-0.12.2.tar.xz
EOF
gpg --verify /path/to/libssh-0.12.2.tar.xz.asc /path/to/libssh-0.12.2.tar.xz
cd "$LIBSSH_SRC"
git apply --unidiff-zero /path/to/WindTerm/third_party/patches/libssh-0.12.2-sftp-bounds.patch
cd -
cmake -S "$LIBSSH_SRC" -B /tmp/libssh-build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local/libssh-0.12.2" \
  -DBUILD_SHARED_LIBS=ON -DWITH_GSSAPI=OFF -DWITH_SFTP=ON \
  -DWITH_SERVER=OFF -DWITH_EXAMPLES=OFF -DWITH_NACL=OFF \
  -DWITH_ZLIB=OFF -DWITH_PCAP=OFF -DWITH_EXEC=OFF \
  -DWITH_SYMBOL_VERSIONING=OFF -DUNIT_TESTING=OFF \
  -DCLIENT_TESTING=OFF -DSERVER_TESTING=OFF
cmake --build /tmp/libssh-build --parallel
cmake --install /tmp/libssh-build
```

Then configure this app with both the platform Qt prefix and libssh prefix. For the current Linux Qt SerialPort staging module:

```sh
cmake -S . -B /tmp/serial-session-build \
  -DCMAKE_PREFIX_PATH="$HOME/.local/libssh-0.12.2;/tmp/windterm-re-tools/qtserialport-install/usr" \
  -Dlibssh_DIR="$HOME/.local/libssh-0.12.2/lib/cmake/libssh" \
  -DQt5SerialPort_DIR=/tmp/windterm-re-tools/qtserialport-install/usr/lib/x86_64-linux-gnu/cmake/Qt5SerialPort
cmake --build /tmp/serial-session-build --parallel 2
```

At runtime, ensure the loader can find the matching `libssh.so.4` and its OpenSSL runtime dependencies. The current Linux build is the only platform validated in this workspace.

### macOS

Build libssh natively with Xcode command-line tools, OpenSSL headers/libraries, and the same shared/minimal feature flags above. Verify the official source archive, apply the repository patch at the extracted source root, then set `CMAKE_INSTALL_PREFIX` to a user-owned prefix and `CMAKE_OSX_ARCHITECTURES` to the architecture(s) used by the Qt installation (for example `arm64` or `x86_64`):

```sh
shasum -a 256 -c <<'EOF'
49560f677d96e3706a904ac2de1116e25f3680937d51e5c92198fcba4a1c1e9f  /path/to/libssh-0.12.2.tar.xz
EOF
gpg --verify /path/to/libssh-0.12.2.tar.xz.asc /path/to/libssh-0.12.2.tar.xz
cd "$LIBSSH_SRC"
git apply --unidiff-zero /path/to/WindTerm/third_party/patches/libssh-0.12.2-sftp-bounds.patch
cd -
cmake -S "$LIBSSH_SRC" -B /tmp/libssh-build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local/libssh-0.12.2" \
  -DCMAKE_OSX_ARCHITECTURES="$(uname -m)" \
  -DBUILD_SHARED_LIBS=ON -DWITH_GSSAPI=OFF -DWITH_SFTP=ON \
  -DWITH_SERVER=OFF -DWITH_EXAMPLES=OFF -DWITH_NACL=OFF \
  -DWITH_ZLIB=OFF -DWITH_PCAP=OFF -DWITH_EXEC=OFF \
  -DWITH_SYMBOL_VERSIONING=OFF -DUNIT_TESTING=OFF
cmake --build /tmp/libssh-build --parallel
cmake --install /tmp/libssh-build
cmake -S . -B build-ssh \
  -Dlibssh_DIR="$HOME/.local/libssh-0.12.2/lib/cmake/libssh" \
  -DCMAKE_PREFIX_PATH="$HOME/.local/libssh-0.12.2;$QT_PREFIX"
```

Package the compatible dylib and crypto runtime according to the selected licenses. A native macOS build, signing, packaging, and runtime test remain required; Linux results do not validate them.

### Windows

Use the same architecture of MSVC, Qt 5, and libssh. For v1a, a prebuilt package without the packet-limit patch is insufficient. Starting from the signature-verified official 0.12.2 source archive recorded in [third-party notices](../development/third-party-notices.md), apply the repository patch and build a shared library with SFTP enabled:

```powershell
$expected = '49560f677d96e3706a904ac2de1116e25f3680937d51e5c92198fcba4a1c1e9f'
$actual = (Get-FileHash C:/path/to/libssh-0.12.2.tar.xz -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actual -ne $expected) { throw "Unexpected libssh archive SHA-256: $actual" }
gpg --verify C:/path/to/libssh-0.12.2.tar.xz.asc C:/path/to/libssh-0.12.2.tar.xz
Set-Location $env:LIBSSH_SRC
git apply --unidiff-zero C:/path/to/WindTerm/third_party/patches/libssh-0.12.2-sftp-bounds.patch
Set-Location -
cmake -S $env:LIBSSH_SRC -B build-libssh -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_INSTALL_PREFIX="$env:LOCALAPPDATA/libssh-0.12.2" `
  -DOPENSSL_ROOT_DIR="$env:OPENSSL_ROOT_DIR" `
  -DBUILD_SHARED_LIBS=ON -DWITH_SFTP=ON -DWITH_SERVER=OFF `
  -DWITH_GSSAPI=OFF -DWITH_EXAMPLES=OFF -DWITH_ZLIB=OFF -DWITH_PCAP=OFF `
  -DWITH_EXEC=OFF -DUNIT_TESTING=OFF -DCLIENT_TESTING=OFF -DSERVER_TESTING=OFF
cmake --build build-libssh --config Release --parallel
cmake --install build-libssh --config Release
cmake -S . -B build-ssh -DCMAKE_PREFIX_PATH="$env:LOCALAPPDATA/libssh-0.12.2;C:/Qt/5.15.2/msvc2019_64" `
  -Dlibssh_DIR="$env:LOCALAPPDATA/libssh-0.12.2/lib/cmake/libssh"
cmake --build build-ssh --config Release --parallel 2
```

Set `LIBSSH_SRC` to the extracted official source path and `OPENSSL_ROOT_DIR` to a compatible x64 OpenSSL development prefix. The SHA-256 shown above is a local calculation recorded in [third-party notices](third-party-notices.md); the detached signature is the upstream authenticity check. Confirm the signing key fingerprint against the official libssh release page before trusting it. Ensure the matching libssh/OpenSSL runtime DLLs are deployed. Native MSVC build, DLL loading, current-user DACL creation/verification, cancellation, packet-limit behavior, and PTY resize still require Windows validation.

The LGPL 2.1 obligations and release checklist are summarized in [third-party notices](../development/third-party-notices.md). The separately patched upstream libssh 0.12.2 source/build remains outside this repository; a modified libssh 0.9.5 source tree is retained at `src/libssh/` and is not linked by the app.
