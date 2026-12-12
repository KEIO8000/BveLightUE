# Builds the game target, cooks the content and stages the application to
# ue5\BveLightUE\Saved\StagedBuilds\Windows (docs/U1_DESIGN.md, phases U1-0 / U1-1).
#   -CodeOnly  rebuild the C++ only and copy the executable into the staged build (no cook)
#   -StageDir  stage somewhere else (full path), e.g. while the usual staged build is running
#   -NoDLSS    the application without NVIDIA DLSS, for distribution (docs/DISTRIBUTION.md, DLSS.md):
#              built from a copy of the project without NVIDIA's two plug-ins (Plugins\DLSS and
#              Plugins\StreamlineNGXCommon) in <WorkDir>\NoDLSS\BveLightUE (WorkDir: Saved unless given),
#              staged to Saved\StagedNoDLSS[<Config>];
#              the engine's TSR scales, or DLSS from the files the user installed (our own plug-in
#              Plugins\BveDLSS stays in: it carries no NVIDIA binary). The staged folder is checked for
#              NVIDIA DLLs afterwards (none may be there).
#              (A target that switches the plug-in off is refused by the installed engine: that needs a
#              build environment of its own, i.e. the engine built from source.)
#   -WorkDir   (with -NoDLSS) where the copy is made, instead of Saved (environment variable
#              BVELIGHTUE_WORK_DIR). It must be on the engine's drive: the build writes the way from the
#              executable to the engine into it (UE_ENGINE_DIRECTORY of the engine's build tool), as a relative
#              path - but across drives that cannot be relative, and the executable would carry the engine's
#              full path. (The application itself never uses it: it finds the Engine folder staged beside it.)
param([string]$Config = 'Development', [switch]$CodeOnly, [string]$StageDir = '', [switch]$NoDLSS, [string]$WorkDir = '')
$ErrorActionPreference = 'Stop'
$ue = $env:UE_ROOT
if (-not $ue) { throw 'set the environment variable UE_ROOT to the Unreal Engine folder (the one that contains Engine)' }
$projDir = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\ue5\BveLightUE'))
$proj = "$projDir\BveLightUE.uproject"
# The packaging tool keeps its work files in the engine's folder by default; if that drive runs full,
# packaging fails half way and leaves no application behind. Keep them in the project instead.
$env:uebp_EngineSavedFolder = "$projDir\Saved\UAT"
New-Item -ItemType Directory -Force $env:uebp_EngineSavedFolder | Out-Null
# linkversion.txt next to the staged exe (the folder that [UE] Path points into): the link version the
# application was built with, read from blformat.h so that it cannot drift. The d3d9.dll reads it before
# it starts the application and does not start one of another version (docs/OPEN_ISSUES.md, version check).
function Write-LinkVersion([string]$dir) {
    $hdr = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\src\BveLightUE\src\blformat.h'))
    $m = Select-String -Path $hdr -Pattern 'kLinkVersion\s*=\s*(\d+)\s*;' | Select-Object -First 1
    if (-not $m) { throw "kLinkVersion not found in $hdr" }
    $number = $m.Matches[0].Groups[1].Value
    if (Test-Path $dir) { Set-Content -Path (Join-Path $dir 'linkversion.txt') -Value $number -Encoding ascii }
}
# no NVIDIA DLSS / Streamline / NGX file may be in the application built without DLSS
function Assert-NoNvidia([string]$dir) {
    $found = Get-ChildItem -Path $dir -Recurse -File -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^(nvngx.*|sl\..*)\.dll$' -or $_.FullName -match '\\Plugins\\(DLSS|StreamlineNGXCommon)\\' }
    if ($found) { $found | ForEach-Object { Write-Host "ERROR: NVIDIA file in the build without DLSS: $($_.FullName)" }; exit 1 }
    Write-Host "checked: no NVIDIA DLSS files under $dir"
}
# Configurations other than Development are staged to their own folder (Saved\Staged<Config>), so
# that the Development build the tests use stays in place; the build without DLSS has its own
# (Saved\StagedNoDLSS[<Config>]). -StageDir overrides them.
$cfgPart = if ($Config -ne 'Development') { $Config } else { '' }
$stageRoot = if ($StageDir) { $StageDir } elseif ($NoDLSS) { "$projDir\Saved\StagedNoDLSS$cfgPart" } elseif ($Config -ne 'Development') { "$projDir\Saved\Staged$Config" } else { "$projDir\Saved\StagedBuilds" }
# The launcher exe marks the staged folder ($stageRoot holds the Windows folder, or is that folder itself).
function Find-StagedLauncher {
    Get-ChildItem -Path $stageRoot -Filter 'BveLightUE.exe' -Recurse -Depth 2 -ErrorAction SilentlyContinue | Where-Object { $_.Directory.FullName -notmatch 'Binaries' } | Select-Object -First 1
}
if ($NoDLSS) {
    # The copy without NVIDIA's plug-ins: mirrored each time (what the build makes in it is kept, so
    # later builds are quick), DLSS taken out of its project file. BveLightUE.Build.cs sees no
    # Plugins\DLSS and builds the module without it (BVE_WITH_DLSS=0). Our own Plugins\BveDLSS is
    # copied (the build products inside it are left out like the project's own).
    if (-not $WorkDir) { $WorkDir = if ($env:BVELIGHTUE_WORK_DIR) { $env:BVELIGHTUE_WORK_DIR } else { "$projDir\Saved" } }
    $copyDir = Join-Path ([IO.Path]::GetFullPath($WorkDir)) 'NoDLSS\BveLightUE'
    if ([IO.Path]::GetPathRoot($copyDir) -ne [IO.Path]::GetPathRoot([IO.Path]::GetFullPath($ue))) {
        throw "the copy for -NoDLSS ($copyDir) is not on the engine's drive: give -WorkDir (or BVELIGHTUE_WORK_DIR) a folder on the drive of $ue"
    }
    New-Item -ItemType Directory -Force $copyDir | Out-Null
    $nvidiaPlugins = @('DLSS', 'StreamlineNGXCommon')
    $skip = @("$projDir\Saved", "$projDir\Intermediate", "$projDir\Binaries", "$projDir\DerivedDataCache", "$projDir\.vs") + @($nvidiaPlugins | ForEach-Object { "$projDir\Plugins\$_" })
    & robocopy $projDir $copyDir /MIR /NFL /NDL /NJH /NJS /NP /XD @skip "Intermediate" "Binaries" | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy into $copyDir failed ($LASTEXITCODE)" }
    foreach ($p in $nvidiaPlugins) { if (Test-Path "$copyDir\Plugins\$p") { Remove-Item -Recurse -Force "$copyDir\Plugins\$p" } }
    # blformat.h, the data layout shared with d3d9.dll: BveLightUE.Build.cs looks for src\BveLightUE\src above
    # the module, which a copy outside the repository (-WorkDir) does not have - it gets its own beside it
    $shared = Join-Path (Split-Path $copyDir) 'src\BveLightUE\src'
    New-Item -ItemType Directory -Force $shared | Out-Null
    Copy-Item ([IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\src\BveLightUE\src\blformat.h'))) $shared -Force
    $up = Get-Content -Raw -Encoding utf8 $proj | ConvertFrom-Json
    $up.Plugins = @($up.Plugins | Where-Object { $_.Name -notin @('DLSS', 'StreamlineNGXCommon') })
    [IO.File]::WriteAllText("$copyDir\BveLightUE.uproject", ($up | ConvertTo-Json -Depth 10), (New-Object Text.UTF8Encoding $false))
    $proj = "$copyDir\BveLightUE.uproject"
    $buildDir = $copyDir
} else {
    $buildDir = $projDir
}
if ($CodeOnly) {
    # a code-only update needs a full package of this configuration first: there is nothing to update otherwise.
    $launcher = Find-StagedLauncher
    if (-not $launcher) { Write-Host "ERROR: no staged $Config build under $stageRoot - package that configuration in full first (without -CodeOnly)"; exit 1 }
    $stagedBin = Join-Path $launcher.Directory.FullName 'BveLightUE\Binaries\Win64'
    if (-not (Test-Path $stagedBin)) { Write-Host "ERROR: the staged build under $stageRoot has no $stagedBin - package that configuration in full first (without -CodeOnly)"; exit 1 }
    & "$ue\Engine\Build\BatchFiles\Build.bat" BveLightUE Win64 $Config "-Project=$proj" -WaitMutex -NoHotReload
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $suffix = if ($Config -eq 'Development') { '' } else { "-Win64-$Config" }
    Copy-Item "$buildDir\Binaries\Win64\BveLightUE$suffix.exe" "$stagedBin\" -Force
    Write-LinkVersion $launcher.Directory.FullName
    if ($NoDLSS) { Assert-NoNvidia $stageRoot }
    exit 0
}
# The cook runs the editor (-nocompileeditor below): the editor modules of the project and of its own
# plug-ins (Plugins\BveDLSS) must be built for it first; nothing to do when they are up to date. For
# -NoDLSS this is the copy's editor module (the usual project's links the DLSS plug-in).
& "$ue\Engine\Build\BatchFiles\Build.bat" BveLightUEEditor Win64 Development "-Project=$proj" -WaitMutex -NoHotReload
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$stage = @()   # UAT staging directory: the same folder as $stageRoot
if ($Config -ne 'Development' -or $NoDLSS) { $stage = @("-stagingdirectory=$stageRoot") }
if ($StageDir) { $stage = @("-stagingdirectory=$StageDir") }
# -prereqs: the Visual C++ runtime's installers go into the staged build, Engine\Extras\Redist\en-us\vc_redist.x64.exe
# and vc_redist.arm64.exe (AutomationTool, Win\WinPlatform.Automation.cs). The launcher BveLightUE.exe checks the PC's
# runtime before it starts the game and, when it is older than it needs (14.50.35719 for UE 5.8), offers to run that
# file, relative to itself; without -prereqs the offer ends in "Couldn't start". The user's guide tells users to run
# it as well (docs/DISTRIBUTION.md §3.1). The project setting IncludePrerequisites (DefaultGame.ini) is only read
# by the editor's Package button, not by BuildCookRun: the switch has to be given here. GameInputRedist.msi is
# staged only with [GameInput] IncludeRedistFiles=True in DefaultEngine.ini, which the project does not set (it
# does not use GameInput), so the launcher does not ask for GameInput either.
& "$ue\Engine\Build\BatchFiles\RunUAT.bat" BuildCookRun "-project=$proj" -noP4 -platform=Win64 "-clientconfig=$Config" `
    -build -nocompileeditor "-unrealexe=$ue\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" -cook -map=/Engine/Maps/Entry -stage -pak -prereqs -utf8output -unattended @stage
if ($LASTEXITCODE -eq 0) {
    # the file goes next to the launcher exe
    $exeDir = Find-StagedLauncher
    if ($exeDir) { Write-LinkVersion $exeDir.Directory.FullName } else { Write-Warning "staged BveLightUE.exe not found under $stageRoot - linkversion.txt not written" }
    if ($NoDLSS) { Assert-NoNvidia $stageRoot }
    # the runtime's installers where the launcher looks for them (see -prereqs above): both, as tools\make-dist.ps1
    # requires them for the release
    if ($exeDir) {
        foreach ($r in 'vc_redist.x64.exe', 'vc_redist.arm64.exe') {
            $redist = Join-Path $exeDir.Directory.FullName "Engine\Extras\Redist\en-us\$r"
            if (-not (Test-Path -LiteralPath $redist)) { Write-Host "ERROR: the Visual C++ runtime's installer was not staged: $redist"; exit 1 }
            Write-Host "checked: $redist ($((Get-Item -LiteralPath $redist).VersionInfo.FileVersion))"
        }
    }
}
exit $LASTEXITCODE
