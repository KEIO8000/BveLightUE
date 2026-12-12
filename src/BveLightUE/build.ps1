# Builds BveLightUE as d3d9.dll (x64) and the settings window, and copies them into BVE's folder (-GameDir)
param(
    [switch]$NoDeploy,
    # where BVE is (BveTs.exe): the built files are copied there unless -NoDeploy is given. Default: the
    # environment variable BVELIGHTUE_GAME_DIR, else the folder BveTs6 at the top of this repository
    [string]$GameDir = $env:BVELIGHTUE_GAME_DIR,
    [switch]$SlDevelopment,  # deploy the development Streamline DLLs (logging, on-screen hints) instead of the production ones
    # the NVIDIA Streamline SDK (MIT licence; https://github.com/NVIDIA-RTX/Streamline, a release's folder with
    # include\sl.h): only its headers are needed to build. Default: the environment variable STREAMLINE_SDK,
    # else what -DlssPluginZip unpacked into build\streamline before, else the headers kept in the repository
    # for the application's BveDLSS plug-in (ue5\BveLightUE\Plugins\BveDLSS\Source\ThirdParty\Streamline, no DLLs).
    [string]$StreamlineSdk = $env:STREAMLINE_SDK,
    # optional, for tests with frame generation: the NVIDIA DLSS plug-in for Unreal Engine (its zip, under NVIDIA's
    # licence). Its Streamline headers and DLLs are unpacked once into build\streamline and deployed with d3d9.dll.
    [string]$DlssPluginZip = $env:BVELIGHTUE_DLSS_PLUGIN_ZIP,
    # AMD FSR frame generation: the folder with amd_fidelityfx_loader_dx12.dll and amd_fidelityfx_framegeneration_dx12.dll
    # (AMD's binary licence; the FidelityFX SDK's Kits\FidelityFX\signedbin). Default: the environment variable
    # BVELIGHTUE_FFX_DLLS, else the application's FSR plug-in (ue5\BveLightUE\Plugins\FSR\Binaries\Win64) when it
    # is there. Only deployed: the headers to build with are in third_party\ffx (MIT).
    [string]$FfxDlls = $env:BVELIGHTUE_FFX_DLLS
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$out = Join-Path $root 'build'
New-Item -ItemType Directory -Force $out | Out-Null

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio with C++ tools not found' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'

# The shader source lives in src\shaders.h, as raw strings. Most of it is compiled at run time with
# d3dcompiler_47 (shader model 5.0). The variants with ray tracing need shader model 6.6, so they are
# compiled here with dxc and embedded as bytecode.
$sdkBin = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory |
    Where-Object { (Test-Path "$($_.FullName)\x64\dxc.exe") -and (Test-Path "$($_.FullName)\x64\fxc.exe") } |
    Sort-Object Name -Descending | Select-Object -First 1
if (-not $sdkBin) { throw 'dxc.exe and fxc.exe (Windows SDK) not found' }
$dxc = "$($sdkBin.FullName)\x64\dxc.exe"
$fxc = "$($sdkBin.FullName)\x64\fxc.exe"
$text = [IO.File]::ReadAllText("$root\src\shaders.h")
# writes the text of the raw strings R"<delim>( ... )<delim>" to build\<file>, one after the other (each
# delimiter appears once in shaders.h; a long shader is split into adjacent literals, the compiler's limit)
function Save-ShaderText([string[]]$delims, [string]$file) {
    $sb = [Text.StringBuilder]::new()
    foreach ($delim in $delims) {
        $open = "R`"$delim("
        $a = $text.IndexOf($open)
        $b = $text.IndexOf(")$delim`"")
        if ($a -lt 0 -or $b -lt $a) { throw "shaders.h: the raw string $delim was not found" }
        # (a delimiter opened twice would leave the rest out: a string in pieces gives each piece its own)
        if ($text.IndexOf($open, $a + 1) -ge 0 -or $text.IndexOf(")$delim`"", $b + 1) -ge 0) { throw "shaders.h: the raw string $delim is there more than once" }
        $a += $open.Length
        [void]$sb.Append($text.Substring($a, $b - $a))
    }
    [IO.File]::WriteAllText("$out\$file", $sb.ToString())
}
Save-ShaderText 'HLSL' 'ffp.hlsl'
Save-ShaderText 'AO' 'ao.hlsl'
foreach ($s in @(@('vs_6_6', 'VSMain', 'ffp_vs_rt.h', 'g_ffpVsRt', 'ffp.hlsl'), @('ps_6_6', 'PSMain', 'ffp_ps_rt.h', 'g_ffpPsRt', 'ffp.hlsl'),
                 @('vs_6_6', 'VSFull', 'ao_vs.h', 'g_aoVs', 'ao.hlsl'), @('ps_6_6', 'PSAo', 'ao_ps.h', 'g_aoPs', 'ao.hlsl'))) {
    & $dxc -nologo -T $s[0] -E $s[1] -D BL_RT=1 -O3 -Fh "$out\$($s[2])" -Vn $s[3] "$out\$($s[4])" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "shader compilation failed ($($s[1]))" }
}
# The run-time shaders, compiled here as well, only as a check: fxc is the same compiler as d3dcompiler_47,
# so a shader error fails the build instead of BVE at start-up (where it leaves no Direct3D 12 picture, or
# no picture of the application). Entry points, targets and optimisation as at run time
# (compileShader in d3dutil.cpp and its callers in the renderer's files and glassgpu.cpp: no defines, /O3); the
# bytecode is not kept. fullscreen.hlsl is the `#include` of the full-screen passes (at run time served from
# memory by ShaderIncludes in d3dutil.cpp, as are glasswiper.hlsl and glasscb.hlsl); fxc finds them next to
# the including file.
Save-ShaderText 'FULL' 'fullscreen.hlsl'
Save-ShaderText 'POST' 'post.hlsl'
Save-ShaderText @('GLASS', 'GLASS2') 'glass.hlsl'   # (kGlassShader: one C++ string in two pieces, joined in this order)
# glasswiper.hlsl, the wiper mask of the rain on the glass and the map's place on the picture, is a file of its own: the DLL compiles it as C++
# (src\glasswater.cpp includes it) and serves the same text to the glass shader's `#include`, as a string
# constant (glasswiper_hlsl.h, kHlslGlassWiper: wiper-header.ps1, which the test of the card's
# half uses as well); a copy next to glass.hlsl for the check below
& "$root\wiper-header.ps1" -Out $out
Copy-Item "$root\src\glasswiper.hlsl" "$out\glasswiper.hlsl" -Force
# glasscb.hlsl, the table of the glass shader's constants, is read by the C++ compiler from src\ (shaders.h makes
# the structs, the dump's names and the text served at run time from it); a copy next to glass.hlsl for the check
Copy-Item "$root\src\glasscb.hlsl" "$out\glasscb.hlsl" -Force
Save-ShaderText 'FG' 'fg.hlsl'
Save-ShaderText 'LB' 'label.hlsl'
foreach ($s in @(@('vs_5_0', 'VSMain', 'ffp.hlsl'), @('ps_5_0', 'PSMain', 'ffp.hlsl'),
                 @('vs_5_0', 'VSFull', 'post.hlsl'), @('ps_5_0', 'PSBright', 'post.hlsl'), @('ps_5_0', 'PSDown', 'post.hlsl'),
                 @('ps_5_0', 'PSUp', 'post.hlsl'), @('ps_5_0', 'PSCopy', 'post.hlsl'), @('ps_5_0', 'PSAoBlur', 'post.hlsl'),
                 @('ps_5_0', 'PSComposite', 'post.hlsl'),
                 @('vs_5_0', 'VSFull', 'glass.hlsl'), @('ps_5_0', 'PSGlass', 'glass.hlsl'),
                 @('ps_5_0', 'PSRainStamp', 'glass.hlsl'), @('vs_5_0', 'VSRainStrip', 'glass.hlsl'), @('ps_5_0', 'PSRainStrip', 'glass.hlsl'),
                 @('ps_5_0', 'PSRainMerge', 'glass.hlsl'), @('ps_5_0', 'PSRainFinal', 'glass.hlsl'),
                 @('vs_5_0', 'VSWipeStamp', 'glass.hlsl'), @('ps_5_0', 'PSWipeStamp', 'glass.hlsl'), @('ps_5_0', 'PSWipeBand', 'glass.hlsl'),
                 @('ps_5_0', 'PSBlades', 'glass.hlsl'), @('ps_5_0', 'PSGlassMotion', 'glass.hlsl'), @('ps_5_0', 'PSBladeMotion', 'glass.hlsl'),
                 @('vs_5_0', 'VSFull', 'fg.hlsl'), @('ps_5_0', 'PSMotion', 'fg.hlsl'), @('ps_5_0', 'PSUi', 'fg.hlsl'),
                 @('vs_5_0', 'VSLabel', 'label.hlsl'), @('ps_5_0', 'PSLabel', 'label.hlsl'))) {
    & $fxc /nologo /T $s[0] /E $s[1] /O3 "$out\$($s[2])" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "run-time shader check failed ($($s[2]) $($s[1]))" }
}

# NVIDIA Streamline (DLSS frame generation): headers from -StreamlineSdk, from build\streamline (unpacked from
# -DlssPluginZip; not part of the sources: NVIDIA's DLLs are under NVIDIA's licence) or from the repository.
# Nothing is downloaded.
$sl = Join-Path $out 'streamline'
$slZip = $DlssPluginZip
# the same headers kept in the repository for the application's own DLSS plug-in (MIT; no DLLs there)
$slRepo = Join-Path $root '..\..\ue5\BveLightUE\Plugins\BveDLSS\Source\ThirdParty\Streamline'
$slBinRoot = $null
if (-not $StreamlineSdk -and -not (Test-Path "$sl\include\sl.h") -and -not $slZip -and (Test-Path "$slRepo\include\sl.h")) {
    $StreamlineSdk = [IO.Path]::GetFullPath($slRepo)
}
if ($StreamlineSdk) {
    # the SDK as released on GitHub: include\ and bin\x64\
    if (-not (Test-Path "$StreamlineSdk\include\sl.h")) { throw "no include\sl.h in the Streamline SDK folder $StreamlineSdk" }
    $sl = $StreamlineSdk
    $slBinRoot = Join-Path $StreamlineSdk 'bin\x64'
} elseif (-not (Test-Path "$sl\include\sl.h") -or -not (Test-Path "$sl\bin\sl.interposer.dll")) {
    if (-not $slZip -or -not (Test-Path $slZip)) { throw "Streamline headers missing: give -StreamlineSdk <folder of the Streamline SDK> (https://github.com/NVIDIA-RTX/Streamline) or set STREAMLINE_SDK" }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead((Resolve-Path $slZip))
    try {
        foreach ($e in $z.Entries) {
            $t = $null
            if ($e.FullName -like 'Plugins/StreamlineCore/Source/ThirdParty/Streamline/include/*.h') { $t = "$sl\include\$($e.Name)" }
            elseif ($e.FullName -match '^Plugins/StreamlineCore/Binaries/ThirdParty/Win64/(development/)?(sl\.(interposer|common|dlss_g|reflex|pcl)|nvngx_dlssg)\.dll$') {
                $t = if ($Matches[1]) { "$sl\bin\development\$($e.Name)" } else { "$sl\bin\$($e.Name)" }
            }
            if ($t) { New-Item -ItemType Directory -Force (Split-Path $t) | Out-Null; [IO.Compression.ZipFileExtensions]::ExtractToFile($e, $t, $true) }
        }
    } finally { $z.Dispose() }
    Write-Host "unpacked Streamline into $sl"
}

$sources = @('main.cpp', 'd3d9proxy.cpp', 'device.cpp', 'devicetest.cpp', 'title.cpp', 'd3dx_hooks.cpp', 'mirror.cpp',
             'renderer12.cpp', 'renderer_glass.cpp', 'renderer_fg.cpp', 'renderer_post.cpp', 'renderer_label.cpp', 'd3dutil.cpp', 'glassgpu.cpp', 'exporter.cpp',
             'uelink.cpp', 'uelink_mesh.cpp', 'uelink_lights.cpp', 'uelink_dump.cpp', 'uelink_sun.cpp', 'uelink_release.cpp', 'uetrack.cpp',
             'lamps.cpp', 'lampcorpus.cpp', 'glasswater.cpp', 'glassparts.cpp', 'scenario.cpp', 'atshook.cpp', 'panel.cpp', 'clrhost.cpp',
             'streamline.cpp', 'ffxframegen.cpp', 'gpuadapter.cpp') | ForEach-Object { "`"$root\src\$_`"" }
$cl = "cl /nologo /LD /O2 /EHsc /std:c++17 /MT /W3 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /utf-8 /I`"$out`" /I`"$sl\include`" /I`"$root\third_party\ffx`" " +
      "/Fo`"$out\\`" /Fe`"$out\d3d9.dll`" $($sources -join ' ') " +
      "/link /DEF:`"$root\d3d9.def`" user32.lib ole32.lib d3d12.lib dxgi.lib d3dcompiler.lib"

cmd /c "`"$vcvars`" >nul && $cl"
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
Write-Host "built: $out\d3d9.dll"

# The settings window (C# WinForms, src\BveLightUESettings). d3d9.dll loads it into BVE's own .NET runtime
# (src\clrhost.cpp). It is compiled with the C# compiler of the .NET Framework that comes with Windows.
$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
if (-not (Test-Path $csc)) { throw "csc.exe of the .NET Framework 4 not found: $csc" }
$cs = Join-Path $root '..\BveLightUESettings'
& $csc /nologo /target:library /optimize+ /codepage:65001 /warn:4 "/out:$out\BveLightUESettings.dll" /r:System.Windows.Forms.dll /r:System.Drawing.dll "$cs\*.cs"
if ($LASTEXITCODE -ne 0) { throw "BveLightUESettings.dll build failed ($LASTEXITCODE)" }
Write-Host "built: $out\BveLightUESettings.dll"

if (-not $NoDeploy) {
    if (-not $GameDir) { $GameDir = Join-Path $root '..\..\BveTs6' }
    if (-not (Test-Path (Join-Path $GameDir 'BveTs.exe'))) { throw "BVE (BveTs.exe) not found in ${GameDir}: give -GameDir <BVE's folder>, or -NoDeploy" }
    $game = Resolve-Path $GameDir
    Copy-Item "$out\d3d9.dll" $game -Force
    Copy-Item "$out\BveLightUESettings.dll" $game -Force
    # Streamline next to d3d9.dll: loaded only when [Render] FrameGen is not off
    if (-not $slBinRoot) { $slBinRoot = "$sl\bin" }
    $slBin = if ($SlDevelopment) { "$slBinRoot\development" } else { $slBinRoot }
    foreach ($dll in 'sl.interposer.dll', 'sl.common.dll', 'sl.dlss_g.dll', 'sl.reflex.dll', 'sl.pcl.dll', 'nvngx_dlssg.dll') {
        $dst = Join-Path $game $dll
        $src = Join-Path $slBin $dll
        if (-not (Test-Path $src)) { continue }  # not in this SDK: frame generation stays off
        # a running BVE holds them: then they stay as they are (they do not change with our code)
        if (-not (Test-Path $dst) -or (Get-FileHash $src).Hash -ne (Get-FileHash $dst).Hash) {
            try { Copy-Item $src $game -Force } catch { Write-Host "not replaced (in use?): $dll" }
        }
    }
    # AMD FSR next to d3d9.dll: loaded only when [Render] FrameGen is not off and FSR is the one used
    if (-not $FfxDlls) { $FfxDlls = Join-Path $root '..\..\ue5\BveLightUE\Plugins\FSR\Binaries\Win64' }
    foreach ($dll in 'amd_fidelityfx_loader_dx12.dll', 'amd_fidelityfx_framegeneration_dx12.dll') {
        $dst = Join-Path $game $dll
        $src = Join-Path $FfxDlls $dll
        if (-not (Test-Path $src)) { continue }  # not there: FSR frame generation stays off
        if (-not (Test-Path $dst) -or (Get-FileHash $src).Hash -ne (Get-FileHash $dst).Hash) {
            try { Copy-Item $src $game -Force } catch { Write-Host "not replaced (in use?): $dll" }
        }
    }
    if (-not (Test-Path "$game\bvelightue.ini")) { Copy-Item "$root\bvelightue.ini" $game }
    # the rules file next to the DLL (as the test tools do); one that is already there may hold the user's edits and is kept
    if (-not (Test-Path "$game\bvelightue-rules.ini")) { Copy-Item "$root\bvelightue-rules.ini" $game }
    Write-Host "deployed to: $game"
}
