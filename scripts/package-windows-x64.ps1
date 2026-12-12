[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$BuildDirectory,
    [Parameter(Mandatory = $true)][string]$QtRoot,
    [Parameter(Mandatory = $true)][string]$LibsshBin,
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [switch]$StartupSmokeTest
)

$ErrorActionPreference = 'Stop'

function Require-Directory([string]$Path, [string]$Name) {
    if (-not (Test-Path -LiteralPath $Path -PathType Container)) {
        throw "$Name directory does not exist."
    }
}

Require-Directory $BuildDirectory 'Build'
Require-Directory $QtRoot 'Qt'
Require-Directory $LibsshBin 'libssh runtime'

$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
$qt = (Resolve-Path -LiteralPath $QtRoot).Path
$libssh = (Resolve-Path -LiteralPath $LibsshBin).Path
$output = [IO.Path]::GetFullPath($OutputDirectory)
if (Test-Path -LiteralPath $output) {
    if (@(Get-ChildItem -LiteralPath $output -Force).Count -ne 0) {
        throw 'Refusing to overwrite a non-empty package output directory.'
    }
} else {
    New-Item -ItemType Directory -Path $output -Force | Out-Null
}

$stage = Join-Path $output 'WindTerm'
if (Test-Path -LiteralPath $stage) { throw 'Package staging directory already exists.' }
New-Item -ItemType Directory -Path $stage -Force | Out-Null

cmake --install $build --config Release --prefix $stage
if ($LASTEXITCODE -ne 0) { throw 'Installing the Release application into the package stage failed.' }

$installedExe = Join-Path $stage 'bin\serial-session.exe'
if (-not (Test-Path -LiteralPath $installedExe -PathType Leaf)) { throw 'Installed application executable is missing.' }
$exe = Join-Path $stage 'serial-session.exe'
Move-Item -LiteralPath $installedExe -Destination $exe
Remove-Item -LiteralPath (Join-Path $stage 'bin') -Recurse -Force
$qtPrefix = $qt.TrimEnd([IO.Path]::DirectorySeparatorChar, [IO.Path]::AltDirectorySeparatorChar) + [IO.Path]::DirectorySeparatorChar
$deployTools = @(Get-ChildItem -LiteralPath $qt -Filter 'windeployqt.exe' -File -Recurse -ErrorAction Stop)
$deployTools = @($deployTools | Where-Object {
    $resolvedTool = (Resolve-Path -LiteralPath $_.FullName).Path
    $resolvedTool.StartsWith($qtPrefix, [StringComparison]::OrdinalIgnoreCase)
})
if ($deployTools.Count -ne 1) {
    throw "Expected exactly one windeployqt.exe inside QtRoot; found $($deployTools.Count)."
}
$windeployqt = (Resolve-Path -LiteralPath $deployTools[0].FullName).Path
$relativeDeployTool = $windeployqt.Substring($qtPrefix.Length)
"QT_WINDEPLOYQT_RELATIVE_PATH=$relativeDeployTool"

& $windeployqt --release --compiler-runtime --dir $stage $exe
if ($LASTEXITCODE -ne 0) { throw 'windeployqt failed to deploy Qt libraries, platform plugin, and MSVC runtime.' }

$sshDll = Join-Path $libssh 'ssh.dll'
if (-not (Test-Path -LiteralPath $sshDll -PathType Leaf)) { throw 'Patched libssh runtime ssh.dll is missing.' }
Copy-Item -LiteralPath $sshDll -Destination (Join-Path $stage 'ssh.dll')

$requiredFiles = @(
    'serial-session.exe', 'Qt5Core.dll', 'Qt5Gui.dll', 'Qt5Widgets.dll',
    'Qt5Network.dll', 'Qt5SerialPort.dll', 'ssh.dll', 'vc_redist.x64.exe',
    'platforms\qwindows.dll'
)
foreach ($relative in $requiredFiles) {
    $path = Join-Path $stage $relative
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required runtime file is missing from the package: $relative"
    }
}

$repoRoot = Split-Path $PSScriptRoot -Parent
Copy-Item -LiteralPath (Join-Path $repoRoot 'docs\development\third-party-notices.md') `
    -Destination (Join-Path $stage 'THIRD-PARTY-NOTICES.md')
Copy-Item -LiteralPath (Join-Path $repoRoot 'docs\development\source-provenance-ledger.md') `
    -Destination (Join-Path $stage 'SOURCE-PROVENANCE.md')
@('Launch serial-session.exe from this folder.',
  'Keep the runtime DLLs and platforms folder alongside the executable.',
  'If the Microsoft Visual C++ x64 runtime is missing, open an elevated PowerShell here and run: .\vc_redist.x64.exe /install /passive /norestart',
  'To check it, query HKLM\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64 and inspect Version.') |
    Set-Content -LiteralPath (Join-Path $stage 'START-HERE.txt') -Encoding UTF8

$commit = 'unknown'
try { $commit = (git -C $repoRoot rev-parse HEAD).Trim() } catch { }
$version = 'unknown'
try { $version = (& (Join-Path $qt 'bin\qmake.exe') -query QT_VERSION).Trim() } catch { }
@(
    'WindTerm Windows x64 runtime staging',
    "Source commit: $commit",
    "Qt version: $version",
    'Architecture: x64',
    'Configuration: Release',
    'Qt deployment: windeployqt --release --compiler-runtime',
    'MSVC runtime prerequisite: vc_redist.x64.exe (run only if the x64 runtime is absent)',
    'libssh runtime: patched shared libssh 0.12.2 (ssh.dll)',
    'OpenSSL: statically linked into workflow-built libssh; verify this for other builds.',
    'This staging process does not publish or upload the package.'
) | Set-Content -LiteralPath (Join-Path $stage 'PACKAGE-MANIFEST.txt') -Encoding UTF8

if ($StartupSmokeTest) {
    if (-not $env:RUNNER_TEMP) { throw 'The isolated startup smoke test requires RUNNER_TEMP.' }
    $scratch = Join-Path $env:RUNNER_TEMP ('windterm-package-smoke-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $scratch | Out-Null
    $startInfo = [Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = $exe
    $startInfo.WorkingDirectory = $stage
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    $startInfo.Environment.Clear()
    $startInfo.Environment['SystemRoot'] = $env:SystemRoot
    $startInfo.Environment['WINDIR'] = $env:SystemRoot
    $startInfo.Environment['PATH'] = "$stage;$(Join-Path $env:SystemRoot 'System32');$env:SystemRoot"
    $startInfo.Environment['TEMP'] = $scratch
    $startInfo.Environment['TMP'] = $scratch
    $startInfo.Environment['USERPROFILE'] = $scratch
    $startInfo.Environment['APPDATA'] = (Join-Path $scratch 'AppData\Roaming')
    $startInfo.Environment['LOCALAPPDATA'] = (Join-Path $scratch 'AppData\Local')
    foreach ($name in @('QT_PLUGIN_PATH', 'QT_QPA_PLATFORM_PLUGIN_PATH', 'QT_QPA_PLATFORM', 'OPENSSL_CONF')) {
        [void]$startInfo.Environment.Remove($name)
    }

    $process = [Diagnostics.Process]::new()
    $started = $false
    $stdoutDrain = $null
    $stderrDrain = $null
    try {
        $process.StartInfo = $startInfo
        if (-not $process.Start()) { throw 'Packaged application process did not start.' }
        $started = $true
        # Drain both redirected pipes concurrently and discard their contents. A
        # noisy or blocked child must not fill a pipe and look alive by accident.
        $stdoutDrain = $process.StandardOutput.BaseStream.CopyToAsync([IO.Stream]::Null)
        $stderrDrain = $process.StandardError.BaseStream.CopyToAsync([IO.Stream]::Null)
        if (-not $process.WaitForInputIdle(5000)) {
            if ($process.HasExited) {
                throw "Packaged application exited before becoming GUI-idle (code=$($process.ExitCode))."
            }
            throw 'Packaged application did not reach GUI input-idle within five seconds.'
        }
        $process.Refresh()
        if ($process.HasExited) {
            throw "Packaged application exited during startup smoke (code=$($process.ExitCode))."
        }
        if ($process.MainWindowHandle -eq [IntPtr]::Zero) {
            throw 'Packaged application reached GUI idle without a main window.'
        }
        if (-not $process.CloseMainWindow()) {
            throw 'Packaged application main window did not accept a close request.'
        }
        if (-not $process.WaitForExit(3000)) {
            throw 'Packaged application main window did not close within three seconds.'
        }
        if (-not $stdoutDrain.Wait(3000) -or -not $stderrDrain.Wait(3000)) {
            throw 'Packaged application output pipes did not drain after exit.'
        }
        'PACKAGE_STARTUP_SMOKE=GUI_IDLE_MAIN_WINDOW_CLOSED'
    } finally {
        if ($started -and -not $process.HasExited) {
            $process.Kill()
            if (-not $process.WaitForExit(5000)) { throw 'Packaged application remained running after bounded smoke-test cleanup.' }
        }
        if ($stdoutDrain) { [void]$stdoutDrain.Wait(3000) }
        if ($stderrDrain) { [void]$stderrDrain.Wait(3000) }
        $process.Dispose()
        Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue
    }
}

$zipPath = Join-Path $output 'WindTerm-windows-x64.zip'
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zipPath -CompressionLevel Optimal
if (-not (Test-Path -LiteralPath $zipPath -PathType Leaf)) { throw 'Runtime package archive was not created.' }
"PACKAGE_DIRECTORY=$stage"
"PACKAGE_ARCHIVE=$zipPath"
'WINDOWS_PACKAGE_RESULT=PASS'
