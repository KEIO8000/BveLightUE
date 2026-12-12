# Builds the C++ module of ue5/BveLightUE for the editor (also used by -game runs).
param([string]$Config = 'Development', [string]$Target = 'BveLightUEEditor')
$ErrorActionPreference = 'Stop'
$ue = $env:UE_ROOT
if (-not $ue) { throw 'set the environment variable UE_ROOT to the Unreal Engine folder (the one that contains Engine)' }
$proj = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\ue5\BveLightUE\BveLightUE.uproject'))
& "$ue\Engine\Build\BatchFiles\Build.bat" $Target Win64 $Config "-Project=$proj" -WaitMutex -NoHotReload
exit $LASTEXITCODE
