# Session Catalog v1 and v2

Schema v1 stored named Serial, Raw TCP, Telnet, and SSH profiles. Schema v2 adds
Local Shell metadata (`localShell` and `workingDirectory`) while preserving
profile UUIDs and the selected profile ID. Both schemas select one profile for
the next connection; neither creates concurrent tabs or sessions.

## Storage and validation

The catalog is `profiles.json` under
`QStandardPaths::AppConfigLocation/session-catalog/`. Schema version 2 uses
stable lowercase UUID profile IDs and an explicit nullable selected profile ID.
The JSON parser accepts only documented fields for each transport. A profile
cannot contain a password, passphrase, token, or other credential field. SSH
username, auth choice, and private-key path are non-secret metadata. Local Shell
stores only a fixed shell identifier and working directory; inherited
environment values and terminal payload are not stored.

When a valid v1 catalog opens, the app first creates `profiles.json.v1.bak`
through `QSaveFile` with direct-write fallback disabled, applies the platform
private-file policy, and byte-compares the backup with the source. An existing
backup must be a regular non-symlink private file and match byte-for-byte.
Only then does a second atomic `QSaveFile` replace the catalog with schema v2.
If backup verification or replacement fails, startup fails closed and the v1
catalog remains readable. Unknown, malformed, or future schemas are never
migrated or overwritten. Migration preserves every profile ID and selection.

The file is limited to 1 MiB and 100 profiles. Profile names are limited to 128
UTF-8 bytes; serial port names to 256; hosts to 255; SSH usernames to 256; and
key paths to 4096. Network ports are 1–65535 when connecting (drafts may be
incomplete); serial baud rates must be positive signed 32-bit integers, while
data-bit, parity, stop-bit, and flow-control values use validated enums. The
host platform, adapter, or driver may reject a positive baud rate when opening
the port; the application reports that failure rather than substituting another
rate. Duplicate UUIDs and case-insensitive duplicate
names are rejected. Unknown fields, enum values, malformed JSON, bad versions,
oversized files, and a catalog file symlink are errors. On any parse/open error,
the existing bytes are retained and connection is disabled; the app does not
replace the file with an empty catalog.

Writes use `QSaveFile` with direct-write fallback disabled. A `QLockFile` is held
for the store lifetime; one process may write, while a second process is
read-only if a catalog already exists. If a catalog is absent while another
process owns the lock, startup fails closed. Linux/macOS use owner-only directory
and file permissions and verify the resulting permissions. Windows creates and
verifies a protected DACL granting access only to the current user, with child
inheritance on the catalog directory. The Windows ACL set/verify path ran during
catalog directory/file creation and commit in run #11, but the catalog vector
failed overall on that base revision, including its non-portable Qt permission
assertions. This is partial execution evidence, not accepted Windows permission
verification. The candidate's native DACL assertions still need a passing
Windows rerun; macOS also needs native acceptance.

Schema-v1 migration reads and validates the original bytes, closes the source
`QFile`, then writes schema v2 through `QSaveFile` to the same path. The exact
original bytes remain in the verified `.v1.bak` before replacement. The Windows
catalog vector checks the protected DACL, owner SID, single current-user ACE,
full access mask, and expected directory inheritance directly; Qt's
`QFileInfo::permissions()` group/other bits are not used as a Windows ACL proxy.
Migration failures print the specific open/read, ACL, backup, or commit error.

## Legacy settings migration

Existing QSettings values are read but never rewritten or removed. On first
catalog creation, legacy serial fields seed a Serial profile. Each supported
value is imported independently. Missing values use the product defaults;
nonpositive or malformed baud values and unsupported framing values use the
corresponding defaults, and an invalid port name becomes empty. The status bar
and connection summary identify each unsupported legacy field, state the
defaults were used, and direct the user to edit the profile. The original
QSettings values remain unchanged. Migration
cannot block catalog creation or the profile manager because one old serial
field is invalid.

Legacy network host/port fields did not record whether they meant Raw TCP,
Telnet, or SSH, so the profile manager requires the user to choose a transport
explicitly before importing them. SSH metadata is copied only when SSH is
selected.

The catalog records which network transports have been imported. Each successful
import and its marker are committed together; a failed write leaves legacy
settings untouched and can be retried without creating a second profile. If a
catalog is corrupt or uses a future schema, migration and connection are both
blocked until the file is repaired by the user.

## Profile and active-session behavior

The profile selector, Save Profile action, and profile manager provide create,
select, edit, rename, duplicate, and delete flows. Duplicate copies the values
but receives a new UUID; later edits are independent. The currently active
profile cannot be deleted. A missing serial device remains represented by its
saved port name and is marked unavailable; it is never silently replaced by a
different port.

Before connection, `MainWindow` captures a value snapshot of the selected
profile. Transport setup and subsequent send/receive/disconnect operations use
that snapshot and active session. Editing or selecting another profile only
changes the next-connection form. SFTP uses host, port, username, auth mode, and
key path from the active SSH snapshot, but starts its own SSH connection and
repeats host-key and credential prompts; “trust once” is not shared between the
two connections.

The catalog persists the selected ID. A missing or deleted ID becomes an
explicit no-selection state; the app never chooses another profile or connects
automatically. Unsaved form edits must be saved or discarded before changing
selection.

## Verification status and acceptance

The project-owned Qt vector executable covers transport round trips and legacy
serial field conversion/fallback,
secret-field exclusion, strict parsing, unknown/future schema rejection,
duplicate IDs/names, explicit empty selection, bounds, legacy import markers,
duplicate-copy isolation, owner-only Linux permissions, atomic replacement,
corrupt-file preservation, and a competing second store that cannot overwrite
the first writer. Schema migration vectors verify byte-exact backup, preserved
IDs/selection, atomic schema-v2 upgrade, and fail-closed behavior when an
existing backup does not match the original file.

The Linux CMake build and CTest vectors are the automated evidence for this
milestone. Manual UI acceptance still needs to verify CRUD, explicit legacy
protocol choice, failed-write retry, and the following isolation sequence: start
connection A, select or edit profile B, confirm the active connection summary,
RX, TX, and disconnect remain attached to A, disconnect, then connect B. It must
also remove a selected serial device and confirm the profile stays visible as
unavailable, with no substitution, then reattach it and confirm matching by
port name. No real serial, SSH, TCP, or Telnet peer is required for the catalog
UI checks.

Linux build and automated vectors pass. Windows run #11 on base `5b117d4` used
Windows Server 2022/MSVC and compiled the app and test targets, but CTest passed
6/8; `session-catalog-vectors` failed the v1 migration and Qt group/other
permission assertions. Candidate `e46db3d` closes the source file before the
same-path atomic migration and replaces the Windows permission proxy with a
native DACL assertion, but these changes still need a Windows rerun. Windows
ACL behavior is therefore not yet accepted; macOS build and runtime validation
are also pending. No claim is made about WindTerm profile storage or runtime
behavior.
