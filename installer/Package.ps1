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
& $Compiler "/DAppVersion=$version" "/DAppExe=$exePath" "/O$outputPath" (Join-Path $PSScriptRoot 'StrikerNote.iss')
if ($LASTEXITCODE) { throw "Inno Setup returned $LASTEXITCODE." }

$setup = Get-Item -LiteralPath (Join-Path $outputPath 'StrikerNoteSetup.exe')
$sha256 = (Get-FileHash -LiteralPath $setup.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
"$version $sha256 $($setup.Length)" | Set-Content -Encoding ascii -LiteralPath (Join-Path $outputPath 'StrikerNote-update.txt')
