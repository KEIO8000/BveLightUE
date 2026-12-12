# Puts together the release (docs/DISTRIBUTION.md §2.6-2.7), without NVIDIA DLSS:
#   <Out>\BveLightUE-<version>\
#       d3d9.dll, BveLightUESettings.dll, bvelightue.ini, bvelightue-rules.ini   (for BVE's folder)
#       amd_fidelityfx_loader_dx12.dll, amd_fidelityfx_framegeneration_dx12.dll   (AMD's, FSR frame generation; next to d3d9.dll)
#       BveLightUE\    the Unreal Engine application built without DLSS (tools\ue5\package.ps1 -NoDLSS), with the
#                      Visual C++ runtime's installers in BveLightUE\Engine\Extras\Redist\en-us (checked below)
#       README.md, LICENSE, docs\   the release documents (release\ of the development repository)
#       licenses\      the licence texts of the engine's parts that are in BveLightUE\ (from the engine), and
#                      AMD's two (release\licenses-extra\: FSR plug-in, FidelityFX SDK binary licence)
#   <Out>\BveLightUE-<version>.zip  the same, for GitHub's Releases
# The user copies the content into the folder of BveTs.exe. The ini's [UE] Path is relative
# (BveLightUE\BveLightUE.exe, read from d3d9.dll's folder: main.cpp).
# Left out of the application: what a local run or the build leaves (Saved\: logs with this PC's paths and
# user name, crash settings), debug files (*.pdb, the staging manifests), the Direct3D debug layer and the
# Vulkan debug layers (the application draws with Direct3D 12). No Streamline / DLSS / NGX DLL either. AMD's
# DLLs (FSR) are in: the two of frame generation next to d3d9.dll and the application's own under Plugins\FSR
# (AMD's FidelityFX SDK binary licence; its text goes to licenses\).
# The finished folder is checked for NVIDIA DLSS files and for this PC's paths and names.
# First build what goes in:
#   src\BveLightUE\build.ps1 -NoDeploy        d3d9.dll and BveLightUESettings.dll into src\BveLightUE\build
#   tools\ue5\package.ps1 -NoDLSS -Config Shipping   the application into ue5\BveLightUE\Saved\StagedNoDLSSShipping
# -Build runs both first.
param(
    [string]$Out = '',     # default: ue5\BveLightUE\Saved\Dist (ignored by git)
    # Shipping (from 0.2.1): Development builds carry Unreal Insights' trace control, which listens on
    # TCP 1985 of every network interface, so Windows asked users to let the application through the
    # firewall (docs/OPEN_ISSUES.md). Shipping has no trace and no UE log; the support log is d3d9.dll's
    # (BveLightUELogs). The tests use the Development build (Saved\StagedBuilds).
    [string]$Config = 'Shipping',
    [switch]$Build
)
$ErrorActionPreference = 'Stop'
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$proj = Join-Path $repo 'ue5\BveLightUE'
if (-not $Out) { $Out = Join-Path $proj 'Saved\Dist' }
$cfgPart = if ($Config -ne 'Development') { $Config } else { '' }
$staged = Join-Path $proj "Saved\StagedNoDLSS$cfgPart"
$bin = Join-Path $repo 'src\BveLightUE\build'
# the documents: release\ in the development repository, the repository's own top folder in the public one
$docs = if (Test-Path (Join-Path $repo 'release\README.md')) { Join-Path $repo 'release' } else { $repo }
if (-not $env:UE_ROOT) { throw 'set the environment variable UE_ROOT to the Unreal Engine folder (the licence texts are taken from it)' }
$licSrc = Join-Path $env:UE_ROOT 'Engine\Source\ThirdParty\Licenses'

# the version: the same text in d3d9.dll (common.h) and the application (DefaultGame.ini)
$verCpp = [regex]::Match((Get-Content -Raw (Join-Path $repo 'src\BveLightUE\src\common.h')), 'kProductVersion = "([^"]+)"').Groups[1].Value
$verUe = [regex]::Match((Get-Content -Raw (Join-Path $proj 'Config\DefaultGame.ini')), '(?m)^ProjectVersion=(\S+)').Groups[1].Value
if (-not $verCpp -or $verCpp -ne $verUe) { throw "the versions differ: common.h '$verCpp', DefaultGame.ini '$verUe'" }

if ($Build) {
    & (Join-Path $repo 'src\BveLightUE\build.ps1') -NoDeploy
    if ($LASTEXITCODE) { throw "build.ps1 failed ($LASTEXITCODE)" }
    & (Join-Path $repo 'tools\ue5\package.ps1') -NoDLSS -Config $Config
    if ($LASTEXITCODE) { throw "package.ps1 -NoDLSS failed ($LASTEXITCODE)" }
}

foreach ($f in "$bin\d3d9.dll", "$bin\BveLightUESettings.dll") {
    if (-not (Test-Path $f)) { throw "missing $f - run src\BveLightUE\build.ps1 -NoDeploy first" }
}
# the staged root holds the Windows folder (or is that folder itself): the launcher marks it
$launcher = Get-ChildItem -Path $staged -Filter 'BveLightUE.exe' -Recurse -Depth 2 -ErrorAction SilentlyContinue |
    Where-Object { $_.Directory.FullName -notmatch 'Binaries' } | Select-Object -First 1
if (-not $launcher) { throw "no application without DLSS under $staged - run tools\ue5\package.ps1 -NoDLSS -Config $Config first" }

$name = "BveLightUE-$verCpp"
$dest = Join-Path $Out $name
$zip = "$dest.zip"
if ((Test-Path $dest) -or (Test-Path $zip)) { throw "$dest or its zip exists already - remove it or give another -Out" }
New-Item -ItemType Directory -Force $dest | Out-Null
Copy-Item "$bin\d3d9.dll", "$bin\BveLightUESettings.dll" $dest
Copy-Item (Join-Path $repo 'src\BveLightUE\bvelightue-rules.ini') $dest
# AMD's FidelityFX DLLs for FSR frame generation (d3d9.dll loads them from its own folder): the copies the
# staged application holds under Plugins\FSR
$ffxDir = Join-Path $launcher.Directory.FullName 'BveLightUE\Plugins\FSR\Binaries\Win64'
foreach ($f in 'amd_fidelityfx_loader_dx12.dll', 'amd_fidelityfx_framegeneration_dx12.dll') {
    $p = Join-Path $ffxDir $f
    if (-not (Test-Path -LiteralPath $p)) { throw "missing $p - the staged application has no FSR plug-in (ue5\BveLightUE\Plugins\FSR); see docs\FSR.md" }
    Copy-Item -LiteralPath $p $dest
}

# the settings file: the relative path to the application. (The developer's keys - [Render] CompareKey,
# [Export] Key, [Phase0] DumpKey - are 0 in the source file and in d3d9.dll's defaults since 2026-12-11.)
$ini = Get-Content -Raw -Encoding utf8 (Join-Path $repo 'src\BveLightUE\bvelightue.ini')
$set = { param($text, $section, $key, $value)
    $re = "(?ms)(^\[$section\][^\[]*?^)$key=[^\r\n]*"
    if ($text -notmatch $re) { throw "no [$section] $key in bvelightue.ini" }
    [regex]::Replace($text, $re, "`${1}$key=$value") }
$ini = & $set $ini 'UE' 'Path' 'BveLightUE\BveLightUE.exe'
foreach ($k in @('Render', 'CompareKey'), @('Export', 'Key'), @('Phase0', 'DumpKey')) {
    if ($ini -notmatch "(?ms)^\[$($k[0])\][^\[]*?^$($k[1])=0[ \t]*\r?$") { throw "[$($k[0])] $($k[1]) is not 0 in bvelightue.ini - the developer's keys stay off in a release" }
}
[IO.File]::WriteAllText((Join-Path $dest 'bvelightue.ini'), $ini, (New-Object Text.UTF8Encoding $true))

# the application, without what does not belong in a release
$app = Join-Path $dest 'BveLightUE'
& robocopy $launcher.Directory.FullName $app /E /NFL /NDL /NJH /NJS /NP `
    /XD Saved GPUDumpViewer Vulkan `
    /XF *.pdb Manifest_*.txt d3d12SDKLayers.dll | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy of the application failed ($LASTEXITCODE)" }

# the Visual C++ runtime's installers (docs/DISTRIBUTION.md §3.1), staged by package.ps1 (-prereqs): the launcher
# BveLightUE.exe offers to run BveLightUE\Engine\Extras\Redist\en-us\vc_redist.x64.exe (vc_redist.arm64.exe on an ARM
# PC) when the PC's runtime is older than it needs, and the install steps (README, USER_GUIDE.md) tell the user to
# run the same file first. Each must be there, be the engine's own file byte for byte (Microsoft allows passing it on
# only unmodified), carry Microsoft's valid signature, and not be older than the launcher requires: 14.50.35719, the
# version the launcher of UE 5.8 compares the registry's Runtimes\x64 (\arm64) against (the engine's own installer is
# exactly that version; a newer engine may raise both).
$redistMin = [version]'14.50.35719.0'
foreach ($r in 'vc_redist.x64.exe', 'vc_redist.arm64.exe') {
    $p = Join-Path $app "Engine\Extras\Redist\en-us\$r"
    $e = Join-Path $env:UE_ROOT "Engine\Extras\Redist\en-us\$r"
    if (-not (Test-Path -LiteralPath $p)) { throw "missing $p - package the application again with tools\ue5\package.ps1 (it stages the runtime's installer with -prereqs)" }
    if (-not (Test-Path -LiteralPath $e)) { throw "the engine has no $e to compare with" }
    if ((Get-FileHash -LiteralPath $p).Hash -ne (Get-FileHash -LiteralPath $e).Hash) { throw "$p is not the engine's file $e - package the application again" }
    $vi = (Get-Item -LiteralPath $p).VersionInfo
    $v = [version]::new($vi.FileMajorPart, $vi.FileMinorPart, $vi.FileBuildPart, $vi.FilePrivatePart)
    if ($v -lt $redistMin) { throw "$p is version $v, older than the launcher requires ($redistMin)" }
    $sig = Get-AuthenticodeSignature -LiteralPath $p
    if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch '^CN=Microsoft Corporation,') { throw "$p has no valid Microsoft signature ($($sig.Status))" }
    Write-Host "checked: $r $v, the engine's file, signed by Microsoft"
}

# documents
Copy-Item (Join-Path $docs 'README.md'), (Join-Path $docs 'LICENSE') $dest
Copy-Item (Join-Path $docs 'docs') (Join-Path $dest 'docs') -Recurse
# licence texts of the engine's parts in the application (docs/THIRD_PARTY_NOTICES.md §2.2)
$lic = Join-Path $dest 'licenses'
New-Item -ItemType Directory -Force $lic | Out-Null
foreach ($l in 'AgilitySDK_v1.618.5.license', 'DirectML_v1.15.4.license', 'oneTBB_LICENSE.txt', 'MsQuic_License.txt',
               'Onnxruntime_v1.24.1.license', 'libOgg_v1.3.5.LICENSE.txt', 'libvorbis_v1.3.7.LICENSE.txt',
               'Freetype2.14.1_License.TXT', 'NVIDIA Aftermath SDK_v2025.5.0.251114 (a5c10ac5-23d6-4a87-9630-a522f9e02023).license') {
    $src = Join-Path $licSrc $l
    if (-not (Test-Path -LiteralPath $src)) { throw "licence text not found in the engine: $src" }
    Copy-Item -LiteralPath $src $lic
}

# AMD's licence texts (FSR plug-in: MIT; FidelityFX SDK DLLs: binary licence that asks to be reproduced)
foreach ($l in 'AMD_FSR_Unreal_plugin_LICENSE.txt', 'AMD_FidelityFX_SDK_binary_license.txt') {
    $src = Join-Path $docs "licenses-extra\$l"
    if (-not (Test-Path -LiteralPath $src)) { throw "licence text not found: $src" }
    Copy-Item -LiteralPath $src $lic
}

# checks: the application where the ini points, nothing of NVIDIA's DLSS, nothing of this PC
if (-not (Test-Path (Join-Path $app 'BveLightUE.exe'))) { throw 'the application launcher is not where bvelightue.ini points' }
$nv = Get-ChildItem -Path $dest -Recurse -File | Where-Object { $_.Name -match '^(nvngx.*|sl\..*)\.dll$' -or $_.FullName -match '\\Plugins\\DLSS\\' }
if ($nv) { $nv | ForEach-Object { Write-Host "ERROR: NVIDIA DLSS file in the release: $($_.FullName)" }; throw 'NVIDIA DLSS files found' }
$leftovers = Get-ChildItem -Path $dest -Recurse -Force | Where-Object { $_.Name -in @('Saved') -or $_.Extension -eq '.pdb' }
if ($leftovers) { $leftovers | ForEach-Object { Write-Host "ERROR: left over: $($_.FullName)" }; throw 'debug or local files in the release' }
# this PC's paths and names: the repository's folder, the user's profile and name, the engine's folder, and
# any more given in the environment variable BVELIGHTUE_SCAN_EXTRA (separated by ';', e.g. the test data's folders)
$extra = if ($env:BVELIGHTUE_SCAN_EXTRA) { $env:BVELIGHTUE_SCAN_EXTRA -split ';' } else { @() }
. (Join-Path $PSScriptRoot 'scan-needles.ps1')
$needles = @(Get-ScanWords (@($repo, $env:USERPROFILE, $env:USERNAME, $env:COMPUTERNAME, $env:UE_ROOT) + $extra))
# each needle as the bytes it has in UTF-8 and in UTF-16, in either case (scan-needles.ps1)
$patterns = foreach ($n in $needles) { [regex]::new((ConvertTo-ScanPattern $n)) }
$found = @()
foreach ($f in Get-ChildItem -Path $dest -Recurse -File) {
    $text = Read-ScanText $f.FullName
    for ($i = 0; $i -lt $needles.Count; $i++) {
        if ($patterns[$i].IsMatch($text)) { $found += "$($f.FullName): $($needles[$i])" }
    }
    $text = $null
}
if ($found) { $found | ForEach-Object { Write-Host "ERROR: this PC's path or name in the release: $_" }; throw 'personal paths or names found' }

Compress-Archive -Path (Join-Path $dest '*') -DestinationPath $zip -CompressionLevel Optimal
$size = (Get-ChildItem -Path $dest -Recurse -File | Measure-Object Length -Sum).Sum / 1MB
Write-Host ("release {0}: {1} ({2:N0} MB), {3} ({4:N0} MB); no NVIDIA DLSS files, no paths or names of this PC" -f `
    $verCpp, $dest, $size, $zip, ((Get-Item $zip).Length / 1MB))
exit 0  # robocopy leaves 1 (files copied) in LASTEXITCODE
