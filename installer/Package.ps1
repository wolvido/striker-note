param(
    [Parameter(Mandatory)][string]$Exe,
    [string]$Output = 'build/release',
    [string]$Compiler = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
)

$ErrorActionPreference = 'Stop'
$source = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot '../CMakeLists.txt')
$version = [regex]::Match($source, 'project\(StrikerNote VERSION (\d+\.\d+\.\d+) ').Groups[1].Value
if (!$version) { throw 'Could not determine the Striker Note version.' }
$exePath = (Resolve-Path -LiteralPath $Exe).Path
$outputPath = (New-Item -ItemType Directory -Path $Output -Force).FullName
# mmdr is built with the dynamic MSVC runtime. Use Microsoft's redistributable
# directory, never an arbitrary DLL from PATH or the running OS.
$redist = $env:VCToolsRedistDir
if (!$redist) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (!$vs) { throw 'Install Visual Studio C++ tools to package the x64 runtime.' }
    $redist = "$vs\VC\Redist\MSVC\*"
}
$runtime = Get-ChildItem -Path "$redist\x64\Microsoft.VC*.CRT\vcruntime140.dll" -File |
    Sort-Object { [version]$_.VersionInfo.FileVersionRaw } -Descending | Select-Object -First 1
if (!$runtime) { throw 'MSVC x64 redistributable runtime is missing.' }
& $Compiler "/DAppRuntime=$($runtime.FullName)" "/DAppVersion=$version" "/DAppExe=$exePath" "/O$outputPath" (Join-Path $PSScriptRoot 'StrikerNote.iss')
if ($LASTEXITCODE) { throw "Inno Setup returned $LASTEXITCODE." }

$setup = Get-Item -LiteralPath (Join-Path $outputPath 'StrikerNoteSetup.exe')
$sha256 = (Get-FileHash -LiteralPath $setup.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
"$version $sha256 $($setup.Length)" | Set-Content -Encoding ascii -LiteralPath (Join-Path $outputPath 'StrikerNote-update.txt')
