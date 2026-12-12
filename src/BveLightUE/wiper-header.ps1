# Writes glasswiper_hlsl.h into -Out: the text of src\glasswiper.hlsl (the wiper mask of the rain on the glass
# and the map's place on the picture, which the DLL compiles as C++ and the glass shader includes) as the
# string constant kHlslGlassWiper that src\d3dutil.cpp serves to the shader's `#include`. Used by build.ps1 and
# the test of the card's half (test\tools\build-glasswarp.ps1).
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
# (a relative -Out is the caller's folder: .NET's file calls below would take it against the process's own)
$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
$wiper = [IO.File]::ReadAllText("$root\src\glasswiper.hlsl")
if ($wiper.Contains(')WIPERMASK"')) { throw 'glasswiper.hlsl: holds the delimiter of its own string constant' }
[IO.File]::WriteAllText("$Out\glasswiper_hlsl.h", "// made by wiper-header.ps1 from src\glasswiper.hlsl`ninline const char kHlslGlassWiper[] = R`"WIPERMASK(" + $wiper + ")WIPERMASK`";`n")
