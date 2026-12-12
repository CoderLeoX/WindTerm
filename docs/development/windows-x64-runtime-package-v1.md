# Windows x64 runtime package v1

This is a clean-room package layout for the current application. It does not
claim to reproduce WindTerm's installer, directory layout, defaults, or
runtime behavior. The native workflow uses its existing Windows Server 2022,
MSVC x64, Qt 5.15.2, and patched shared libssh 0.12.2 build chain.

## Package contents

`scripts/package-windows-x64.ps1` installs the Release application to a fresh
staging directory, runs Qt 5.15 `windeployqt --release --compiler-runtime`,
places `serial-session.exe` at the package root, copies the exact
workflow-built `ssh.dll`, verifies the executable, required
Qt modules, Windows platform plugin, MSVC runtime DLLs, and libssh DLL, then creates a ZIP. The
staged runtime includes third-party notices and the source provenance ledger.
The workflow's OpenSSL build uses static libraries for libssh, so the package
does not copy OpenSSL DLLs; the script records this assumption and is not a
general packager for other dependency builds.

The optional startup smoke test launches the staged executable with `PATH`
restricted to the package directory and Windows system directories, with Qt
plugin override variables removed. It drains and discards stdout/stderr
concurrently, waits up to five seconds for the GUI thread to become input-idle,
requires a main-window handle, then requests close and requires the process to
exit within three seconds. This catches early exit, a blocked output pipe, and
some startup hangs; it is still not GUI interaction, connection, serial
hardware, installation, signing, or clean consumer-machine acceptance. The workflow package ZIP is created only in the
runner's temporary directory and is not uploaded as an artifact. A local run
without `-StartupSmokeTest` leaves the ZIP in the requested output directory.

## Workflow

Dispatch `windows-native-validation.yml` with the fixed choice
`windows-x64-package-v1`. It builds only the `serial-session` application
target, stages and startup-smoke-tests the runtime directory, and leaves CTest
`NOT_RUN`. The ordinary `full` choice continues to build all targets and run
all 26 registered Windows tests, including the two historical ConPTY tests.
Earlier runs show both ConPTY tests failing; this package candidate has not
rerun them.

## Status and release limits

This candidate has not yet run on Windows. Linux is a helper build/test target;
the actual x64 staging and startup check must be validated by the native fixed
workflow choice. The current repository does not yet pin a final release
license/compliance selection, sign binaries, or publish packages. Do not
describe this staging bundle as a release until the native check and the
third-party source/license inventory are complete. macOS is outside the
current Linux/Windows delivery scope.

## Local Windows use

From a Windows x64 PowerShell session with the application and dependency
builds available, create a private ZIP without running the runner-only startup
smoke test:

```powershell
pwsh -File .\scripts\package-windows-x64.ps1 `
  -BuildDirectory .\build-windows `
  -QtRoot C:\Qt\5.15.2\msvc2019_64 `
  -LibsshBin C:\deps\libssh-install\bin `
  -OutputDirectory .\dist\windows-x64
```

The output path must be absent or empty. The ZIP and expanded runtime remain
in that local directory for private use; the script does not upload them.
