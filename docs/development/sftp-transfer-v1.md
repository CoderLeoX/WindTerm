# SFTP Transfer v1

## Scope and ownership

This is an original, single-file transfer feature for the app's separate SFTP connection. It supports one regular file upload or download at a time. The SFTP worker exclusively owns its SSH/SFTP session, remote file handle, and transfer calls. The shell worker and terminal thread remain independent. Local file reads/writes and remote SFTP calls run on the SFTP worker; the UI receives throttled progress and completion signals. Transfer payloads are never passed to the terminal parser or payload logger.

Only SFTP protocol version 3 is accepted. No SCP, directory transfer, recursion, user rename/delete, chmod, permissions, resume, or concurrent transfers are provided. Symlinks and non-regular sources are rejected. Local SSH credentials are transient and follow the separate SFTP host-key/auth flow documented in [SFTP browser v1a](sftp-browse-v1.md).

## Bounds and operation state

- One task at a time, one 64 KiB data block at a time. Blocking `sftp_read()` and `sftp_write()` are called in the worker thread; partial positive writes advance within the same block. There is no application transfer queue and no AIO state machine.
- Maximum file size is 8 GiB. Upload size is sampled from a regular local file before transfer; a short read or an extra byte after the sampled size fails the upload. Download requires a regular remote file with a known size; early EOF and an extra byte after the sampled size both fail the download. This detects size changes, not same-size content mutation.
- The total transfer budget is 24 hours, checked between local and remote operations. Each blocking SFTP request uses the existing 10-second absolute packet deadline; it is an idle/request bound, not an independent hard-cancel mechanism. A synchronous OS file operation can itself delay the next deadline check.
- Progress is emitted at most about every 200 ms, plus initial/final updates. A user cancellation sets an atomic operation token from the UI thread. The worker checks it after the current local or SFTP operation returns. It cannot interrupt a running driver/filesystem call or revoke a server operation already in progress. Near the final publish operation, a cancellation racing after the final check may arrive too late to prevent publication.
- A broken/ambiguous SFTP response is never retried. The independent SFTP session is discarded. Healthy, complete SFTP status errors can leave it available for another operation. During application shutdown the worker must finish or return from its current call before its thread exits; DNS and local OS file I/O are outside the SFTP packet deadline guarantees.

## Upload contract

1. The local source must be a regular file no larger than 8 GiB. Its UTF-8 basename becomes the remote leaf name; the remote directory and filename remain byte paths. NUL, empty, `.`, `..`, `/`, and `\\` leaves are rejected. Names are at most 4 KiB and complete paths at most 16 KiB.
2. The worker inspects the destination using `LSTAT`. A present destination always requires a separate explicit overwrite confirmation. If overwrite was confirmed but the server does not advertise SFTP v3 `posix-rename@openssh.com` version `1`, the operation is rejected before creating a temporary file. An absent destination uses no-replace publication even if the user previously selected an overwrite-capable action elsewhere.
3. The worker creates a random same-directory temporary path with `O_CREAT | O_EXCL`, mode `0600`, then writes bounded blocks. It closes the temporary file successfully before publication.
4. Default publication calls the patched `sftp_rename_no_replace()`: it sends only the standard SFTP v3 `SSH_FXP_RENAME` request, with no overwrite flag and no POSIX extension fallback. If the target appears concurrently, publication fails and the new target is not replaced. Explicitly confirmed overwrite calls `sftp_rename_replace()`, which sends `posix-rename@openssh.com` only and fails if that extension is unavailable. The old target is never removed before a rename.
5. **Upload linearization point:** the server's successful reply to the selected rename operation makes the final path visible. Cancellation before that request leads to best-effort temporary cleanup; cancellation once the publish request has started cannot roll back a successful server rename.

On a healthy connection, failed/cancelled uploads close the remote handle and attempt one `UNLINK` of the temporary path. Cleanup is best effort. If the stream is broken, times out, or its response is ambiguous, the app sends no further `CLOSE`, `UNLINK`, or retry. It locally releases the abandoned libssh file wrapper and destroys the independent SFTP session. If the final rename request was sent but no complete server status arrived, publication outcome is explicitly **unknown**: the final path may already exist or may have replaced the previous file. The UI reports both final and temporary path identities as raw-byte hex and asks the user to inspect the remote directory before retrying. Other ambiguous upload failures report the temporary path as possibly remaining. A complete server status rejection is reported as a failed publication; cleanup is attempted only while the stream is known healthy.

## Download contract

1. Only a regular remote file with a known size and at most 8 GiB is accepted. The selected row's raw name bytes, not its display text, form the remote path.
2. A local destination that exists (including a symlink entry) requires explicit confirmation before the worker starts. Download writes to `QSaveFile` with direct-write fallback disabled. A destination that appears during the transfer is rechecked before commit and normally causes publication to be refused. The existing destination remains intact unless the completed temporary file is committed.
3. Short positive reads continue at the returned byte count. A zero read before the initial size is reached is treated as the remote file shrinking. After exactly the sampled size, a one-byte probe must return EOF; an additional byte means the remote file grew. Neither case commits the local file.
4. The remote handle must close successfully and the local `QSaveFile::commit()` must succeed before success is reported.
5. **Download linearization point:** successful `QSaveFile::commit()` publishes the new local file. If another process replaces the destination after confirmation but before commit, commit may replace the path's then-current contents according to the platform's atomic-replace semantics. For a destination initially absent, there remains a small race between the final existence check and commit. These races are not locked out by v1. With direct-write fallback disabled, a failed write/close/commit cancels the temporary write and preserves the old destination.

## Error and status rules

Validation/open errors leave the corresponding destination unchanged. A local source read error, local temporary write error, or cancellation can preserve the SFTP session if the last remote response was complete; upload cleanup is still attempted when safe. Any file-handle `CLOSE` failure retires the separate session so an untracked remote handle is not reused. A packet timeout, malformed response, or any SFTP error that cannot be shown to be a complete server status also breaks and retires the session. The app never retries a request after an ambiguous result. A failed upload may leave a remote temporary file; a failed download does not publish its local temporary file. The browser displays byte counts and the specific operation result, and disables navigation/second operations while a transfer is active.

The app does not promise server crash durability or cross-server rename atomicity beyond the semantics the server provides for the selected rename request. The POSIX extension is an explicit server capability gate, not a universal guarantee about remote storage hardware.

## libssh patch and API checks

[`third_party/patches/libssh-0.12.2-sftp-bounds.patch`](../../third_party/patches/libssh-0.12.2-sftp-bounds.patch) adds:

- `sftp_rename_no_replace()`: SFTP v3 standard RENAME only, no overwrite flag or extension fallback.
- `sftp_rename_replace()`: SFTP v3 POSIX rename extension only; no delete-then-rename fallback.
- `sftp_file_release_local()`: frees only the local `sftp_file` name/handle/wrapper allocations and emits no network request. It is reserved for abandoned handles on a broken stream; a healthy path uses `sftp_close()`.

These functions do not change public struct layouts. The app's CMake compile/link gate checks their exported prototypes alongside the existing bounded-I/O and packet-cap APIs. A project-owned local API vector exercises local-only release and verifies null-session, non-v3, and missing-extension rejection without a network channel. Protocol semantics for successful v3 rename requests require authorized SFTP interoperability checks; they are not proven by compilation or that local vector.

## Verification boundary

- Patch replay: the repository patch passed `git apply --unidiff-zero --check` and was applied to a fresh extraction of the official libssh 0.12.2 archive (local SHA-256 recorded in [third-party notices](third-party-notices.md)); the patched source tree showed the expected changes. Shared libssh builds passed with `WITH_SFTP=ON` both `WITH_SERVER=OFF` and `WITH_SERVER=ON`.
- Linux application validation passed with CMake's libssh API/ABI compile-link check and `cmake --build /tmp/serial-session-build -j2`. `ctest --test-dir /tmp/serial-session-build --output-on-failure` passed all 3 project targets, including the local SFTP API vector. `git diff --check` passed after the final build.
- The API vector checks local-only handle release and no-network rejection for invalid rename preconditions. It does not exercise successful rename packets or file transfers.
- Authorized protocol interoperability must verify SFTP v3 no-replace when a target appears concurrently, POSIX overwrite capability gating, server-denied operations, short reads/writes, size change detection, cancellation, timeout cleanup, and residual temporary path reporting. No SFTP peer was connected for this milestone.
- GUI acceptance must verify explicit local/remote overwrite prompts, progress/cancel behavior, and that a failed download preserves an existing local file. The application was not launched for GUI acceptance in this milestone.
- Windows and macOS native builds and runtime checks remain required. This Linux implementation/build cannot establish their file-replacement, file-dialog, or runtime-library behavior.
- No WindTerm 2.7.0 sample is involved in this implementation. This is a project-side transfer design, not a claim about WindTerm internals; application-wide clean-room authorship has not been independently established by source comparison.
