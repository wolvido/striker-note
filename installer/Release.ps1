# Run from the repository root in PowerShell 7.
param(
    [string]$Build = 'build/native',
    [string]$Compiler = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
    [switch]$Publish
)
$ErrorActionPreference = 'Stop'
$cache = Get-Content -LiteralPath "$Build/CMakeCache.txt"
$cmake = ($cache -match '^CMAKE_COMMAND:INTERNAL=') -replace '^.*?=', ''
$ctest = ($cache -match '^CMAKE_CTEST_COMMAND:INTERNAL=') -replace '^.*?=', ''
if (!(Test-Path -LiteralPath $Compiler)) {
    $Compiler = (Get-Item -LiteralPath 'build/packaging-tools/portable/{app}/ISCC.exe').FullName
}
$multi = $cache -match '^CMAKE_CONFIGURATION_TYPES:'
if (!$multi -and !($cache -match '^CMAKE_BUILD_TYPE:STRING=Release$')) {
    throw 'Configure a Release build first.'
}
& $cmake[0] --build $Build --config Release --parallel 6
if ($LASTEXITCODE) { throw 'Build failed.' }
& $ctest[0] --test-dir $Build -C Release --output-on-failure --no-tests=error
if ($LASTEXITCODE) { throw 'Tests failed.' }
$runtime = ($cache -match '^CMAKE_RUNTIME_OUTPUT_DIRECTORY:') -replace '^.*?=', ''
if (!$runtime) { $runtime = $Build }
$exe = if ($multi) { "$runtime/Release/StrikerNote.exe" } else { "$runtime/StrikerNote.exe" }
& "$PSScriptRoot/Package.ps1" -Exe $exe -Compiler $Compiler -Output build/local-release
if (!$Publish) { return }

$version = (Get-Content build/local-release/StrikerNote-update.txt).Split(' ')[0]
$tag = "v$version"
$head = git rev-parse HEAD
$changes = git status --porcelain --untracked-files=no
if ($LASTEXITCODE -or $changes -or !$head) { throw 'Commit tracked changes before publishing.' }
$repo = 'wolvido/striker-note'
$refs = git ls-remote "https://github.com/$repo.git" "refs/tags/$tag" "refs/tags/$tag^{}"
if ($LASTEXITCODE -or !($refs -match "^$head\s")) { throw "Push $tag pointing to HEAD first." }

$credential = "protocol=https`nhost=github.com`n`n" | git credential fill
$secret = $credential | Where-Object { $_.StartsWith('password=') } | Select-Object -First 1
if (!$secret) { throw 'GitHub credentials unavailable.' }
$headers = @{ Authorization = 'Bearer ' + $secret.Substring(9) }
$api = "https://api.github.com/repos/$repo/releases"
$body = @{ tag_name=$tag; name="Striker Note $version"; draft=$true } | ConvertTo-Json
$release = Invoke-RestMethod -Method Post -Uri $api -Headers $headers -ContentType 'application/json' -Body $body
$upload = $release.upload_url.Split('{')[0]
if (!$upload.StartsWith('https://uploads.github.com/')) { throw 'Invalid asset upload URL.' }
foreach ($asset in 'StrikerNoteSetup.exe','StrikerNote-update.txt') {
    $file = Get-Item -LiteralPath "build/local-release/$asset"
    $type = if ($asset.EndsWith('.txt')) { 'text/plain' } else { 'application/octet-stream' }
    $result = Invoke-RestMethod -Method Post -Uri ("${upload}?name=$asset") -Headers $headers -ContentType $type -InFile $file.FullName
    $digest = 'sha256:' + (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($result.state -ne 'uploaded' -or $result.size -ne $file.Length -or $result.digest -ne $digest) {
        throw "Failed to verify $asset. Release remains a draft."
    }
}
$published = Invoke-RestMethod -Method Patch -Uri "$api/$($release.id)" -Headers $headers -ContentType 'application/json' -Body '{"draft":false,"make_latest":"true"}'
$published.html_url
