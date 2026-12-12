# Puts AMD's FSR plug-in for Unreal Engine (UE-FSR 4.1.2 for 5.8, MIT licence; https://gpuopen.com/unreal-engine/)
# into ue5\BveLightUE\Plugins\FSR, for the application's FSR upscaling ([UE] Fsr, docs/FSR.md).
#
# One change to AMD's plug-in: its frame interpolation module (FFXFrameInterpolation) is left out of
# FSR.uplugin. The application draws off screen (-RenderOffscreen) and frame generation is d3d9.dll's job
# (src\BveLightUE\src\ffxframegen.cpp); that module hooks every game viewport when it is created, whatever its
# settings say, and on Unreal Engine 5.8 it stops the application with "Assertion failed: ViewportRHI"
# (FFXFrameInterpolation.cpp) when the viewport has no window of its own. Without it the plug-in's Direct3D 12
# backend does not wrap the swap chain factory either (FFXD3D12Backend.cpp asks for the module and leaves the
# swap chains alone when it is not there). The upscaler needs nothing of it.
#
#   tools\ue5\setup-fsr.ps1 -Zip <UE-FSR-4_1_2.zip>     unpack AMD's zip into Plugins\FSR (replaces what is there)
#   tools\ue5\setup-fsr.ps1                              only the change above, on the Plugins\FSR that is there
param([string]$Zip = '')
$ErrorActionPreference = 'Stop'
$repo = Resolve-Path (Join-Path $PSScriptRoot '..\..')
$dest = Join-Path $repo 'ue5\BveLightUE\Plugins\FSR'

if ($Zip) {
    if (-not (Test-Path $Zip)) { throw "no such file: $Zip" }
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("fsr-" + [guid]::NewGuid().ToString('N'))
    Expand-Archive -LiteralPath $Zip -DestinationPath $tmp
    try {
        # the zip holds <version folder>\FSR\FSR.uplugin (and FSRMovieRenderPipeline, not used)
        $up = Get-ChildItem $tmp -Recurse -Filter 'FSR.uplugin' | Select-Object -First 1
        if (-not $up) { throw "no FSR.uplugin in $Zip" }
        if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
        Copy-Item $up.Directory.FullName $dest -Recurse
        # the licence text next to the plug-in (it sits one folder up in AMD's zip)
        $lic = Join-Path $up.Directory.Parent.FullName 'LICENSE.txt'
        if (Test-Path $lic) { Copy-Item $lic (Join-Path $dest 'LICENSE.txt') }
    } finally { Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
    Write-Host "unpacked into $dest"
}

$file = Join-Path $dest 'FSR.uplugin'
if (-not (Test-Path $file)) { throw "no $file - give -Zip <UE-FSR zip from AMD>" }
$json = Get-Content -Raw $file | ConvertFrom-Json
$before = @($json.Modules).Count
$json.Modules = @($json.Modules | Where-Object { $_.Name -ne 'FFXFrameInterpolation' })
if (@($json.Modules).Count -eq $before) { Write-Host 'FSR.uplugin: FFXFrameInterpolation already left out'; exit 0 }
[IO.File]::WriteAllText($file, ($json | ConvertTo-Json -Depth 10), (New-Object Text.UTF8Encoding $false))
# what an earlier build of the module left behind would still be staged with the plug-in
foreach ($d in (Get-ChildItem (Join-Path $dest 'Binaries') -Recurse -File -Filter '*FFXFrameInterpolation.*' -ErrorAction SilentlyContinue)) {
    if ($d.Name -notmatch 'FFXFrameInterpolationApi') { Remove-Item $d.FullName -Force }
}
Write-Host 'FSR.uplugin: FFXFrameInterpolation left out (frame generation is d3d9.dll''s; docs/FSR.md)'
