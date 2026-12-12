# Windows x64 runtime package v1

This is a clean-room package layout for the current application. It does not
claim to reproduce WindTerm's installer, directory layout, defaults, or
runtime behavior. The native workflow uses its existing Windows Server 2022,
MSVC x64, Qt 5.15.2, and patched shared libssh 0.12.2 build chain. The
workflow installs the pinned `qtbase`, `qtserialport`, and `qttools` archives;
[Qt's deployment documentation](https://doc.qt.io/archives/qt-5.15/windows-deployment.html)
places `windeployqt` under `QTDIR/bin`. The
package script searches only beneath the resolved `QtRoot` and requires one
unambiguous `windeployqt.exe` match.

## Package contents

`scripts/package-windows-x64.ps1` installs the Release application to a fresh
staging directory, runs Qt 5.15 `windeployqt --release --compiler-runtime`,
places `serial-session.exe` at the package root, copies the exact
workflow-built `ssh.dll`, verifies the executable, required Qt modules,
Windows platform plugin, the `vc_redist.x64.exe` Microsoft Visual C++ runtime
installer emitted by `windeployqt`, and libssh DLL, then creates a ZIP. If the
target machine lacks the x64 Visual C++ runtime, run
`vc_redist.x64.exe /install /passive /norestart` from an elevated PowerShell
before the application; UAC elevation may be required. To check for an
existing installation, use 64-bit PowerShell and inspect the `Installed` and
`Version` values under
`HKLM:\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64`:

```powershell
$runtime = Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64' -ErrorAction SilentlyContinue
$runtime.Installed -eq 1
$runtime.Version
```

Microsoft documents this redistributable as the recommended central deployment
path and maintains binary compatibility across the v14 toolsets
([Microsoft deployment guidance](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files?view=msvc-170)).
The smoke test does not install the redistributable; the hosted runner already
has the MSVC runtime available. The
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

Windows run [#52](https://github.com/CoderLeoX/WindTerm/actions/runs/48984592907)
on Windows Server 2022 built the application target successfully, but package
staging stopped before deployment: the workflow installed `qtbase` and
`qtserialport`, while its archive listing also showed `qttools`; `windeployqt`
was therefore absent from the expected Qt root. The workflow installed
`qmake.exe` at `D:\a\_temp\Qt\5.15.2\msvc2019_64\bin\qmake.exe` and reported
that root as `QT_INSTALL_PREFIX`; its aqt command omitted `qttools`. The next
candidate adds that pinned archive and resolves the tool beneath `QtRoot`.
Run #52 did not reach startup smoke, create the ZIP, or run CTest. Run [#53](https://github.com/CoderLeoX/WindTerm/actions/runs/48986769535)
on the same runner built the application, installed `qttools`, found
`bin\windeployqt.exe` beneath `QtRoot`, and completed Qt deployment. Staging
then stopped because the packaging script expected loose `vcruntime140.dll`
and `msvcp140.dll`; the observed Qt deployment instead included
`vc_redist.x64.exe`, the documented MSVC runtime deployment form for this
kit. This follow-up validates that installer and tells local users when to run
it. Run #53 stopped before startup smoke, ZIP creation, or CTest; this candidate
has not been natively rerun. Linux is a helper build/test target;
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
