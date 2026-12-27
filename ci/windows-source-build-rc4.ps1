#requires -Version 5.1
param([Parameter(Mandatory=$true)][ValidateSet('Baseline','Candidate','Package')][string]$Mode)
$ErrorActionPreference = 'Stop'
$initial = Get-Location
$work = Join-Path $env:GITHUB_WORKSPACE 'source'
$checkpoints = Join-Path $env:GITHUB_WORKSPACE 'checkpoint-data'
$logs = Join-Path $env:RUNNER_TEMP 'windterm-build-evidence'
New-Item -ItemType Directory -Path $logs | Out-Null
function Tool([string]$Name, [string]$Program, [string[]]$Arguments) {
    Write-Host "START $Name"
    # Native tools often write ordinary progress to stderr on Windows.
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $global:LASTEXITCODE = -1
    try {
        & $Program @Arguments 2>&1 | ForEach-Object { $_.ToString() } | Tee-Object -FilePath "$logs\$Name.log"
        $exit = $global:LASTEXITCODE
    } finally { $ErrorActionPreference = $prev }
    if ($exit -ne 0) { throw "$Name exit $exit" }
    Write-Host "PASS $Name"
}
function Assert-Tap([string]$Name,[int]$Count) {
    $tap=Get-Content -LiteralPath "$logs\$Name.log" -Raw
    foreach($line in @("# tests $Count","# pass $Count",'# fail 0','# skipped 0')) {
        if($tap -notmatch ('(?m)^'+[regex]::Escape($line)+'\r?$')) { throw "$Name missing required TAP summary: $line" }
    }
    Write-Host "PASS $Name exact TAP $Count/$Count, zero fail/skip"
}
function Pin([string]$File,[string]$Hash) {
    if ((Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash -ne $Hash) { throw "SHA256 mismatch: $File" }
}
try {
    Set-Location $checkpoints
    $checkpoint=(git.exe rev-parse HEAD).Trim()
    if($LASTEXITCODE -ne 0 -or $checkpoint -ne '7b6175de224e7c9dd766aa52c561afac700012ab'){throw 'Wrong revised public checkpoint commit'}
    if(git.exe status --porcelain){throw 'Revised checkpoint checkout is not clean'}
    Write-Host "CHECKPOINT=$checkpoint"
    $patches=[ordered]@{
      '00-existing-tabby-serial.patch'='d106e4954be11e922432f0ff0e50616ef3506f08d576d1218d35e6a2e74c1010'
      '10-windows-ui.patch'='d3f2ecd9e227071aed26ffd02ab53e58abca183987b317094a2638eaccb6d419'
      '11-windows-ui-tests.patch'='e48c7e51cd287d2d730e474e81abca3cea214b6e41841192e9f1fc40dee65e3f'
      '20-serial-lifecycle.patch'='e223a6f5b661e939dd9339de075dce9c2c55127900d9814195898a18bbbac261'
      '30-xmodem-recording-integration.patch'='778b528332f4cdd9df19fbae486165e20314ab31bb251e09617592330d466c8f'
      '40-serial-hotunplug-baud.patch'='0d086c8f44526003c409f3419107311b5b4e2902eca79c4d2bdc134a027cc2d7'
      '50-serial-config-integrity.patch'='845a95249ac89b34adfce7a292484e5e77038842ed7d280ba5b2d4089409b2f3'
      '60-experimental-privacy.patch'='72ca3e64607d6b2f28e2d2b1fa7b25e7e939a0b9eea761d701642a6e490583aa'
      '70-normal-bootstrap-template.patch'='15f7050a47334605b62b5aaff88f008eac4d2cc4d87a31c36ed1c713a10c032d'
    }
    Set-Location $work
    $base = (git.exe rev-parse HEAD).Trim()
    if ($LASTEXITCODE -ne 0 -or $base -ne '4f0654da4b95ed5b68a34abd09e15d268535c82d') { throw 'Wrong Tabby base' }
    if ((git.exe write-tree).Trim() -ne '6cc2002569a05bbf7855532ee6b005f9c908292d') { throw 'Wrong upstream tree' }
    if (git.exe status --porcelain) { throw 'Source checkout is not clean' }
    $tag = (git.exe describe --tags --abbrev=40).Trim()
    if ($LASTEXITCODE -ne 0 -or $tag -notmatch '^v[0-9]+\.[0-9]+\.[0-9]+(?:-[0-9]+-g[0-9a-f]{40})?$') { throw 'Missing valid upstream version tag ancestry' }
    Write-Host "SOURCE=$base DESCRIBE=$tag"
    foreach ($file in $patches.Keys) {
        $patch = Join-Path "$checkpoints\patches" $file
        Pin $patch $patches[$file]
        Tool "check-$file" git.exe @('apply','--check','--index',$patch)
        Tool "apply-$file" git.exe @('apply','--index',$patch)
        if ($Mode -eq 'Baseline') { break }
    }
    $expected = if($Mode -eq 'Baseline') {'af834fd8d6e7e9274c7652be888b24960f677c1c'} else {'ce2ff9b0880fa961433806ec5c46c7f37cf50dfc'}
    $tree=(git.exe write-tree).Trim()
    if ($LASTEXITCODE -ne 0 -or $tree -ne $expected) { throw "Wrong reconstructed $Mode tree $tree" }
    if($Mode -ne 'Baseline'){
        Pin (Join-Path $work 'tabby-serial/tests/serialIntegratedStress.test.cjs') '910ab6ebe8cb24f86d21a533f4211a1cec063a2b6d3293edd861585837000530'
        Pin (Join-Path $work 'tabby-serial/tests/serialConfigStress.test.cjs') 'ed86a9f7288f51b9cce4fee90349823ec6df06071da0da8010b87eb4506e3efb'
        Pin (Join-Path $work 'tabby-core/test/experimentalPrivacy.test.mjs') 'e107c19a609e99032dc3ea32e616552541ad730dd2fc4a17adeb31faf37be548'
        Pin (Join-Path $work 'tabby-serial/test/serialLogSettings.template.test.mjs') 'd4a5c995ac46a420a728b919bd5c0aea1c313a1072dc46d5103fc68f7bdc57ca'
    }
    Tool source-diff-check git.exe @('diff','--cached','--check')
    "MODE=$Mode TREE=$tree DESCRIBE=$tag UPSTREAM=$base CHECKPOINT=$checkpoint" | Set-Content -LiteralPath "$logs\source.txt" -Encoding UTF8
    # Only build-process adaptation to ensure nested Yarn installs are frozen.
    # Product code and all dependency locks are left unchanged.
    $nested='scripts/install-deps.mjs'
    $before=Get-Content -LiteralPath $nested -Raw
    $needle='yarn install --force --network-timeout 1000000'
    if ([regex]::Matches($before,[regex]::Escape($needle)).Count -ne 3) { throw 'Nested install script drift' }
    [IO.File]::WriteAllText((Join-Path $work $nested),$before.Replace($needle,'yarn install --force --frozen-lockfile --network-timeout 1000000'),[Text.UTF8Encoding]::new($false))
    (git.exe diff -- $nested) | Set-Content -LiteralPath "$logs\build-only-frozen-install.diff" -Encoding UTF8
    $env:RUST_TARGET_TRIPLE='x86_64-pc-windows-msvc'
    $env:ARCH='x64'
    $env:REV='4'
    $env:npm_config_msvs_version='2022'
    $env:CSC_IDENTITY_AUTO_DISCOVERY='false'
    foreach($name in 'SM_KEYPAIR_ALIAS','SM_CODE_SIGNING_CERT_SHA1_HASH','KEYGEN_TOKEN','CSC_LINK','WIN_CSC_LINK','CSC_NAME','WIN_CSC_NAME','GH_TOKEN','GITHUB_TOKEN','SENTRY_AUTH_TOKEN'){
      [Environment]::SetEnvironmentVariable($name,$null,'Process')
    }
    Tool node-version node.exe @('--version')
    Tool rust-version rustc.exe @('-vV')
    $tools=Join-Path $env:RUNNER_TEMP 'windterm-ci-tools'
    Tool tools npm.cmd @('install','--prefix',$tools,'--no-audit','--no-fund','yarn@1.22.22','node-gyp@10.2.0')
    $env:Path="$tools\node_modules\.bin;$env:Path"
    $env:npm_config_node_gyp="$tools\node_modules\node-gyp\bin\node-gyp.js"
    $yarn="$tools\node_modules\.bin\yarn.cmd"
    Tool yarn-version $yarn @('--version')
    Tool dependencies $yarn @('--frozen-lockfile','--network-timeout','1000000')
    # Electron 43 defers downloading the executable; stage1 exposed that
    # npm/yarn success alone is not evidence of a usable Electron binary.
    $electronInstaller=Join-Path $work 'node_modules\.bin\install-electron.cmd'
    if (!(Test-Path -LiteralPath $electronInstaller -PathType Leaf)) { throw 'Electron package installer missing' }
    Tool electron-install $electronInstaller @()
    # Verify the upstream C++ patch is present in the installed source and
    # explicitly rebuild it from source (stock N-API prebuild is insufficient).
    # The locked 11.0.3 npm tar already ships the Unicode change. Its
    # serialport_win.h differs from the patch's exact target by one known
    # trailing space only, causing git apply --reverse --check to reject.
    # Check entire canonical Git blobs, not a fuzzy hunk or a few symbols.
    $verifyPatch=Join-Path $work '.mark42-serial-source-check.cjs'
    @'
const fs=require('node:fs'), crypto=require('node:crypto'), path=require('node:path');
const target=path.resolve('app/node_modules/@serialport/bindings-cpp/src');
const blob=b=>crypto.createHash('sha1').update('blob '+b.length+'\0').update(b).digest('hex');
const expected={
  'serialport_win.cpp':'910023ea3c8692fb9cefda92aad5ca9d163b02b2',
  'serialport_win.h':'739b5ddeba2dd02d456a9739748be8d41fe5a813'
};
for(const [file,want] of Object.entries(expected)){
  let b=Buffer.from(fs.readFileSync(path.join(target,file),'utf8').replace(/\r\n/g,'\n'),'utf8');
  const actual=blob(b);
  if(file==='serialport_win.h'&&actual==='b5357373830f3705a892907c0e18e7e87bbb266a'){
    const source=b.toString('utf8'), from='ListBaton"), \n';
    if(source.split(from).length!==2)throw Error('Unexpected locked header whitespace');
    b=Buffer.from(source.replace(from,'ListBaton"),\n'),'utf8');
  }
  const canonical=blob(b);
  if(canonical!==want)throw Error(file+' actual='+actual+' canonical='+canonical+' expected='+want);
  console.log(file+' exact canonical Git blob '+canonical+' (installed '+actual+')');
}
console.log('Locked upstream serial Unicode patch source PASS');
'@ | Set-Content -LiteralPath $verifyPatch -Encoding ASCII
    try { Tool serial-patch-check node.exe @($verifyPatch) }
    finally { Remove-Item -LiteralPath $verifyPatch -Force }
    $rebuildProbe=Join-Path $work '.mark42-rebuild.mjs'
    $abiProbe=Join-Path $work '.mark42-electron-check.cjs'
    $launchProbe=Join-Path $work '.mark42-electron-launch.cjs'
    @'
import path from 'node:path'
import { rebuild } from '@electron/rebuild'
let found=false,done=false
const task=rebuild({buildPath:path.resolve('app'),electronVersion:'43.7.0',arch:'x64',force:true,onlyModules:['@serialport/bindings-cpp'],buildFromSource:true})
task.lifecycle.on('module-found',name=>{ console.log('module-found',name); if(name==='@serialport/bindings-cpp')found=true })
task.lifecycle.on('module-done',name=>{ console.log('module-done',name); if(name==='@serialport/bindings-cpp')done=true })
await task
if(!found||!done)throw Error('Patched serial binding was not rebuilt')
'@ | Set-Content -LiteralPath $rebuildProbe -Encoding ASCII
    @'
const assert=require('node:assert/strict');
const {createRequire}=require('node:module');
const path=require('node:path');
const req=createRequire(path.resolve('app/package.json'));
const {SerialPort}=req('serialport');
const russh=req('russh');
(async()=>{
  assert.equal(process.arch,'x64');
  assert.equal(process.versions.electron,'43.7.0');
  assert.equal(typeof russh.SSHClient.connect,'function');
  assert.ok(Array.isArray(await SerialPort.list()));
  const natives=Object.keys(require.cache).filter(p=>p.endsWith('.node'));
  assert.ok(natives.some(p=>p.endsWith('russh.win32-x64-msvc.node')));
  assert.ok(natives.some(p=>p.includes('bindings-cpp')&&/build[\\/]Release/i.test(p)), 'rebuilt serial source binding not loaded');
  console.log('Electron patched serial and russh runtime PASS');
})().catch(e=>{console.error(e);process.exitCode=1});
'@ | Set-Content -LiteralPath $abiProbe -Encoding ASCII
    @'
const {spawnSync}=require('node:child_process');
const env={...process.env,ELECTRON_RUN_AS_NODE:'1'};
delete env.RUST_TARGET_TRIPLE;
const p=spawnSync(require('electron'),['.mark42-electron-check.cjs'],{env,encoding:'utf8',windowsHide:true,timeout:30000});
process.stdout.write(p.stdout||'');
process.stderr.write(p.stderr||'');
if(p.error)throw p.error;
if(p.status!==0||!(p.stdout||'').split(/\r?\n/).includes('Electron patched serial and russh runtime PASS'))throw Error('Electron runtime gate exit='+p.status);
'@ | Set-Content -LiteralPath $launchProbe -Encoding ASCII
    try {
      Tool serial-rebuild node.exe @($rebuildProbe)
      Tool electron-runtime node.exe @($launchProbe)
    } finally { Remove-Item -LiteralPath $rebuildProbe,$abiProbe,$launchProbe -Force }
    $lockChanges=@(git.exe diff --name-only | Where-Object {$_ -match '(?:^|/)yarn\.lock$'})
    if ($lockChanges.Count) { throw 'Dependency installation unexpectedly changed tracked lockfiles' }
    $env:NODE_PATH="$work\app\node_modules"
    Tool payload-test node.exe @('--experimental-strip-types','--test','--test-reporter=tap','tabby-serial/test/serialPayload.test.ts')
    Assert-Tap payload-test 11
    Tool ssh-unit $yarn @('run','test:ssh-term')
    Assert-Tap ssh-unit 31
    if($Mode -ne 'Baseline'){
      Tool candidate-tests node.exe @('--experimental-strip-types','--import','./scripts/test-register.mjs','--test','--test-reporter=tap','tabby-core/test/closePreparation.test.ts','tabby-core/test/profileTreeWorkbench.test.mjs','tabby-serial/test/dailySessionLog.test.ts','tabby-serial/tests/serialLifecycle.test.cjs','tabby-serial/tests/xmodemRecovery.test.mjs','tabby-serial/tests/xmodemSerialIntegration.test.cjs','tabby-serial/tests/serialIntegratedStress.test.cjs','tabby-serial/tests/serialConfigStress.test.cjs','tabby-core/test/experimentalPrivacy.test.mjs')
      Assert-Tap candidate-tests 124
      # Reuse the actual frozen upstream Pug and Angular compiler, not a
      # text-only template regex. This is an independent 2-case TAP group.
      $compilerProbe=Join-Path $work '.mark42-template-deps.mjs'
      @'
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {VERSION} from '@angular/compiler'
const require=createRequire(import.meta.url)
assert.equal(VERSION.full,'15.2.10')
assert.equal(require('pug/package.json').version,'3.0.4')
console.log('Locked actual Pug 3.0.4 and Angular compiler 15.2.10')
'@ | Set-Content -LiteralPath $compilerProbe -Encoding ASCII
      try { Tool template-deps node.exe @($compilerProbe) }
      finally { Remove-Item -LiteralPath $compilerProbe -Force }
      Tool template-compiler node.exe @('--test','--test-reporter=tap','tabby-serial/test/serialLogSettings.template.test.mjs')
      Assert-Tap template-compiler 2
      # Independent Python xmodem interoperability was already cloud-tested;
      # the harness hardcodes python3, so do not report it as Windows pass.
    }
    Tool webpack $yarn @('run','build')
    'Native dependencies, tests and the Angular/Electron webpack source build passed. No installer, GUI or physical-device acceptance.' | Add-Content -LiteralPath $env:GITHUB_STEP_SUMMARY -Encoding UTF8
    if($Mode -ne 'Package'){return}
    # Only later candidate packaging phase reaches this point.
    $vswhere=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs=& $vswhere -latest -products '*' -version '[17.0,18.0)' -requires Microsoft.Component.MSBuild Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
    if(!$vs){throw 'Missing VS2022 v143'}
    $msbuild="$vs\MSBuild\Current\Bin\MSBuild.exe"
    $kits=(Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots').KitsRoot10.TrimEnd('\')
    $sdk=Get-ChildItem "$kits\Include" -Directory -Filter '10.*' | Where-Object {(Test-Path "$($_.FullName)\um\Windows.h") -and (Test-Path "$kits\Lib\$($_.Name)\um\x64\kernel32.lib") -and (Test-Path "$kits\Lib\$($_.Name)\ucrt\x64\ucrt.lib")} | Sort-Object {[version]$_.Name} -Descending | Select-Object -First 1
    if(!$sdk){throw 'Missing Windows SDK'}
    Invoke-WebRequest -UseBasicParsing -Uri 'https://aka.ms/vs/17/release/vc_redist.x64.exe' -OutFile 'build\vc_redist.exe' -TimeoutSec 300
    $sig=Get-AuthenticodeSignature 'build\vc_redist.exe'
    if($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation(,|$)'){throw 'Invalid Microsoft redist signature'}
    Get-FileHash 'build\vc_redist.exe' | Out-File "$logs\redist-hash.txt"
    Tool uac $msbuild @('tabby-uac\UAC.sln','/p:Configuration=Release','/p:Platform=x64','/p:PlatformToolset=v143',"/p:WindowsTargetPlatformVersion=$($sdk.Name)",'/verbosity:minimal')
    $helper=Get-ChildItem tabby-uac -Recurse -File -Filter UAC.exe | Where-Object FullName -Match '\\Release\\' | Select-Object -First 1
    if(!$helper){throw 'UAC.exe missing'}
    Copy-Item $helper.FullName extras\UAC.exe -Force
    $prepackage='scripts/prepackage-plugins.mjs'
    $source=Get-Content -LiteralPath $prepackage -Raw
    $needle='yarn install --force --production'
    if([regex]::Matches($source,[regex]::Escape($needle)).Count -ne 1){throw 'Prepackage script drift'}
    [IO.File]::WriteAllText((Join-Path $work $prepackage),$source.Replace($needle,'yarn install --force --frozen-lockfile --production'),[Text.UTF8Encoding]::new($false))
    (git.exe diff -- $prepackage) | Set-Content -LiteralPath "$logs\build-only-prepackage.diff" -Encoding UTF8
    Tool prepackage node.exe @('scripts/prepackage-plugins.mjs')
    Tool package node.exe @('scripts/build-windows.mjs')
    $out=Join-Path $env:RUNNER_TEMP 'windterm-unsigned-packages'
    New-Item -ItemType Directory -Path $out | Out-Null
    $setup=@(Get-ChildItem dist -File -Filter 'tabby-*-setup-x64.exe' | Where-Object Length -GT 0)
    $portable=@(Get-ChildItem dist -File -Filter 'tabby-*-portable-x64.zip' | Where-Object Length -GT 0)
    if($setup.Count -ne 1 -or $portable.Count -ne 1){throw 'Expected exactly one installer and portable ZIP'}
    Copy-Item $setup[0].FullName $out
    $target=Join-Path $out ($portable[0].BaseName+'-with-crt.zip')
    Copy-Item $portable[0].FullName $target
    $crt=Get-ChildItem "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT" -Directory | Sort-Object {[version]$_.Parent.Parent.Name} -Descending | Select-Object -First 1
    if(!$crt){throw 'Missing VS2022 x64 CRT'}
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip=[IO.Compression.ZipFile]::Open($target,[IO.Compression.ZipArchiveMode]::Update)
    try{
      if(!$zip.GetEntry('Tabby.exe')){throw 'Missing Tabby.exe'}
      foreach($dll in 'vcruntime140.dll','vcruntime140_1.dll','msvcp140.dll'){
        foreach($entry in @($zip.Entries | Where-Object FullName -eq $dll)){$entry.Delete()}
        [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip,(Join-Path $crt.FullName $dll),$dll) | Out-Null
      }
    }finally{$zip.Dispose()}
    # Preserve the exact upstream copyright/license and bundled Clink notices
    # alongside the unsigned package. Do not rewrite the package binaries.
    $noticeFiles=[ordered]@{
      'LICENSE'=@('LICENSE-Tabby.txt','ac295694b9f56e90dce3cf58313ed891d0bd9178adec02d8503a0c07d9d34c68')
      'extras/clink/LICENSE'=@('LICENSE-Clink-GPLv3.txt','5f631fae467c82b8cd28fd1ec425c816895a35f9d94e36bee0e0164570e8e0f6')
      'extras/clink/CHANGES'=@('CHANGES-Clink.txt','79329e83a3a13526fbab8036d039ea87aa0e60f256f021b42736d4e7c48e3f7c')
    }
    foreach($src in $noticeFiles.Keys){
      $from=Join-Path $work $src
      $to=Join-Path $out ($noticeFiles[$src][0])
      Pin $from ($noticeFiles[$src][1])
      Copy-Item -LiteralPath $from -Destination $to
      Pin $to ($noticeFiles[$src][1])
    }
    @"
Experimental independent Tabby-derived Windows terminal candidate (not an official Tabby or WindTerm release).
Original pinned Tabby source (MIT): https://github.com/Eugeny/tabby/tree/$base
Public derivative source patches: https://github.com/CoderLeoX/WindTerm/tree/$checkpoint
Exact reconstructed source tree: $tree
Bundled Clink v1.7.6 source (GPLv3): https://github.com/chrisant996/clink/tree/d9907d63aa0badd094043e71daae2269c81d0ac2
The accompanying exact upstream Tabby MIT text and Clink license/CHANGES are retained; Electron/Chromium notices remain in their archive.
Unsigned engineering candidate for isolated evaluation only; no formal release and no assurance of legal compliance.
"@ | Set-Content -LiteralPath "$out\NOTICE.txt" -Encoding ASCII
    Get-ChildItem $out -File | ForEach-Object { $hash=Get-FileHash $_.FullName -Algorithm SHA256; "$($hash.Hash.ToLowerInvariant())  $($_.Name)" } | Set-Content "$out\SHA256SUMS" -Encoding ASCII
    'Unsigned installer and portable archive staged as Actions artifacts only. Existing app identity is Tabby; do not install over another Tabby instance. No release or GUI/physical acceptance.' | Add-Content -LiteralPath $env:GITHUB_STEP_SUMMARY -Encoding UTF8
} finally { Set-Location $initial }
